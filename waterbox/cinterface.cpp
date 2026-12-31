/* Chimera C ABI adapter for BoxedWine (single-threaded x86 interpreter +
 * Linux syscall layer + optional TinyCore/Wine rootfs + GDI/OSMesa).
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "boxedwine.h"
#include "chimera-platform.h"
#ifdef BOXEDWINE_OPENGL_CHIMERA
#include "chimera-gl-bridge.h"
#endif
#include "knativesystem.h"
#include "../extern/boxedwine/source/io/fszip.h"
#include "../extern/boxedwine/source/sdl/startupArgs.h"
#include "../extern/boxedwine/source/emulation/softmmu/kmemory_soft.h"
#include "../extern/boxedwine/source/x11/x11.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// ---- Keyboard & Mouse wire table (matches waterbox.config 1-to-1) -----------

static constexpr int NUM_BUTTONS = 103;
static const uint32_t kButtonScancode[NUM_BUTTONS] = {
	0, 0, 0, // 0..2: Mouse Left, Middle, Right
	SDL_SCANCODE_ESCAPE,
	SDL_SCANCODE_F1, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4,
	SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
	SDL_SCANCODE_F9, SDL_SCANCODE_F10, SDL_SCANCODE_F11, SDL_SCANCODE_F12,
	SDL_SCANCODE_SCROLLLOCK, SDL_SCANCODE_PAUSE, SDL_SCANCODE_GRAVE,
	SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5,
	SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0,
	SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_TAB,
	SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T,
	SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I, SDL_SCANCODE_O, SDL_SCANCODE_P,
	SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_BACKSLASH, SDL_SCANCODE_CAPSLOCK,
	SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G,
	SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L,
	SDL_SCANCODE_SEMICOLON, SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_RETURN, SDL_SCANCODE_LSHIFT,
	SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B,
	SDL_SCANCODE_N, SDL_SCANCODE_M, SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH,
	SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LCTRL, SDL_SCANCODE_LALT, SDL_SCANCODE_SPACE,
	SDL_SCANCODE_RALT, SDL_SCANCODE_RCTRL,
	SDL_SCANCODE_INSERT, SDL_SCANCODE_HOME, SDL_SCANCODE_PAGEUP,
	SDL_SCANCODE_DELETE, SDL_SCANCODE_END, SDL_SCANCODE_PAGEDOWN,
	SDL_SCANCODE_UP, SDL_SCANCODE_LEFT, SDL_SCANCODE_DOWN, SDL_SCANCODE_RIGHT,
	SDL_SCANCODE_NUMLOCKCLEAR,
	SDL_SCANCODE_KP_DIVIDE, SDL_SCANCODE_KP_MULTIPLY, SDL_SCANCODE_KP_MINUS,
	SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_PLUS,
	SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_6,
	SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3,
	SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_KP_0, SDL_SCANCODE_KP_PERIOD,
};

// ---- Minimal JSON helpers (no external JSON dependency) ---------------------

static bool readFileBytes(const char* path, std::vector<uint8_t>& out) {
	FILE* f = ::fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) { fclose(f); return false; }
	out.resize((size_t)n);
	if (n > 0 && fread(out.data(), 1, (size_t)n, f) != (size_t)n) { fclose(f); return false; }
	fclose(f);
	return true;
}

static bool readFileText(const char* path, std::string& out) {
	std::vector<uint8_t> b;
	if (!readFileBytes(path, b)) return false;
	out.assign((const char*)b.data(), b.size());
	return true;
}

static bool jsonGetString(const std::string& json, const char* key, std::string& out) {
	std::string pat = std::string("\"") + key + "\"";
	size_t p = json.find(pat);
	if (p == std::string::npos) return false;
	p = json.find(':', p + pat.size());
	if (p == std::string::npos) return false;
	p++;
	while (p < json.size() && std::isspace((unsigned char)json[p])) p++;
	if (p >= json.size()) return false;
	if (json[p] == '"') {
		p++;
		out.clear();
		while (p < json.size() && json[p] != '"') {
			if (json[p] == '\\' && p + 1 < json.size()) {
				p++;
				if (json[p] == 'n') out.push_back('\n');
				else if (json[p] == 't') out.push_back('\t');
				else out.push_back(json[p]);
			} else {
				out.push_back(json[p]);
			}
			p++;
		}
		return true;
	}
	size_t e = p;
	while (e < json.size() && !std::isspace((unsigned char)json[e]) && json[e] != ',' && json[e] != '}') e++;
	out = json.substr(p, e - p);
	return true;
}

static std::vector<std::string> jsonGetStringArray(const std::string& json, const char* key) {
	std::vector<std::string> out;
	std::string pat = std::string("\"") + key + "\"";
	size_t p = json.find(pat);
	if (p == std::string::npos) return out;
	p = json.find('[', p + pat.size());
	if (p == std::string::npos) return out;
	p++;
	while (p < json.size()) {
		while (p < json.size() && (std::isspace((unsigned char)json[p]) || json[p] == ',')) p++;
		if (p >= json.size() || json[p] == ']') break;
		if (json[p] == '"') {
			p++;
			std::string item;
			while (p < json.size() && json[p] != '"') {
				if (json[p] == '\\' && p + 1 < json.size()) p++;
				item.push_back(json[p++]);
			}
			if (p < json.size() && json[p] == '"') p++;
			out.push_back(item);
		} else {
			break;
		}
	}
	return out;
}

static std::string basenameOf(const std::string& p) {
	size_t s = p.find_last_of("/\\");
	return (s == std::string::npos) ? p : p.substr(s + 1);
}

static bool fileExists(const std::string& p) {
	FILE* f = ::fopen(p.c_str(), "rb");
	if (!f) return false;
	fclose(f);
	return true;
}

static std::string resolveMounted(const std::string& name) {
	std::string base = basenameOf(name);
	if (fileExists(base)) return base;
	return name;
}

static std::string toLowerStr(std::string s) {
	for (char& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

static bool endsWithCI(const std::string& s, const char* suffix) {
	std::string ls = toLowerStr(s);
	std::string suf = toLowerStr(suffix);
	return ls.size() >= suf.size() && ls.compare(ls.size() - suf.size(), suf.size(), suf) == 0;
}

// ---- Core state -------------------------------------------------------------

static char g_loadError[512] = "";
static bool g_running = false;
static uint64_t g_frameCount = 0;
static uint32_t g_cpuMhz = 500;
static std::string g_winVer = "win98";
static std::string g_d3dRenderer = "gdi";
static std::string g_autoDllOverrides;
static std::string g_userDllOverrides;
static uint8_t g_btnSet[NUM_BUTTONS] = {};
static uint8_t g_btnPrev[NUM_BUTTONS] = {};
static int32_t g_axis[2] = { 32768, 32768 };
static int g_lastMouseX = -1, g_lastMouseY = -1;
static int16_t g_audioBuf[CHIMERA_AUDIO_PAIRS_PER_FRAME * 2] = {};
static std::vector<uint8_t> g_saveZip;
static std::vector<uint8_t> g_stateDomain; // live snapshot domain (registers + RAM digest + frame)

static void appendDllOverride(std::string& dst, const std::string& entry) {
	if (entry.empty()) return;
	if (!dst.empty() && dst.back() != ';') dst.push_back(';');
	dst += entry;
}

static std::string dllStemLower(const std::string& path) {
	std::string base = toLowerStr(basenameOf(path));
	size_t dot = base.rfind('.');
	if (dot != std::string::npos) base.resize(dot);
	return base;
}

static std::string trimStr(const std::string& s) {
	size_t a = 0;
	while (a < s.size() && std::isspace((unsigned char)s[a])) a++;
	size_t b = s.size();
	while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
	return s.substr(a, b - a);
}

// BoxedWine mounts -zip archives in order with earlier zips taking priority on
// overlapping paths (FsZip::init skips paths that already exist). Users
// naturally list base rootfs first and add-on runtime layers (e.g. vbrun6)
// second, while BoxedWine Wine+TinyCore pairs use depends.txt/fullfills.txt.
// Reverse user order so later add-on layers override earlier ones, then keep
// every depended-on base archive underneath the archive that depends on it.
static std::vector<std::string> orderRootfsZips(const std::vector<std::string>& in) {
	const size_t n = in.size();
	if (n <= 1) return in;
	std::vector<std::string> base(n), dep(n), ful(n);
	for (size_t i = 0; i < n; i++) {
		base[i] = toLowerStr(basenameOf(in[i]));
		BString tmp;
		if (FsZip::readFileFromZip(BString::copy(in[i].c_str()), B("depends.txt"), tmp)) {
			dep[i] = toLowerStr(trimStr(tmp.c_str()));
		}
		tmp = B("");
		if (FsZip::readFileFromZip(BString::copy(in[i].c_str()), B("fullfills.txt"), tmp)) {
			ful[i] = toLowerStr(trimStr(tmp.c_str()));
		}
	}
	auto dependsOn = [&](size_t a, size_t b) {
		return !dep[a].empty() && (dep[a] == base[b] || (!ful[b].empty() && dep[a] == ful[b]));
	};
	std::vector<size_t> order;
	order.reserve(n);
	for (size_t i = n; i > 0; i--) order.push_back(i - 1);
	for (size_t iter = 0; iter < n * n; iter++) {
		bool moved = false;
		for (size_t p = 0; p < n && !moved; p++) {
			for (size_t q = p + 1; q < n; q++) {
				if (dependsOn(order[q], order[p]) && !dependsOn(order[p], order[q])) {
					size_t baseIdx = order[p];
					order.erase(order.begin() + (ptrdiff_t)p);
					order.insert(order.begin() + (ptrdiff_t)q, baseIdx);
					moved = true;
					break;
				}
			}
		}
		if (!moved) break;
	}
	std::vector<std::string> out;
	out.reserve(n);
	for (size_t idx : order) out.push_back(in[idx]);
	return out;
}

static bool isModifierScancode(uint32_t sc) {
	return sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT ||
	       sc == SDL_SCANCODE_LCTRL || sc == SDL_SCANCODE_RCTRL ||
	       sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT ||
	       sc == SDL_SCANCODE_CAPSLOCK || sc == SDL_SCANCODE_NUMLOCKCLEAR ||
	       sc == SDL_SCANCODE_SCROLLLOCK;
}

static std::string resolveZipProgram(const std::string& rawProgram, const std::vector<std::string>& zipEntries) {
	std::string want = trimStr(rawProgram);
	if (want.size() >= 2 && ((want.front() == '"' && want.back() == '"') || (want.front() == '\'' && want.back() == '\''))) {
		want = trimStr(want.substr(1, want.size() - 2));
	}
	for (char& c : want) if (c == '\\') c = '/';
	while (want.size() >= 2 && want[0] == '.' && want[1] == '/') want.erase(0, 2);
	while (!want.empty() && want.front() == '/') want.erase(want.begin());
	std::string wantLower = toLowerStr(want);
	if (wantLower.compare(0, 7, "c:/app/") == 0) {
		want = want.substr(7);
		wantLower = wantLower.substr(7);
	}
	if (want.empty()) return want;

	auto findExactCI = [&](const std::string& targetLower) -> std::string {
		for (const auto& e : zipEntries) {
			if (toLowerStr(e) == targetLower) return e;
		}
		return "";
	};
	auto findBasenameCI = [&](const std::string& targetBaseLower) -> std::string {
		std::string best;
		int bestDepth = 1 << 30;
		std::string bestLower;
		for (const auto& e : zipEntries) {
			if (toLowerStr(basenameOf(e)) != targetBaseLower) continue;
			int depth = (int)std::count(e.begin(), e.end(), '/');
			std::string el = toLowerStr(e);
			if (best.empty() || depth < bestDepth || (depth == bestDepth && el < bestLower)) {
				best = e;
				bestDepth = depth;
				bestLower = el;
			}
		}
		return best;
	};

	const bool hasExt = endsWithCI(wantLower, ".exe") || endsWithCI(wantLower, ".bat");
	if (std::string m = findExactCI(wantLower); !m.empty()) return m;
	if (!hasExt) {
		if (std::string m = findExactCI(wantLower + ".exe"); !m.empty()) return m;
		if (std::string m = findExactCI(wantLower + ".bat"); !m.empty()) return m;
	}
	if (wantLower.find('/') == std::string::npos) {
		if (std::string m = findBasenameCI(wantLower); !m.empty()) return m;
		if (!hasExt) {
			if (std::string m = findBasenameCI(wantLower + ".exe"); !m.empty()) return m;
			if (std::string m = findBasenameCI(wantLower + ".bat"); !m.empty()) return m;
		}
	}
	return want;
}

static bool isPrimaryLaunchExt(const std::string& p) {
	return endsWithCI(p, ".elf") || endsWithCI(p, ".exe") || endsWithCI(p, ".bat") ||
	       endsWithCI(p, ".zip") || endsWithCI(p, ".iso") || endsWithCI(p, ".cue") ||
	       endsWithCI(p, ".bin");
}

static void patchWineUserRegKey(const std::string& section, const std::string& key, const std::string& value) {
	if (section.empty() || key.empty() || value.empty()) return;
	std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B(""), B("/home/username/.wine/user.reg"), true);
	if (!node) return;
	FsOpenNode* openNode = node->open(K_O_RDONLY);
	if (!openNode) return;
	std::string reg;
	U8 buffer[4096];
	U32 len;
	while ((len = openNode->readNative(buffer, sizeof(buffer))) > 0 && len != (U32)-1) {
		reg.append((const char*)buffer, len);
	}
	openNode->close();
	FsOpenNode::destroy(openNode);

	const std::string sectionLower = toLowerStr(section);
	const std::string keyPrefix = "\"" + toLowerStr(key) + "\"=";
	const std::string entry = "\"" + key + "\"=\"" + value + "\"";
	size_t insertAt = std::string::npos;
	bool inSection = false;
	bool replaced = false;

	for (size_t pos = 0; pos < reg.size(); ) {
		size_t next = reg.find('\n', pos);
		next = (next == std::string::npos) ? reg.size() : next + 1;
		std::string line = reg.substr(pos, next - pos);
		while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
		std::string lowerLine = toLowerStr(line);
		if (!line.empty() && line[0] == '[') {
			if (inSection) break;
			if (lowerLine == sectionLower ||
			    (lowerLine.size() > sectionLower.size() &&
			     lowerLine.compare(0, sectionLower.size(), sectionLower) == 0 &&
			     (lowerLine[sectionLower.size()] == ' ' || lowerLine[sectionLower.size()] == '\t'))) {
				inSection = true;
				insertAt = next;
			}
		} else if (inSection) {
			if (lowerLine.compare(0, keyPrefix.size(), keyPrefix) == 0) {
				if (lowerLine == toLowerStr(entry)) return;
				reg.replace(pos, line.size(), entry);
				replaced = true;
				break;
			}
			if (!line.empty() && line[0] == '#') insertAt = next;
		}
		pos = next;
	}
	if (!replaced) {
		if (insertAt == std::string::npos) {
			if (!reg.empty() && reg.back() != '\n') reg.push_back('\n');
			reg += "\n" + section + "\n";
			insertAt = reg.size();
		} else if (insertAt > 0 && reg[insertAt - 1] != '\n') {
			reg.insert(insertAt++, "\n");
		}
		reg.insert(insertAt, entry + "\n");
	}

	openNode = node->open(K_O_WRONLY | K_O_TRUNC);
	if (!openNode) return;
	openNode->writeNative((U8*)reg.data(), (U32)reg.size());
	openNode->close();
	FsOpenNode::destroy(openNode);
}

void chimeraPreLaunchHook(BString&, std::vector<BString>&, std::vector<BString>& envValues) {
	patchWineUserRegKey("[Software\\\\Wine]", "Version", g_winVer);
	patchWineUserRegKey("[Software\\\\Wine\\\\Direct3D]", "renderer", g_d3dRenderer);

	std::string combined = g_autoDllOverrides;
	appendDllOverride(combined, g_userDllOverrides);
	if (!combined.empty()) {
		bool merged = false;
		for (auto& ev : envValues) {
			if (ev.startsWith("WINEDLLOVERRIDES=")) {
				std::string cur = ev.c_str();
				if (!cur.empty() && cur.back() != '=' && cur.back() != ';') cur.push_back(';');
				cur += combined;
				ev = BString::copy(cur.c_str());
				merged = true;
				break;
			}
		}
		if (!merged) {
			std::string full = "WINEDLLOVERRIDES=" + combined;
			envValues.push_back(BString::copy(full.c_str()));
		}
	}
}

static int failInit(const char* key, const char* arg1 = nullptr, const char* arg2 = nullptr) {
	if (arg1 && arg2) snprintf(g_loadError, sizeof(g_loadError), "%s\x1f%s\x1f%s", key, arg1, arg2);
	else if (arg1) snprintf(g_loadError, sizeof(g_loadError), "%s\x1f%s", key, arg1);
	else snprintf(g_loadError, sizeof(g_loadError), "%s", key);
	fprintf(stderr, "boxedwine core: %s\n", g_loadError);
	g_running = false;
	return 0;
}

static void refreshStateDomain() {
	g_stateDomain.resize(64);
	uint64_t vals[8] = {
		g_frameCount,
		chimeraGetExecutedInstructions(),
		chimeraGetVirtualMicros(),
		chimeraRamFsDigest(),
		(uint64_t)KSystem::getProcessCount(),
		(uint64_t)KSystem::getRunningProcessCount(),
		(uint64_t)chimeraScreenWidth() | ((uint64_t)chimeraScreenHeight() << 32),
		0
	};
	memcpy(g_stateDomain.data(), vals, sizeof(vals));
}

extern "C" {

void SetGpuBridge(uint64_t fn) {
#ifdef BOXEDWINE_OPENGL_CHIMERA
	chimeraBridgeGlInstall(fn);
#else
	(void)fn;
#endif
}

int Init() {
	g_loadError[0] = '\0';
	g_running = false;
	g_frameCount = 0;
	g_winVer = "win98";
	g_d3dRenderer = "gdi";
	g_autoDllOverrides.clear();
	g_userDllOverrides.clear();
	memset(g_btnSet, 0, sizeof(g_btnSet));
	memset(g_btnPrev, 0, sizeof(g_btnPrev));
	g_axis[0] = 32768;
	g_axis[1] = 32768;
	g_lastMouseX = -1;
	g_lastMouseY = -1;
	chimeraInputResetAll();

	// Parse settings
	std::string settingsJson;
	readFileText("settings", settingsJson);

	std::string resolution = "640x480";
	std::string bppStr = "32";
	std::string renderer = "osmesa";
	std::string cpuMode = "interpreter";
	std::string winVer = "win98";
	std::string program;
	std::string arguments;
	std::string dllOverrides;
	std::string cpuMhzStr = "500";
	std::string rtcStr = "946684800";

	jsonGetString(settingsJson, "resolution", resolution);
	jsonGetString(settingsJson, "bpp", bppStr);
	jsonGetString(settingsJson, "renderer", renderer);
	jsonGetString(settingsJson, "cpu", cpuMode);
	jsonGetString(settingsJson, "windows_version", winVer);
	jsonGetString(settingsJson, "program", program);
	jsonGetString(settingsJson, "arguments", arguments);
	jsonGetString(settingsJson, "dll_overrides", dllOverrides);
	jsonGetString(settingsJson, "cpu_mhz", cpuMhzStr);
	jsonGetString(settingsJson, "rtc_start", rtcStr);

	chimeraSetUseJit(cpuMode == "jit");
	g_winVer = winVer;
	g_userDllOverrides = dllOverrides;
	g_cpuMhz = (uint32_t)std::clamp((int)strtol(cpuMhzStr.c_str(), nullptr, 10), 10, 2000);
	uint64_t rtcStart = (uint64_t)strtoull(rtcStr.c_str(), nullptr, 10);

	// Resolve slots
	std::string slotsJson;
	readFileText("slots", slotsJson);
	std::vector<std::string> gameFiles = jsonGetStringArray(slotsJson, "game");
	std::vector<std::string> rootfsFiles = jsonGetStringArray(slotsJson, "rootfs");
	std::vector<std::string> saveFiles = jsonGetStringArray(slotsJson, "savedata");

	if (gameFiles.empty()) {
		std::string romName;
		if (readFileText("rom.name", romName)) {
			while (!romName.empty() && (romName.back() == '\n' || romName.back() == '\r')) romName.pop_back();
			if (!romName.empty()) gameFiles.push_back(romName);
		}
	}
	if (gameFiles.empty() && fileExists("game")) {
		gameFiles.push_back("game");
	}
	if (gameFiles.empty()) {
		return failInit("error.no_game");
	}

	// Pick the primary launch file (allows companion .dll/.ocx files in any order).
	size_t primaryIdx = 0;
	for (size_t i = 0; i < gameFiles.size(); i++) {
		if (isPrimaryLaunchExt(gameFiles[i])) {
			primaryIdx = i;
			break;
		}
	}
	std::string gamePath = resolveMounted(gameFiles[primaryIdx]);
	if (!fileExists(gamePath)) {
		return failInit("error.not_read", gamePath.c_str());
	}

	// Resolve one or more rootfs/runtime .zip layers (also check firmware rootfs.zip fallback).
	std::vector<std::string> rootfsPaths;
	for (const auto& rf : rootfsFiles) {
		std::string rp = resolveMounted(rf);
		if (!fileExists(rp)) {
			return failInit("error.not_read", rp.c_str());
		}
		rootfsPaths.push_back(rp);
	}
	if (rootfsPaths.empty() && fileExists("rootfs.zip")) {
		rootfsPaths.push_back("rootfs.zip");
	}

	const bool isElf = endsWithCI(gamePath, ".elf");
	if (!isElf && rootfsPaths.empty()) {
		return failInit("error.no_rootfs", gamePath.c_str());
	}

	// Reset deterministic virtual clock, RAM overlay FS, and audio
	chimeraClockReset(rtcStart);
	chimeraRamFsReset();
	chimeraAudioReset();
	chimeraRamFsMkdirP(std::string(CHIMERA_RAM_ROOT) + "/tmp");
	chimeraRamFsMkdirP(std::string(CHIMERA_RAM_ROOT) + "/dev");
	chimeraRamFsMkdirP(std::string(CHIMERA_RAM_ROOT) + "/proc");
	chimeraRamFsMkdirP(std::string(CHIMERA_RAM_ROOT) + "/bin");
	chimeraRamFsMkdirP(std::string(CHIMERA_RAM_ROOT) + "/home/username");

	// Import savedata overlay.zip (supports both stored and deflate-compressed zips)
	if (!saveFiles.empty()) {
		std::string savePath = resolveMounted(saveFiles[0]);
		if (!fileExists(savePath)) {
			return failInit("error.not_read", savePath.c_str());
		}
		if (!chimeraRamFsImportZipFile(savePath.c_str())) {
			return failInit("error.bad_save", savePath.c_str());
		}
	}

	// Prepare startup arguments for BoxedWine
	std::vector<std::string> argvStr;
	argvStr.push_back("boxedwine");
	argvStr.push_back("-root");
	argvStr.push_back(CHIMERA_RAM_ROOT);
	argvStr.push_back("-resolution");
	argvStr.push_back(resolution);
	argvStr.push_back("-bpp");
	argvStr.push_back(bppStr);
	argvStr.push_back("-nosound"); // audio is still mixed deterministically via KDspAudio
	argvStr.push_back("-env");
	argvStr.push_back("WINEDEBUG=fixme-all");
	if (renderer == "opengl-hw") {
#ifdef BOXEDWINE_OPENGL_CHIMERA
		if (chimeraBridgeGlIsReady()) {
			argvStr.push_back("-opengl");
			argvStr.push_back("chimera");
			g_d3dRenderer = "gl";
		} else {
#ifdef BOXEDWINE_OPENGL_OSMESA
			fprintf(stderr, "boxedwine: OpenGL hardware bridge unavailable; falling back to software OpenGL (OSMesa)\n");
			argvStr.push_back("-opengl");
			argvStr.push_back("osmesa");
			g_d3dRenderer = "gl";
#else
			fprintf(stderr, "boxedwine: OpenGL hardware bridge unavailable; falling back to GDI\n");
			g_d3dRenderer = "gdi";
#endif
		}
#else
		fprintf(stderr, "boxedwine: OpenGL hardware bridge is not built into this binary; using GDI\n");
		g_d3dRenderer = "gdi";
#endif
	} else if (renderer == "osmesa") {
#ifdef BOXEDWINE_OPENGL_OSMESA
		argvStr.push_back("-opengl");
		argvStr.push_back("osmesa");
		g_d3dRenderer = "gl";
#else
		fprintf(stderr, "boxedwine: software OpenGL (OSMesa) is not built into this package; using GDI\n");
		g_d3dRenderer = "gdi";
#endif
	} else {
		g_d3dRenderer = "gdi";
	}
	std::vector<std::string> orderedRootfs = orderRootfsZips(rootfsPaths);
	for (const auto& rp : orderedRootfs) {
		argvStr.push_back("-zip");
		argvStr.push_back(rp);
	}

	// Use drive_c/app (NEVER dosdevices/c:, which is a symlink to ../drive_c inside rootfs.zip!)
	const std::string wineDriveC = std::string(CHIMERA_RAM_ROOT) + "/home/username/.wine/drive_c";
	const std::string appDirHost = wineDriveC + "/app";
	const std::string sys32Host = wineDriveC + "/windows/system32";
	const std::string appDirGuest = "/home/username/.wine/drive_c/app";

	auto stageCompanionFiles = [&](bool includePrimary, const std::string& targetDirHost) {
		for (size_t i = 0; i < gameFiles.size(); i++) {
			if (!includePrimary && i == primaryIdx) continue;
			std::string fp = resolveMounted(gameFiles[i]);
			std::vector<uint8_t> bytes;
			if (!readFileBytes(fp.c_str(), bytes)) {
				return failInit("error.not_read", fp.c_str());
			}
			std::string base = basenameOf(fp);
			chimeraRamFsPutFile(targetDirHost + "/" + base, bytes.data(), bytes.size());
			if (endsWithCI(base, ".dll") || endsWithCI(base, ".ocx")) {
				// Wine's system32 files are lowercase; stage lowercase so companion DLLs
				// shadow any matching builtin in the rootfs regardless of host filename case.
				chimeraRamFsPutFile(sys32Host + "/" + toLowerStr(base), bytes.data(), bytes.size());
				appendDllOverride(g_autoDllOverrides, dllStemLower(base) + "=n,b");
			}
		}
		return 1;
	};

	if (isElf) {
		std::vector<uint8_t> elfBytes;
		if (!readFileBytes(gamePath.c_str(), elfBytes) || elfBytes.size() < 52 ||
		    memcmp(elfBytes.data(), "\x7f" "ELF", 4) != 0) {
			return failInit("error.bad_elf", gamePath.c_str());
		}
		chimeraRamFsPutFile(std::string(CHIMERA_RAM_ROOT) + "/bin/app.elf", elfBytes.data(), elfBytes.size());
		argvStr.push_back("/bin/app.elf");
	} else if (endsWithCI(gamePath, ".exe") || endsWithCI(gamePath, ".bat")) {
		if (!stageCompanionFiles(true, appDirHost)) return 0;
		std::string base = basenameOf(gamePath);
		argvStr.push_back("-w");
		argvStr.push_back(appDirGuest);
		argvStr.push_back("/bin/wine");
		argvStr.push_back(base);
	} else if (endsWithCI(gamePath, ".zip")) {
		// Mount game .zip directly at /home/username/.wine/drive_c/app (copy-on-write via FsZip).
		argvStr.push_back("-mount");
		argvStr.push_back(gamePath);
		argvStr.push_back(appDirGuest);

		std::vector<std::string> zipEntries;
		chimeraZipListFiles(gamePath.c_str(), zipEntries);

		std::string chosenRel;
		if (!program.empty()) {
			chosenRel = resolveZipProgram(program, zipEntries);
		} else {
			// Auto-detect shallowest .exe/.bat inside the game archive (deprioritize uninstallers/installers).
			struct Cand { int prio; int depth; std::string lower; std::string rel; };
			std::vector<Cand> cands;
			for (const auto& e : zipEntries) {
				if (!endsWithCI(e, ".exe") && !endsWithCI(e, ".bat")) continue;
				std::string bl = toLowerStr(basenameOf(e));
				int prio = 0;
				if (bl.find("unins") != std::string::npos || bl == "setup.exe" || bl == "install.exe") prio = 1;
				int depth = (int)std::count(e.begin(), e.end(), '/');
				cands.push_back({prio, depth, toLowerStr(e), e});
			}
			std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
				if (a.prio != b.prio) return a.prio < b.prio;
				if (a.depth != b.depth) return a.depth < b.depth;
				return a.lower < b.lower;
			});
			if (!cands.empty()) chosenRel = cands.front().rel;
		}

		std::string workDir = appDirGuest;
		std::string stageDirHost = appDirHost;
		std::string targetExe = "explorer.exe";
		if (!chosenRel.empty()) {
			size_t slash = chosenRel.rfind('/');
			std::string exeDir;
			if (slash != std::string::npos) {
				exeDir = chosenRel.substr(0, slash);
				workDir = appDirGuest + "/" + exeDir;
				stageDirHost = appDirHost + "/" + exeDir;
				targetExe = chosenRel.substr(slash + 1);
			} else {
				targetExe = chosenRel;
			}
			// Auto-register any DLLs shipped alongside the executable inside the .zip.
			std::string dirPrefix = exeDir.empty() ? std::string() : (exeDir + "/");
			for (const auto& e : zipEntries) {
				if (!endsWithCI(e, ".dll") && !endsWithCI(e, ".ocx")) continue;
				if (dirPrefix.empty()) {
					if (e.find('/') == std::string::npos) {
						appendDllOverride(g_autoDllOverrides, dllStemLower(e) + "=n,b");
					}
				} else if (e.size() > dirPrefix.size() &&
				           e.compare(0, dirPrefix.size(), dirPrefix) == 0 &&
				           e.find('/', dirPrefix.size()) == std::string::npos) {
					appendDllOverride(g_autoDllOverrides, dllStemLower(e) + "=n,b");
				}
			}
		}
		if (!stageCompanionFiles(false, stageDirHost)) return 0;

		argvStr.push_back("-w");
		argvStr.push_back(workDir);
		argvStr.push_back("/bin/wine");
		argvStr.push_back(targetExe);
	} else if (endsWithCI(gamePath, ".iso") || endsWithCI(gamePath, ".cue") || endsWithCI(gamePath, ".bin")) {
		if (!stageCompanionFiles(false, appDirHost)) return 0;
		argvStr.push_back("-cdrom");
		argvStr.push_back(gamePath);
		argvStr.push_back("e");
		argvStr.push_back("/bin/wine");
		argvStr.push_back(program.empty() ? "explorer.exe" : program);
	} else {
		return failInit("error.bad_game", gamePath.c_str());
	}

	if (!arguments.empty()) {
		std::istringstream iss(arguments);
		std::string tok;
		while (iss >> tok) argvStr.push_back(tok);
	}

	std::vector<const char*> cargv;
	for (const auto& s : argvStr) cargv.push_back(s.c_str());

	KSystem::startMicroCounter();
	Platform::init();
	StartUpArgs startupArgs;
	if (!startupArgs.parseStartupArgs((int)cargv.size(), cargv.data())) {
		return failInit("error.startup_args");
	}
	if (!KNativeSystem::init(startupArgs.videoOption, true)) {
		return failInit("error.startup_args");
	}
	if (!startupArgs.apply()) {
		return failInit("error.launch_failed", gamePath.c_str());
	}

	g_running = true;
	refreshStateDomain();
	return 1;
}

const char* GetLoadError() { return g_loadError; }

void SetButton(int index, int state) {
	if (index >= 0 && index < NUM_BUTTONS) {
		g_btnSet[index] = state ? 1 : 0;
	}
}

void SetAxis(int index, int value) {
	if (index >= 0 && index < 2) {
		g_axis[index] = std::clamp(value, 0, 65535);
	}
}

void SetRenderingEnabled(int) {
	// Keep savestates bit-identical whether frames are drawn or skipped during turbo seeks.
}

void FrameAdvance(uint64_t buttons) {
	if (!g_running) return;
	// Chimera calls SetButton only on changes (deltas); keep g_btnSet persistent
	// across frames, and OR in buttons 0..63 from the bitmask for callers that skip SetButton.
	uint8_t btnNow[NUM_BUTTONS];
	memcpy(btnNow, g_btnSet, sizeof(btnNow));
	for (int i = 0; i < 64 && i < NUM_BUTTONS; i++) {
		if ((buttons >> i) & 1ULL) btnNow[i] = 1;
	}

	chimeraInputResetFrame();

	// Mouse position (0..65535 -> screen pixels)
	int mx = (int)(((int64_t)g_axis[0] * (int64_t)chimeraScreenWidth()) / 65536);
	int my = (int)(((int64_t)g_axis[1] * (int64_t)chimeraScreenHeight()) / 65536);
	if (mx != g_lastMouseX || my != g_lastMouseY) {
		chimeraInputPushMouseMove(mx, my);
		g_lastMouseX = mx;
		g_lastMouseY = my;
	}
	// Mouse buttons 0..2
	for (int b = 0; b < 3; b++) {
		if (btnNow[b] != g_btnPrev[b]) {
			chimeraInputPushMouseButton((uint32_t)b, btnNow[b] != 0, mx, my);
		}
	}
	// Keyboard buttons 3..102: modifier presses first, then regular keys, then modifier releases,
	// so same-frame combos (e.g. Shift+A) see the active modifier state.
	for (int k = 3; k < NUM_BUTTONS; k++) {
		if (btnNow[k] && !g_btnPrev[k] && isModifierScancode(kButtonScancode[k])) {
			chimeraInputPushKey(kButtonScancode[k], true);
		}
	}
	for (int k = 3; k < NUM_BUTTONS; k++) {
		if (btnNow[k] != g_btnPrev[k] && !isModifierScancode(kButtonScancode[k])) {
			chimeraInputPushKey(kButtonScancode[k], btnNow[k] != 0);
		}
	}
	for (int k = 3; k < NUM_BUTTONS; k++) {
		if (!btnNow[k] && g_btnPrev[k] && isModifierScancode(kButtonScancode[k])) {
			chimeraInputPushKey(kButtonScancode[k], false);
		}
	}
	memcpy(g_btnPrev, btnNow, sizeof(g_btnPrev));

	KNativeSystem::getCurrentInput()->processEvents();

	// Advance exactly 1/60s of virtual time (16666/16667 us alternating).
	// 1 MHz = 1,000 instructions per 1,000 us (1 ms) quantum.
	g_frameCount++;
	uint64_t frameEndMicros = (g_frameCount * 1000000ULL) / 60ULL;
	uint32_t instPerQuantum = std::max(10000u, g_cpuMhz * 1000u);
	uint32_t microsPerQuantum = 1000u;
	chimeraStepFrame(frameEndMicros, instPerQuantum, microsPerQuantum);

	chimeraAudioRenderFrame(g_audioBuf, CHIMERA_AUDIO_PAIRS_PER_FRAME);
	refreshStateDomain();
}

int IsRunning() { return g_running ? 1 : 0; }
int InputWasRead() { return chimeraInputWasPolled() ? 1 : 0; }
uint64_t GetFrameCount() { return g_frameCount; }
uint64_t GetExecutedTicks() { return chimeraGetExecutedInstructions(); }
uint64_t GetMachineTimeNs() { return chimeraGetVirtualMicros() * 1000ULL; }

const uint8_t* GetVideoBgra() { return chimeraScreenBgra(); }
int GetVideoWidth() { return (int)chimeraScreenWidth(); }
int GetVideoHeight() { return (int)chimeraScreenHeight(); }
int GetVsyncNumerator() { return 60; }
int GetVsyncDenominator() { return 1; }

const int16_t* GetAudio() { return g_audioBuf; }
int GetAudioSampleCount() { return CHIMERA_AUDIO_PAIRS_PER_FRAME; }

// ---- Save Data (overlay.zip) ------------------------------------------------

int GetSaveDataFileCount() {
	g_saveZip = chimeraRamFsExportZipBytes();
	return g_saveZip.empty() ? 0 : 1;
}
const char* GetSaveDataFileName(int i) { return (i == 0) ? "overlay.zip" : ""; }
int64_t GetSaveDataFileSize(int i) { return (i == 0) ? (int64_t)g_saveZip.size() : 0; }
const uint8_t* GetSaveDataFileBuffer(int i) { return (i == 0 && !g_saveZip.empty()) ? g_saveZip.data() : nullptr; }

// ---- Memory Domains ---------------------------------------------------------

int GetMemoryDomainCount() { return g_running ? 1 : 0; }
const char* GetMemoryDomainName(int i) { return (i == 0) ? "System State" : ""; }
const uint8_t* GetMemoryDomainPtr(int i) {
	if (i == 0) {
		refreshStateDomain();
		return g_stateDomain.data();
	}
	return nullptr;
}
int64_t GetMemoryDomainSize(int i) { return (i == 0) ? (int64_t)g_stateDomain.size() : 0; }
int GetMemoryDomainWritable(int) { return 0; }

} // extern "C"
