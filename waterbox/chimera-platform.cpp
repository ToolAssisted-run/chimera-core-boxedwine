/* Headless deterministic Chimera platform layer for BoxedWine:
 *  - Deterministic virtual clock (no host wall clock)
 *  - In-memory writable overlay filesystem under /chimera-root (zero host writes)
 *  - Software 32-bit BGRA KNativeScreen + minimal /dev/fb0 framebuffer device
 *  - Headless KNativeInput (keyboard + mouse -> XServer)
 *  - 44.1 kHz stereo PCM KDspAudio mixer
 *  - Optional static OSMesa KOpenGL backend
 * SPDX-License-Identifier: GPL-2.0-or-later */

extern "C" {
#include "../extern/boxedwine/lib/zlib/contrib/minizip/unzip.h"
#include "../extern/boxedwine/lib/zlib/contrib/minizip/zip.h"
}

#include "boxedwine.h"
#include "chimera-platform.h"

#include "knativesystem.h"
#include "knativescreen.h"
#include "knativeinput.h"
#include "knativeaudio.h"
#include "kdspaudio.h"
#include "knativethread.h"
#include "kopengl.h"
#include "kvulkan.h"
#include "ksocketobject.h"
#include "knativesocket.h"
#include "bufferaccess.h"
#include "pixelformat.h"
#include "platformOpenGL.h"
#include "../extern/boxedwine/source/x11/x11.h"
#include "../extern/boxedwine/source/io/fsvirtualopennode.h"
#include "../extern/boxedwine/source/kernel/devs/oss.h"
#ifdef BOXEDWINE_OPENGL_OSMESA
#include "../extern/boxedwine/source/opengl/osmesa/osmesa.h"
#endif
#ifdef BOXEDWINE_OPENGL_CHIMERA
#include "chimera-gl-bridge.h"
#endif
#include <SDL3/SDL.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

// ---- Deterministic virtual clock --------------------------------------------

static unsigned long long g_rtcBaseUnix = 946684800ULL; // 2000-01-01 00:00:00 UTC
static unsigned long long g_virtualMicros = 0;
static unsigned long long g_executedInstructions = 0;
bool g_chimeraUseJit = false;

void chimeraSetUseJit(bool useJit) { g_chimeraUseJit = useJit; }

void chimeraClockReset(unsigned long long rtcStartUnixSeconds) {
	g_rtcBaseUnix = rtcStartUnixSeconds;
	g_virtualMicros = 0;
	g_executedInstructions = 0;
}

void chimeraAdvanceVirtualMicros(unsigned long long us) { g_virtualMicros += us; }
void chimeraSetVirtualMicros(unsigned long long us) { if (us > g_virtualMicros) g_virtualMicros = us; }
unsigned long long chimeraGetVirtualMicros() { return g_virtualMicros; }
unsigned long long chimeraGetExecutedInstructions() { return g_executedInstructions; }
void chimeraAddExecutedInstructions(unsigned long long count) { g_executedInstructions += count; }

void Platform::startMicroCounter() {}
U64 Platform::getMicroCounter() { return g_virtualMicros; }
U64 Platform::getSystemTimeAsMicroSeconds() {
	return g_rtcBaseUnix * 1000000ULL + g_virtualMicros;
}

// ---- In-memory writable overlay filesystem (/chimera-root) ------------------

struct RamNode {
	bool isDir = false;
	std::vector<uint8_t> data;
	uint64_t mtimeSec = 946684800ULL;
};

struct RamOpenFd {
	bool active = false;
	std::shared_ptr<RamNode> node;
	int64_t pos = 0;
	int flags = 0;
};

static constexpr int RAM_FD_BASE = 0x40000000;
static std::map<std::string, std::shared_ptr<RamNode>> g_ramFs;
static std::vector<RamOpenFd> g_ramFds;

static std::string normPath(const char* raw) {
	if (!raw || !raw[0]) return "";
	std::string s(raw);
	std::vector<std::string> parts;
	bool abs = (s[0] == '/');
	size_t i = 0;
	while (i < s.size()) {
		while (i < s.size() && s[i] == '/') i++;
		size_t j = i;
		while (j < s.size() && s[j] != '/') j++;
		if (j > i) {
			std::string tok = s.substr(i, j - i);
			if (tok == "..") {
				if (!parts.empty()) parts.pop_back();
			} else if (tok != ".") {
				parts.push_back(tok);
			}
		}
		i = j;
	}
	std::string out = abs ? "/" : "";
	for (size_t k = 0; k < parts.size(); k++) {
		if (k > 0) out.push_back('/');
		out += parts[k];
	}
	return out;
}

static bool isRamPath(const std::string& p) {
	const size_t n = strlen(CHIMERA_RAM_ROOT);
	return p.size() >= n && p.compare(0, n, CHIMERA_RAM_ROOT) == 0 &&
	       (p.size() == n || p[n] == '/');
}

void chimeraRamFsReset() {
	g_ramFs.clear();
	g_ramFds.clear();
	auto root = std::make_shared<RamNode>();
	root->isDir = true;
	root->mtimeSec = g_rtcBaseUnix;
	g_ramFs[CHIMERA_RAM_ROOT] = std::move(root);
}

void chimeraRamFsMkdirP(const std::string& raw) {
	std::string p = normPath(raw.c_str());
	if (!isRamPath(p)) return;
	size_t pos = strlen(CHIMERA_RAM_ROOT);
	if (g_ramFs.find(CHIMERA_RAM_ROOT) == g_ramFs.end()) {
		auto r = std::make_shared<RamNode>();
		r->isDir = true;
		r->mtimeSec = g_rtcBaseUnix;
		g_ramFs[CHIMERA_RAM_ROOT] = std::move(r);
	}
	while (pos < p.size()) {
		size_t next = p.find('/', pos + 1);
		std::string sub = (next == std::string::npos) ? p : p.substr(0, next);
		auto it = g_ramFs.find(sub);
		if (it == g_ramFs.end()) {
			auto d = std::make_shared<RamNode>();
			d->isDir = true;
			d->mtimeSec = g_rtcBaseUnix;
			g_ramFs[sub] = std::move(d);
		}
		if (next == std::string::npos) break;
		pos = next;
	}
}

void chimeraRamFsPutFile(const std::string& raw, const uint8_t* data, size_t len) {
	std::string p = normPath(raw.c_str());
	size_t slash = p.rfind('/');
	if (slash != std::string::npos && slash > 0) {
		chimeraRamFsMkdirP(p.substr(0, slash));
	}
	auto node = std::make_shared<RamNode>();
	node->isDir = false;
	node->mtimeSec = g_rtcBaseUnix + g_virtualMicros / 1000000ULL;
	if (data && len) node->data.assign(data, data + len);
	g_ramFs[p] = std::move(node);
}

uint64_t chimeraRamFsDigest() {
	uint64_t h = 0xcbf29ce484222325ULL;
	auto mix = [&](const void* p, size_t n) {
		const uint8_t* b = (const uint8_t*)p;
		for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ULL; }
	};
	for (const auto& kv : g_ramFs) {
		mix(kv.first.data(), kv.first.size());
		uint8_t d = kv.second->isDir ? 1 : 0;
		mix(&d, 1);
		if (!kv.second->isDir && !kv.second->data.empty()) {
			mix(kv.second->data.data(), kv.second->data.size());
		}
	}
	return h;
}

// Stored (uncompressed) deterministic ZIP writer/reader for overlay.zip save data
static uint32_t crc32Bytes(const uint8_t* p, size_t n) {
	uint32_t c = 0xFFFFFFFFu;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(c & 1));
	}
	return ~c;
}

static void put16(std::vector<uint8_t>& o, uint16_t v) {
	o.push_back((uint8_t)(v & 0xFF)); o.push_back((uint8_t)(v >> 8));
}
static void put32(std::vector<uint8_t>& o, uint32_t v) {
	o.push_back((uint8_t)(v & 0xFF)); o.push_back((uint8_t)((v >> 8) & 0xFF));
	o.push_back((uint8_t)((v >> 16) & 0xFF)); o.push_back((uint8_t)((v >> 24) & 0xFF));
}
static uint16_t get16(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t get32(const uint8_t* p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

std::vector<uint8_t> chimeraRamFsExportZipBytes() {
	std::vector<uint8_t> out;
	struct CdEntry { std::string name; uint32_t crc, size, offset; };
	std::vector<CdEntry> cd;
	const size_t prefixLen = strlen(CHIMERA_RAM_ROOT) + 1;

	for (const auto& kv : g_ramFs) {
		if (kv.second->isDir || kv.first.size() <= prefixLen) continue;
		std::string rel = kv.first.substr(prefixLen);
		uint32_t off = (uint32_t)out.size();
		uint32_t sz = (uint32_t)kv.second->data.size();
		uint32_t crc = crc32Bytes(kv.second->data.data(), sz);
		put32(out, 0x04034b50u); // local file header
		put16(out, 20); put16(out, 0); put16(out, 0); // stored
		put16(out, 0); put16(out, 0x0021); // fixed DOS time/date 1980-01-01
		put32(out, crc); put32(out, sz); put32(out, sz);
		put16(out, (uint16_t)rel.size()); put16(out, 0);
		out.insert(out.end(), rel.begin(), rel.end());
		out.insert(out.end(), kv.second->data.begin(), kv.second->data.end());
		cd.push_back({rel, crc, sz, off});
	}
	uint32_t cdOff = (uint32_t)out.size();
	for (const auto& e : cd) {
		put32(out, 0x02014b50u);
		put16(out, 20); put16(out, 20); put16(out, 0); put16(out, 0);
		put16(out, 0); put16(out, 0x0021);
		put32(out, e.crc); put32(out, e.size); put32(out, e.size);
		put16(out, (uint16_t)e.name.size()); put16(out, 0); put16(out, 0);
		put16(out, 0); put16(out, 0); put32(out, 0); put32(out, e.offset);
		out.insert(out.end(), e.name.begin(), e.name.end());
	}
	uint32_t cdSz = (uint32_t)out.size() - cdOff;
	put32(out, 0x06054b50u);
	put16(out, 0); put16(out, 0);
	put16(out, (uint16_t)cd.size()); put16(out, (uint16_t)cd.size());
	put32(out, cdSz); put32(out, cdOff); put16(out, 0);
	return out;
}

bool chimeraRamFsImportZipBytes(const uint8_t* zipData, size_t zipLen) {
	if (!zipData || zipLen < 22) return false;
	size_t pos = 0;
	while (pos + 30 <= zipLen && get32(zipData + pos) == 0x04034b50u) {
		uint16_t method = get16(zipData + pos + 8);
		uint32_t compSz = get32(zipData + pos + 18);
		uint32_t uncompSz = get32(zipData + pos + 22);
		uint16_t nameLen = get16(zipData + pos + 26);
		uint16_t extraLen = get16(zipData + pos + 28);
		size_t dataPos = pos + 30 + nameLen + extraLen;
		if (dataPos + compSz > zipLen) return false;
		std::string name((const char*)(zipData + pos + 30), nameLen);
		for (char& c : name) if (c == '\\') c = '/';
		if (!name.empty() && name.back() != '/' && name.find("..") == std::string::npos) {
			if (method == 0) {
				chimeraRamFsPutFile(std::string(CHIMERA_RAM_ROOT) + "/" + name, zipData + dataPos, compSz);
			} else if (method == 8) {
				std::vector<uint8_t> dst(uncompSz);
				z_stream zs = {};
				zs.next_in = (Bytef*)(zipData + dataPos);
				zs.avail_in = compSz;
				zs.next_out = dst.empty() ? nullptr : dst.data();
				zs.avail_out = uncompSz;
				if (inflateInit2(&zs, -MAX_WBITS) == Z_OK) {
					int rc = inflate(&zs, Z_FINISH);
					inflateEnd(&zs);
					if (rc == Z_STREAM_END || (uncompSz == 0 && rc == Z_OK)) {
						chimeraRamFsPutFile(std::string(CHIMERA_RAM_ROOT) + "/" + name, dst.data(), zs.total_out);
					}
				}
			}
		}
		pos = dataPos + compSz;
	}
	return true;
}

bool chimeraRamFsImportZipFile(const char* zipPath) {
	if (!zipPath || !zipPath[0]) return false;
	unzFile uf = unzOpen(zipPath);
	if (!uf) return false;
	bool ok = true;
	if (unzGoToFirstFile(uf) == UNZ_OK) {
		std::vector<uint8_t> buf;
		do {
			unz_file_info info = {};
			char nameBuf[512] = {};
			if (unzGetCurrentFileInfo(uf, &info, nameBuf, sizeof(nameBuf) - 1, nullptr, 0, nullptr, 0) != UNZ_OK) {
				ok = false;
				break;
			}
			std::string name(nameBuf);
			for (char& c : name) if (c == '\\') c = '/';
			while (!name.empty() && name.front() == '/') name.erase(name.begin());
			if (name.empty() || name.find("..") != std::string::npos) continue;
			if (name.back() == '/') {
				chimeraRamFsMkdirP(std::string(CHIMERA_RAM_ROOT) + "/" + name);
				continue;
			}
			if (unzOpenCurrentFile(uf) != UNZ_OK) {
				ok = false;
				break;
			}
			buf.resize((size_t)info.uncompressed_size);
			size_t got = 0;
			while (got < buf.size()) {
				int n = unzReadCurrentFile(uf, buf.data() + got, (unsigned)(buf.size() - got));
				if (n <= 0) { ok = false; break; }
				got += (size_t)n;
			}
			unzCloseCurrentFile(uf);
			if (!ok) break;
			chimeraRamFsPutFile(std::string(CHIMERA_RAM_ROOT) + "/" + name, buf.data(), buf.size());
		} while (unzGoToNextFile(uf) == UNZ_OK);
	}
	unzClose(uf);
	return ok;
}

bool chimeraZipListFiles(const char* zipPath, std::vector<std::string>& outFiles) {
	outFiles.clear();
	if (!zipPath || !zipPath[0]) return false;
	unzFile uf = unzOpen(zipPath);
	if (!uf) return false;
	if (unzGoToFirstFile(uf) == UNZ_OK) {
		do {
			unz_file_info info = {};
			char nameBuf[512] = {};
			if (unzGetCurrentFileInfo(uf, &info, nameBuf, sizeof(nameBuf) - 1, nullptr, 0, nullptr, 0) == UNZ_OK) {
				std::string name(nameBuf);
				for (char& c : name) if (c == '\\') c = '/';
				while (!name.empty() && name.front() == '/') name.erase(name.begin());
				if (!name.empty() && name.back() != '/' && name.find("..") == std::string::npos) {
					outFiles.push_back(name);
				}
			}
		} while (unzGoToNextFile(uf) == UNZ_OK);
	}
	unzClose(uf);
	return true;
}

static int allocRamFd(const std::shared_ptr<RamNode>& node, int flags) {
	for (size_t i = 0; i < g_ramFds.size(); i++) {
		if (!g_ramFds[i].active) {
			g_ramFds[i] = {true, node, 0, flags};
			return RAM_FD_BASE + (int)i;
		}
	}
	int id = (int)g_ramFds.size();
	g_ramFds.push_back({true, node, 0, flags});
	return RAM_FD_BASE + id;
}

static RamOpenFd* getRamFd(int fd) {
	if (fd < RAM_FD_BASE) return nullptr;
	size_t idx = (size_t)(fd - RAM_FD_BASE);
	if (idx >= g_ramFds.size() || !g_ramFds[idx].active) return nullptr;
	return &g_ramFds[idx];
}

int Platform::open(const char* raw, int flags, int mode) {
	std::string p = normPath(raw);
	if (isRamPath(p)) {
		auto it = g_ramFs.find(p);
		std::shared_ptr<RamNode> node;
		if (it == g_ramFs.end()) {
			if (!(flags & O_CREAT)) { errno = ENOENT; return -1; }
			size_t slash = p.rfind('/');
			if (slash != std::string::npos && slash > 0) {
				auto pit = g_ramFs.find(p.substr(0, slash));
				if (pit == g_ramFs.end() || !pit->second->isDir) { errno = ENOENT; return -1; }
			}
			node = std::make_shared<RamNode>();
			node->isDir = false;
			node->mtimeSec = g_rtcBaseUnix + g_virtualMicros / 1000000ULL;
			g_ramFs[p] = node;
		} else {
			node = it->second;
			if ((flags & O_CREAT) && (flags & O_EXCL)) { errno = EEXIST; return -1; }
			if (node->isDir && ((flags & O_ACCMODE) != O_RDONLY)) { errno = EISDIR; return -1; }
			if ((flags & O_TRUNC) && !node->isDir) {
				node->data.clear();
				node->mtimeSec = g_rtcBaseUnix + g_virtualMicros / 1000000ULL;
			}
		}
		int fd = allocRamFd(node, flags);
		if (flags & O_APPEND) {
			g_ramFds[fd - RAM_FD_BASE].pos = (int64_t)node->data.size();
		}
		return fd;
	}
	return ::open(raw, flags, mode);
}

FILE* Platform::fopen(const char* path, const char* mode) {
	return ::fopen(path, mode);
}

int Platform::access(const char* raw, int mode) {
	std::string p = normPath(raw);
	if (isRamPath(p)) {
		return g_ramFs.count(p) ? 0 : (errno = ENOENT, -1);
	}
	if (mode & W_OK) {
		errno = EROFS;
		return -1;
	}
	Stat st;
	return ::stat(raw, &st);
}

int Platform::stat(const char* raw, Stat* buf) {
	std::string p = normPath(raw);
	if (isRamPath(p)) {
		auto it = g_ramFs.find(p);
		if (it == g_ramFs.end()) { errno = ENOENT; return -1; }
		memset(buf, 0, sizeof(*buf));
		buf->st_mode = it->second->isDir ? (S_IFDIR | 0755) : (S_IFREG | 0755);
		buf->st_nlink = 1;
		buf->st_size = it->second->isDir ? 4096 : (off_t)it->second->data.size();
		buf->st_mtime = (time_t)it->second->mtimeSec;
		buf->st_atime = buf->st_mtime;
		buf->st_ctime = buf->st_mtime;
		return 0;
	}
	return ::stat(raw, buf);
}

int Platform::unlink(const char* raw) {
	std::string p = normPath(raw);
	if (isRamPath(p)) {
		auto it = g_ramFs.find(p);
		if (it == g_ramFs.end()) { errno = ENOENT; return -1; }
		if (it->second->isDir) { errno = EISDIR; return -1; }
		g_ramFs.erase(it);
		return 0;
	}
	errno = EROFS;
	return -1;
}

int Platform::rename(const char* rawFrom, const char* rawTo) {
	std::string f = normPath(rawFrom);
	std::string t = normPath(rawTo);
	if (isRamPath(f) && isRamPath(t)) {
		auto it = g_ramFs.find(f);
		if (it == g_ramFs.end()) { errno = ENOENT; return -1; }
		if (f == t) return 0;
		if (it->second->isDir) {
			std::string fPrefix = f + "/";
			std::vector<std::pair<std::string, std::shared_ptr<RamNode>>> moved;
			for (auto jt = g_ramFs.begin(); jt != g_ramFs.end(); ) {
				if (jt->first == f || jt->first.compare(0, fPrefix.size(), fPrefix) == 0) {
					std::string np = t + jt->first.substr(f.size());
					moved.push_back({np, std::move(jt->second)});
					jt = g_ramFs.erase(jt);
				} else {
					++jt;
				}
			}
			for (auto& kv : moved) g_ramFs[kv.first] = std::move(kv.second);
		} else {
			auto node = std::move(it->second);
			g_ramFs.erase(it);
			g_ramFs[t] = std::move(node);
		}
		return 0;
	}
	errno = EROFS;
	return -1;
}

int Platform::mkdir(const char* raw) {
	std::string p = normPath(raw);
	if (isRamPath(p)) {
		if (g_ramFs.count(p)) { errno = EEXIST; return -1; }
		auto d = std::make_shared<RamNode>();
		d->isDir = true;
		d->mtimeSec = g_rtcBaseUnix + g_virtualMicros / 1000000ULL;
		g_ramFs[p] = std::move(d);
		return 0;
	}
	errno = EROFS;
	return -1;
}

int Platform::rmdir(const char* raw) {
	std::string p = normPath(raw);
	if (isRamPath(p)) {
		auto it = g_ramFs.find(p);
		if (it == g_ramFs.end()) { errno = ENOENT; return -1; }
		if (!it->second->isDir) { errno = ENOTDIR; return -1; }
		std::string prefix = p + "/";
		for (const auto& kv : g_ramFs) {
			if (kv.first.compare(0, prefix.size(), prefix) == 0) { errno = ENOTEMPTY; return -1; }
		}
		g_ramFs.erase(it);
		return 0;
	}
	errno = EROFS;
	return -1;
}

U32 Platform::removeAll(const char* raw) {
	std::string p = normPath(raw);
	if (!isRamPath(p)) return 0;
	std::string prefix = p + "/";
	U32 removed = 0;
	for (auto it = g_ramFs.begin(); it != g_ramFs.end(); ) {
		if (it->first == p || it->first.compare(0, prefix.size(), prefix) == 0) {
			it = g_ramFs.erase(it);
			removed++;
		} else {
			++it;
		}
	}
	return removed;
}

int Platform::utime(const char* raw, Utimbuf* times) {
	std::string p = normPath(raw);
	if (isRamPath(p)) {
		auto it = g_ramFs.find(p);
		if (it == g_ramFs.end()) { errno = ENOENT; return -1; }
		it->second->mtimeSec = times ? (uint64_t)times->modtime : (g_rtcBaseUnix + g_virtualMicros / 1000000ULL);
		return 0;
	}
	return 0;
}

void Platform::listNodes(BString nativePath, std::vector<ListNodeResult>& results) {
	std::string p = normPath(nativePath.c_str());
	if (!isRamPath(p)) return;
	std::string prefix = p + "/";
	for (const auto& kv : g_ramFs) {
		if (kv.first.size() > prefix.size() && kv.first.compare(0, prefix.size(), prefix) == 0) {
			std::string rest = kv.first.substr(prefix.size());
			if (rest.find('/') == std::string::npos) {
				results.push_back(ListNodeResult(BString::copy(rest.c_str()), kv.second->isDir));
			}
		}
	}
}

S64 Platform::readFd(int fd, void* buf, size_t len) {
	if (RamOpenFd* r = getRamFd(fd)) {
		if (!r->node) { errno = EBADF; return -1; }
		const auto& data = r->node->data;
		if (r->pos < 0 || (size_t)r->pos >= data.size()) return 0;
		size_t avail = data.size() - (size_t)r->pos;
		size_t n = std::min(len, avail);
		memcpy(buf, data.data() + r->pos, n);
		r->pos += (int64_t)n;
		return (S64)n;
	}
	return (S64)::read(fd, buf, len);
}

S64 Platform::writeFd(int fd, const void* buf, size_t len) {
	if (RamOpenFd* r = getRamFd(fd)) {
		if (!r->node) { errno = EBADF; return -1; }
		auto& data = r->node->data;
		if (r->flags & O_APPEND) r->pos = (int64_t)data.size();
		if (r->pos < 0) r->pos = 0;
		size_t endPos = (size_t)r->pos + len;
		if (endPos > data.size()) data.resize(endPos, 0);
		if (len) memcpy(data.data() + r->pos, buf, len);
		r->pos = (int64_t)endPos;
		r->node->mtimeSec = g_rtcBaseUnix + g_virtualMicros / 1000000ULL;
		return (S64)len;
	}
	return (S64)::write(fd, buf, len);
}

S64 Platform::pwriteFd(int fd, const void* buf, size_t len, S64 offset) {
	if (RamOpenFd* r = getRamFd(fd)) {
		if (offset < 0) { errno = EINVAL; return -1; }
		if (!r->node) { errno = EBADF; return -1; }
		auto& data = r->node->data;
		size_t endPos = (size_t)offset + len;
		if (endPos > data.size()) data.resize(endPos, 0);
		if (len) memcpy(data.data() + offset, buf, len);
		r->node->mtimeSec = g_rtcBaseUnix + g_virtualMicros / 1000000ULL;
		return (S64)len;
	}
	return (S64)::pwrite(fd, buf, len, (off_t)offset);
}

S64 Platform::seekFd(int fd, S64 offset, int whence) {
	if (RamOpenFd* r = getRamFd(fd)) {
		if (!r->node) { errno = EBADF; return -1; }
		int64_t base = 0;
		if (whence == SEEK_CUR) base = r->pos;
		else if (whence == SEEK_END) base = (int64_t)r->node->data.size();
		else if (whence != SEEK_SET) { errno = EINVAL; return -1; }
		int64_t np = base + offset;
		if (np < 0) { errno = EINVAL; return -1; }
		r->pos = np;
		return (S64)np;
	}
	return (S64)lseek64(fd, offset, whence);
}

int Platform::truncateFd(int fd, S64 len) {
	if (RamOpenFd* r = getRamFd(fd)) {
		if (len < 0) { errno = EINVAL; return -1; }
		if (!r->node) { errno = EBADF; return -1; }
		r->node->data.resize((size_t)len, 0);
		r->node->mtimeSec = g_rtcBaseUnix + g_virtualMicros / 1000000ULL;
		return 0;
	}
	return ::ftruncate(fd, (off_t)len);
}

int Platform::closeFd(int fd) {
	if (RamOpenFd* r = getRamFd(fd)) {
		r->active = false;
		r->node.reset();
		return 0;
	}
	return ::close(fd);
}

int Platform::allocateFd(int fd, U64 offset, U64 len) {
	if (RamOpenFd* r = getRamFd(fd)) {
		if (!r->node) return EBADF;
		size_t endPos = (size_t)(offset + len);
		if (endPos > r->node->data.size()) r->node->data.resize(endPos, 0);
		return 0;
	}
	return 0;
}

// ---- Platform hardware/memory helpers (deterministic, single-CPU) -----------

void Platform::init() {}
int Platform::nativeSocketPair(S32 socks[2]) { socks[0] = -1; socks[1] = -1; return -1; }
U32 Platform::getCpuFreqMHz() { return 1000; }
U32 Platform::getCpuCurScalingFreqMHz(U32) { return 1000; }
U32 Platform::getCpuMaxScalingFreqMHz(U32) { return 1000; }
U32 Platform::getCpuCount() { return 1; }
void Platform::openFileLocation(BString) {}
BString Platform::getResourceFilePath(BString location) { return location; }
void Platform::setCurrentThreadPriorityHigh() {}
void Platform::writeCodeToMemory(void*, U32, std::function<void()> cb) { cb(); }
void Platform::writeCodeToMemory(void*, U32, WriteCodeCallback cb, void* ctx) noexcept { cb(ctx); }
void Platform::clearInstructionCache(void*, U32) {}
U32 Platform::nanoSleep(U64) { return 0; }
U32 Platform::getPageAllocationGranularity() { return 1; }
U32 Platform::getPagePermissionGranularity() { return 1; }
U32 Platform::allocateNativeMemory(U64) { return 0; }
U32 Platform::updateNativePermission(U64, U32, U32) { return 0; }
void Platform::releaseNativeMemory(void* address, U64 len) {
	if (address && len) {
		munmap(address, (size_t)len);
	}
}
U8* Platform::alloc64kBlock(U32 count, bool executable) {
	size_t bytes = (size_t)count * 65536ULL;
	if (!bytes) return nullptr;
	int prot = PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0);
	void* p = mmap(nullptr, bytes, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return (p == MAP_FAILED) ? nullptr : (U8*)p;
}
U8* Platform::reserveNativeMemory64k(U32 count) { return alloc64kBlock(count, false); }
void Platform::commitNativeMemoryPage(void*) {}
bool platformHasBMI2() { return false; }
int Platform::getL1CacheSize() { return 32768; }
BString Platform::procStat() {
	return B("cpu  100 0 50 1000 0 0 0 0 0 0\ncpu0 100 0 50 1000 0 0 0 0 0 0\n");
}
bool isMainthread() { return true; }

// ---- Headless KNativeInput --------------------------------------------------

struct ChimeraInputEvent {
	enum Kind { Key, MouseMove, MouseBtn } kind;
	uint32_t code = 0;
	bool down = false;
	int x = 0, y = 0;
};

static bool g_inputPolled = false;

class ChimeraNativeInput : public KNativeInput {
public:
	U32 w = 640, h = 480;
	int mx = 320, my = 240;
	U32 btnMask = 0;
	U32 keyModMask = 0;
	bool lshiftDown = false, rshiftDown = false;
	bool lctrlDown = false, rctrlDown = false;
	bool laltDown = false, raltDown = false;
	bool capsLock = false, numLock = false, scrollLock = false;
	std::vector<ChimeraInputEvent> queue;

	void resetState() {
		mx = (int)w / 2;
		my = (int)h / 2;
		btnMask = 0;
		keyModMask = 0;
		lshiftDown = rshiftDown = false;
		lctrlDown = rctrlDown = false;
		laltDown = raltDown = false;
		capsLock = numLock = scrollLock = false;
		queue.clear();
	}

	void setScreenSize(U32 cx, U32 cy) override { w = cx; h = cy; }
	U32 screenWidth() override { return w; }
	U32 screenHeight() override { return h; }
	bool waitForEvent(U32) override { return !queue.empty(); }
	bool processEvents() override {
		g_inputPolled = true;
		auto evs = std::move(queue);
		queue.clear();
		for (const auto& ev : evs) {
			if (ev.kind == ChimeraInputEvent::Key) {
				key(ev.code, ev.code, ev.down ? 1 : 0);
			} else if (ev.kind == ChimeraInputEvent::MouseMove) {
				mouseMove(ev.x, ev.y, false);
			} else if (ev.kind == ChimeraInputEvent::MouseBtn) {
				mouseButton(ev.down ? 1 : 0, ev.code, ev.x, ev.y);
			}
		}
		return true;
	}
	void processCustomEvents(std::function<bool(bool, int, bool)>, std::function<bool(bool, int, int, int)>, std::function<bool(int, int)>) override {}
	bool mouseMove(int x, int y, bool relative) override {
		if (relative) { mx += x; my += y; } else { mx = x; my = y; }
		mx = std::clamp(mx, 0, (int)w - 1);
		my = std::clamp(my, 0, (int)h - 1);
		if (XServer* s = XServer::getServer(true)) s->mouseMove(mx, my, false);
		return true;
	}
	bool mouseWheel(int amount, int x, int y) override {
		if (XServer* s = XServer::getServer(true)) {
			const U32 btn = (amount > 0) ? 4 : 5;
			s->mouseButton(btn, x, y, true);
			s->mouseButton(btn, x, y, false);
		}
		return true;
	}
	bool mouseButton(U32 down, U32 button, int x, int y) override {
		mx = std::clamp(x, 0, (int)w - 1);
		my = std::clamp(y, 0, (int)h - 1);
		U32 bit = (button == 0) ? NATIVE_LEFT_BUTTON_MASK : (button == 1 ? NATIVE_MIDDLE_BUTTON_MASK : NATIVE_RIGHT_BUTTON_MASK);
		if (down) btnMask |= bit; else btnMask &= ~bit;
		// Chimera buttons 0/1/2 are Left/Middle/Right, which map directly to X11 buttons 1/2/3.
		if (XServer* s = XServer::getServer(true)) s->mouseButton(button + 1, mx, my, down != 0);
		return true;
	}
	bool key(U32 sdlScanCode, U32, U32 down) override {
		if (XServer* s = XServer::getServer(true)) {
			U32 x11Key = XKeyboard::sdl2x11(sdlScanCode);
			if (x11Key) {
				s->key(x11Key, down != 0);
			}
		}
		const bool pressed = (down != 0);
		switch (sdlScanCode) {
			case SDL_SCANCODE_LSHIFT: lshiftDown = pressed; break;
			case SDL_SCANCODE_RSHIFT: rshiftDown = pressed; break;
			case SDL_SCANCODE_LCTRL: lctrlDown = pressed; break;
			case SDL_SCANCODE_RCTRL: rctrlDown = pressed; break;
			case SDL_SCANCODE_LALT: laltDown = pressed; break;
			case SDL_SCANCODE_RALT: raltDown = pressed; break;
			case SDL_SCANCODE_CAPSLOCK: if (pressed) capsLock = !capsLock; break;
			case SDL_SCANCODE_NUMLOCKCLEAR: if (pressed) numLock = !numLock; break;
			case SDL_SCANCODE_SCROLLLOCK: if (pressed) scrollLock = !scrollLock; break;
			default: break;
		}
		keyModMask = 0;
		if (lshiftDown || rshiftDown) keyModMask |= NATIVE_SHIFT_MASK;
		if (lctrlDown || rctrlDown) keyModMask |= NATIVE_CONTROL_MASK;
		if (laltDown || raltDown) keyModMask |= NATIVE_ALT_MASK;
		if (capsLock) keyModMask |= NATIVE_CAPS_MASK;
		if (numLock) keyModMask |= NATIVE_NUM_MASK;
		if (scrollLock) keyModMask |= NATIVE_SCROLL_MASK;
		return true;
	}
	bool getMousePos(int* x, int* y, bool) override { if (x) *x = mx; if (y) *y = my; return true; }
	void setMousePos(int x, int y) override { mx = x; my = y; }
	void setMouseConfinement(bool) override {}
	U32 getInputModifiers() override { return btnMask | keyModMask; }
	void runOnUiThread(std::function<void()> cb) override { if (cb) cb(); }
};

// ---- Headless KNativeScreen (32-bit BGRA software framebuffer) --------------

class ChimeraNativeScreen : public KNativeScreen {
public:
	std::shared_ptr<ChimeraNativeInput> input;
	U32 w = 640, h = 480, bpp = 32;
	U32 lastUpdate = 0;
	bool presented = false;
	std::vector<uint32_t> fb;

	ChimeraNativeScreen(std::shared_ptr<ChimeraNativeInput> in) : input(std::move(in)) {
		fb.assign(w * h, 0xFF000000u);
	}
	KNativeInputPtr getInput() override { return input; }
	void setScreenSize(U32 cx, U32 cy) override {
		if (cx == 0 || cy == 0) return;
		if (cx != w || cy != h) {
			w = cx; h = cy;
			fb.assign((size_t)w * h, 0xFF000000u);
			input->setScreenSize(cx, cy);
		}
	}
	U32 screenBpp() override { return bpp; }
	U32 screenRate() override { return 60; }
	U32 screenWidth() override { return w; }
	U32 screenHeight() override { return h; }
	void setTitle(const BString&) override {}
	void showWindow(bool) override {}
	void getPos(S32& x, S32& y) override { x = 0; y = 0; }
	U32 getLastUpdateTime() override { return lastUpdate; }
	void clear() override { std::fill(fb.begin(), fb.end(), 0xFF000000u); }
	void putBitsOnWnd(U32, U8* bits, U32 bitsPerPixel, U32 srcPitch, S32 dstX, S32 dstY, U32 width, U32 height, U32* palette, bool isDirty) override {
		if (!bits || !bitsPerPixel || !srcPitch) return;
		if (isDirty) lastUpdate = KSystem::getMilliesSinceStart();
		for (U32 sy = 0; sy < height; sy++) {
			S32 ty = dstY + (S32)sy;
			if (ty < 0 || ty >= (S32)h) continue;
			U8* srcLine = bits + (size_t)srcPitch * sy;
			uint32_t* dstLine = fb.data() + (size_t)ty * w;
			for (U32 sx = 0; sx < width; sx++) {
				S32 tx = dstX + (S32)sx;
				if (tx < 0 || tx >= (S32)w) continue;
				uint32_t px = 0xFF000000u;
				if (bitsPerPixel == 32) {
					px = 0xFF000000u | ((uint32_t*)srcLine)[sx];
				} else if (bitsPerPixel == 24) {
					U8* p = srcLine + sx * 3;
					px = 0xFF000000u | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
				} else if (bitsPerPixel == 16) {
					U16 c = ((U16*)srcLine)[sx];
					uint32_t r = ((c >> 11) & 31) * 255 / 31;
					uint32_t g = ((c >> 5) & 63) * 255 / 63;
					uint32_t b = (c & 31) * 255 / 31;
					px = 0xFF000000u | (r << 16) | (g << 8) | b;
				} else if (bitsPerPixel == 8 && palette) {
					px = 0xFF000000u | palette[srcLine[sx]];
				}
				dstLine[tx] = px;
			}
		}
	}
	void present() override { presented = true; }
	bool presentedSinceLastCheck() override { bool p = presented; presented = false; return p; }
	void clearTextureCache(U32) override {}
	bool canBltToScreen() override { return true; }
	bool partialScreenShot(const BString&, U32, U32, U32, U32, U8*, U32) override { return false; }
	bool screenShot(const BString&, U8*, U32) override { return false; }
	bool saveBmp(const BString&, U8*, U32, U32, U32) override { return false; }
	void setCursor(const std::shared_ptr<XCursor>&) override {}
	void warpMouse(int x, int y) override { input->setMousePos(x, y); }
	bool isVisible() override { return true; }
	bool clipboardIsTextAvailable() override { return false; }
	BString clipboardGetText() override { return B(""); }
	void clipboardSetText(const char*) override {}
};

static std::shared_ptr<ChimeraNativeInput> g_input;
static std::shared_ptr<ChimeraNativeScreen> g_screen;
static KOpenGLPtr g_opengl;

void chimeraScreenConfigure(uint32_t w, uint32_t h, uint32_t bpp) {
	if (!g_input) g_input = std::make_shared<ChimeraNativeInput>();
	if (!g_screen) g_screen = std::make_shared<ChimeraNativeScreen>(g_input);
	g_screen->bpp = bpp;
	g_screen->setScreenSize(w, h);
}
const uint8_t* chimeraScreenBgra() {
	if (!g_screen) chimeraScreenConfigure(640, 480, 32);
	return (const uint8_t*)g_screen->fb.data();
}
uint32_t chimeraScreenWidth() { return g_screen ? g_screen->w : 640; }
uint32_t chimeraScreenHeight() { return g_screen ? g_screen->h : 480; }

void chimeraInputResetAll() {
	g_inputPolled = false;
	if (g_input) g_input->resetState();
}
void chimeraInputResetFrame() { g_inputPolled = false; }
void chimeraInputPushKey(uint32_t sdlScancode, bool down) {
	if (g_input) g_input->queue.push_back({ChimeraInputEvent::Key, sdlScancode, down, 0, 0});
}
void chimeraInputPushMouseMove(int x, int y) {
	if (g_input) g_input->queue.push_back({ChimeraInputEvent::MouseMove, 0, false, x, y});
}
void chimeraInputPushMouseButton(uint32_t button, bool down, int x, int y) {
	if (g_input) g_input->queue.push_back({ChimeraInputEvent::MouseBtn, button, down, x, y});
}
bool chimeraInputWasPolled() { return g_inputPolled; }

// ---- Minimal /dev/fb0 writing directly into ChimeraNativeScreen -------------

class ChimeraFbNode : public FsVirtualOpenNode {
public:
	ChimeraFbNode(const std::shared_ptr<FsNode>& node, U32 flags) : FsVirtualOpenNode(node, flags) {}
	U32 readNative(U8* buf, U32 len) override {
		if (!g_screen) return 0;
		const uint8_t* src = (const uint8_t*)g_screen->fb.data();
		size_t total = g_screen->fb.size() * 4;
		if (pos < 0 || (size_t)pos >= total) return 0;
		size_t n = std::min((size_t)len, total - (size_t)pos);
		memcpy(buf, src + pos, n);
		pos += (S64)n;
		return (U32)n;
	}
	U32 writeNative(U8* buf, U32 len) override {
		if (!g_screen) return 0;
		uint8_t* dst = (uint8_t*)g_screen->fb.data();
		size_t total = g_screen->fb.size() * 4;
		if (pos < 0 || (size_t)pos >= total) return 0;
		size_t n = std::min((size_t)len, total - (size_t)pos);
		memcpy(dst + pos, buf, n);
		pos += (S64)n;
		g_screen->lastUpdate = KSystem::getMilliesSinceStart();
		return (U32)n;
	}
	S64 seek(S64 p) override { pos = p; return pos; }
	S64 getFilePointer() override { return pos; }
	S64 length() override { return g_screen ? (S64)(g_screen->fb.size() * 4) : 0; }
	S64 pos = 0;
};

FsOpenNode* openDevFB(const std::shared_ptr<FsNode>& node, U32 flags, U32) {
	return new ChimeraFbNode(node, flags);
}

// ---- KNativeSystem / KNativeThread / PlatformOpenGL -------------------------

bool KNativeSystem::init(VideoOption, bool) {
	if (!g_input) g_input = std::make_shared<ChimeraNativeInput>();
	if (!g_screen) g_screen = std::make_shared<ChimeraNativeScreen>(g_input);
	return true;
}
void KNativeSystem::initWindow(U32 cx, U32 cy, U32 bpp, int, int, const BString&, U32, U32) {
	chimeraScreenConfigure(cx ? cx : 640, cy ? cy : 480, bpp ? bpp : 32);
}
void KNativeSystem::exit(const char* msg, U32) { if (msg) fprintf(stderr, "boxedwine exit: %s\n", msg); }
void KNativeSystem::forceShutdown(U32) {}
void KNativeSystem::cleanup() { g_opengl.reset(); }
void KNativeSystem::preReturnToUI() {}
void KNativeSystem::postQuit() {}
void KNativeSystem::processMainThreadCallbacks() {}
U32 KNativeSystem::getTicks() { return (U32)(g_virtualMicros / 1000ULL); }
bool KNativeSystem::getScreenDimensions(U32* w, U32* h) {
	if (w) *w = chimeraScreenWidth();
	if (h) *h = chimeraScreenHeight();
	return true;
}
BString KNativeSystem::getAppDirectory() { return B("/chimera-root/"); }
BString KNativeSystem::getLocalDirectory() { return B("/chimera-root/"); }
bool KNativeSystem::clipboardHasText() { return false; }
BString KNativeSystem::clipboardGetText() { return B(""); }
bool KNativeSystem::clipboardSetText(BString) { return false; }
U32 KNativeSystem::getDpiScale() { return 1000; }
KNativeInputPtr KNativeSystem::getCurrentInput() {
	if (!g_input) g_input = std::make_shared<ChimeraNativeInput>();
	return g_input;
}
KNativeScreenPtr KNativeSystem::getScreen() {
	if (!g_screen) chimeraScreenConfigure(640, 480, 32);
	return g_screen;
}
KOpenGLPtr KNativeSystem::getOpenGL(bool existingOnly) {
	if (!g_opengl && !existingOnly) {
#ifdef BOXEDWINE_OPENGL_CHIMERA
		if (KSystem::openglLib == "chimera") {
			g_opengl = chimeraBridgeGlCreate();
		}
#endif
#ifdef BOXEDWINE_OPENGL_OSMESA
		if (!g_opengl && KSystem::openglLib == "osmesa") {
			g_opengl = OsMesaGL::create();
		}
#endif
	}
	return g_opengl;
}
KVulkanPtr KNativeSystem::getVulkan() { return nullptr; }
void KNativeSystem::showScreen(bool) {}
void KNativeSystem::tick() {}
void KNativeSystem::warpMouse(S32 x, S32 y) { if (g_input) g_input->setMousePos(x, y); }
void KNativeSystem::scheduledNewThread(KThread*) {}
void KNativeSystem::changeScreenSize(U32 cx, U32 cy) { if (g_screen) g_screen->setScreenSize(cx, cy); }
void KNativeSystem::moveWindow(const std::shared_ptr<XWindow>&) {}
void KNativeSystem::showWindow(const std::shared_ptr<XWindow>&, bool) {}
void KNativeSystem::focusVulkanWindow(U32) {}
void KNativeSystem::closeVulkanWindow(U32) {}
void KNativeSystem::shutdown() { g_opengl.reset(); }

void KNativeThread::sleep(U32) {}

#ifdef BOXEDWINE_OPENGL
void PlatformOpenGL::init() {}
void PlatformOpenGL::iterateFormats(std::function<void(const GLPixelFormatPtr&)>) {}
#endif

// ---- Headless KNativeAudio & 44.1 kHz KDspAudio mixer -----------------------

std::vector<std::shared_ptr<KNativeAudio>> KNativeAudio::availableAudio;
void KNativeAudio::init() {}
void KNativeAudio::shutdown() { availableAudio.clear(); }
std::shared_ptr<KNativeAudio> KNativeAudio::createNativeAudio() { return nullptr; }

static std::vector<int16_t> g_audioRing; // interleaved stereo at 44100 Hz

void chimeraAudioReset() { g_audioRing.clear(); }

void chimeraAudioRenderFrame(int16_t* outStereo, int pairs) {
	size_t want = (size_t)pairs * 2;
	size_t avail = std::min(want, g_audioRing.size());
	if (avail > 0) {
		memcpy(outStereo, g_audioRing.data(), avail * sizeof(int16_t));
		g_audioRing.erase(g_audioRing.begin(), g_audioRing.begin() + (ptrdiff_t)avail);
	}
	if (avail < want) {
		memset(outStereo + avail, 0, (want - avail) * sizeof(int16_t));
	}
}

BOXEDWINE_MUTEX KDspAudio::mutex;
BHashTable<U32, KDspAudioWeakPtr> KDspAudio::openAudios;
KDspAudio::~KDspAudio() {}
void KDspAudio::iterateOpenAudio(std::function<void(KDspAudioPtr&)> cb) {
	for (auto& kv : openAudios) {
		if (auto sp = kv.value.lock()) cb(sp);
	}
}

class ChimeraDspAudio : public KDspAudio {
public:
	bool opened = false;
	U32 fmt = AFMT_U8, freq = 11025, ch = 1, frag = 4096;
	U32 fracAcc = 0;

	void openAudio(U32 format, U32 f, U32 channels) override {
		fmt = format; freq = f ? f : 11025; ch = (channels == 2) ? 2 : 1;
		opened = true;
	}
	void soundEnabled() override {}
	bool isOpen() override { return opened; }
	void closeAudio() override { opened = false; }
	U32 writeAudio(U8* data, U32 len) override {
		if (!opened || !data || !len) return len;
		const size_t bps = (fmt == AFMT_S16_LE) ? 2 : 1;
		const size_t frameBytes = bps * ch;
		const size_t frames = len / frameBytes;
		for (size_t i = 0; i < frames; i++) {
			int16_t l = 0, r = 0;
			if (fmt == AFMT_S16_LE) {
				l = (int16_t)(data[i * frameBytes] | (data[i * frameBytes + 1] << 8));
				r = (ch == 2) ? (int16_t)(data[i * frameBytes + 2] | (data[i * frameBytes + 3] << 8)) : l;
			} else {
				l = (int16_t)(((int)data[i * frameBytes] - 128) << 8);
				r = (ch == 2) ? (int16_t)(((int)data[i * frameBytes + 1] - 128) << 8) : l;
			}
			fracAcc += CHIMERA_AUDIO_RATE;
			while (fracAcc >= freq) {
				fracAcc -= freq;
				if (g_audioRing.size() < (size_t)CHIMERA_AUDIO_RATE * 2) {
					g_audioRing.push_back(l);
					g_audioRing.push_back(r);
				}
			}
		}
		return len;
	}
	U32 getFragmentSize() override { return frag; }
	void setFragmentSize(U32 s) override { frag = s ? s : 4096; }
	U32 getBufferSize() override { return 0; }
	U32 getBufferCapacity(U32) override { return 32768; }
	bool isWriteReady() override { return true; }
	void waitForEvents(BOXEDWINE_CONDITION&, U32) override {}
};

KDspAudioPtr KDspAudio::createDspAudio() { return std::make_shared<ChimeraDspAudio>(); }
void KDspAudio::shutdown() { openAudios.clear(); }

// Stub for native sockets (no host network in Chimera!)
class ChimeraStubInetSocket : public KSocketObject {
public:
	ChimeraStubInetSocket(U32 domain, U32 type, U32 protocol)
		: KSocketObject(KTYPE_NATIVE_SOCKET, domain, type, protocol) {
		error = -K_EAFNOSUPPORT;
	}
	U32 ioctl(KThread*, U32) override { return -K_ENOTTY; }
	S64 seek(S64) override { return -K_ESPIPE; }
	S64 length() override { return -1; }
	S64 getPos() override { return 0; }
	void setBlocking(bool b) override { blocking = b; }
	bool isBlocking() override { return blocking; }
	void setAsync(bool) override {}
	bool isAsync() override { return false; }
	KFileLock* getLock(KFileLock*) override { return nullptr; }
	U32 setLock(KFileLock*, bool) override { return -K_ENOLCK; }
	bool supportsLocks() override { return false; }
	bool isOpen() override { return false; }
	bool isReadReady() override { return false; }
	bool isWriteReady() override { return false; }
	void waitForEvents(BOXEDWINE_CONDITION&, U32) override {}
	U32 writeNative(U8*, U32) override { return -K_EPIPE; }
	U32 readNative(U8*, U32) override { return -K_ENOTCONN; }
	U32 stat(KProcess*, U32, bool) override { return -K_EBADF; }
	U32 map(KThread*, U32, U32, S32, S32, U64) override { return 0; }
	bool canMap() override { return false; }
	BString selfFd() override { return B("socket:[disabled]"); }
	U32 accept(KThread*, const KFileDescriptorPtr&, U32, U32, U32) override { return -K_EOPNOTSUPP; }
	U32 bind(KThread*, const KFileDescriptorPtr&, U32, U32) override { return -K_EAFNOSUPPORT; }
	U32 connect(KThread*, const KFileDescriptorPtr&, U32, U32) override { return -K_ENETUNREACH; }
	U32 getpeername(KThread*, const KFileDescriptorPtr&, U32, U32) override { return -K_ENOTCONN; }
	U32 getsockname(KThread*, const KFileDescriptorPtr&, U32, U32) override { return -K_ENOTCONN; }
	U32 getsockopt(KThread*, const KFileDescriptorPtr&, U32, U32, U32, U32) override { return -K_ENOPROTOOPT; }
	U32 listen(KThread*, const KFileDescriptorPtr&, U32) override { return -K_EOPNOTSUPP; }
	U32 recvfrom(KThread*, const KFileDescriptorPtr&, U32, U32, U32, U32, U32) override { return -K_ENOTCONN; }
	U32 recvmsg(KThread*, const KFileDescriptorPtr&, U32, U32) override { return -K_ENOTCONN; }
	U32 sendmsg(KThread*, const KFileDescriptorPtr&, U32, U32) override { return -K_EPIPE; }
	U32 sendto(KThread*, const KFileDescriptorPtr&, U32, U32, U32, U32, U32) override { return -K_ENETUNREACH; }
	U32 setsockopt(KThread*, const KFileDescriptorPtr&, U32, U32, U32, U32) override { return -K_ENOPROTOOPT; }
	U32 shutdown(KThread*, const KFileDescriptorPtr&, U32) override { return -K_ENOTCONN; }
};

std::shared_ptr<KSocketObject> KSocketObject::createInetSocket(U32 domain, U32 type, U32 protocol) {
	return std::make_shared<ChimeraStubInetSocket>(domain, type, protocol);
}

bool checkWaitingNativeSockets(int) { return false; }
void stopNativeSocketsThread() {}
bool doMainLoop() { return true; }
void sdlStatusBarConfigure(bool) {}
U32 fbGetBpp() { return 32; }

const std::vector<KEmulatedNetworkInterface>& getEmulatedNetworkInterfaces() {
	static const std::vector<KEmulatedNetworkInterface> empty;
	return empty;
}
FsOpenNode* openHosts(const std::shared_ptr<FsNode>& node, U32 flags, U32) {
	return new BufferAccess(node, flags, B("127.0.0.1\tlocalhost\n127.0.1.1\tBoxedwine\n::1\tip6-localhost ip6-loopback\n"));
}
FsOpenNode* openHostname(const std::shared_ptr<FsNode>& node, U32 flags, U32) {
	return new BufferAccess(node, flags, B("Boxedwine\n"));
}
FsOpenNode* openProcNetDev(const std::shared_ptr<FsNode>& node, U32 flags, U32) {
	return new BufferAccess(node, flags,
		B("Inter-|   Receive                                                |  Transmit\n"
		  " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"));
}

#if !defined(BOXEDWINE_OPENGL_OSMESA) && !defined(BOXEDWINE_OPENGL_CHIMERA)
void callOpenGL(CPU*, U32) {}
#endif
int getPixelFormats(PixelFormat*, int) { return 0; }
