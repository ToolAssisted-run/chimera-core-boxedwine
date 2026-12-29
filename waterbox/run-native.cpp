/* Native reference driver for BoxedWine (identical CLI/hashes to run-wbx). */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

extern "C" {
int Init();
const char* GetLoadError();
void SetButton(int index, int state);
void SetAxis(int index, int value);
void SetRenderingEnabled(int enabled);
void FrameAdvance(uint64_t buttons);
int InputWasRead();
uint64_t GetFrameCount();
uint64_t GetExecutedTicks();
uint64_t GetMachineTimeNs();
const uint8_t* GetVideoBgra();
int GetVideoWidth();
int GetVideoHeight();
const int16_t* GetAudio();
int GetAudioSampleCount();
int GetMemoryDomainCount();
const char* GetMemoryDomainName(int i);
const uint8_t* GetMemoryDomainPtr(int i);
int64_t GetMemoryDomainSize(int i);
int GetSaveDataFileCount();
const char* GetSaveDataFileName(int i);
int64_t GetSaveDataFileSize(int i);
const uint8_t* GetSaveDataFileBuffer(int i);
}

static uint64_t fnv1a(const uint8_t* p, size_t n) {
	uint64_t h = 0xcbf29ce484222325ULL;
	for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001b3ULL; }
	return h;
}

struct Press { uint64_t start, len; int wire; };
struct AxisEv { uint64_t frame; int axis, value; };

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: run-native <work-dir> [--frames N] [--press S:L:W] [--axis F:A:V] [--export-save DIR] [--dump-bgra FILE] [--stall-ms N]\n");
		return 2;
	}
	const char* workdir = argv[1];
	uint64_t frames = 30;
	uint64_t stall_ms = 0;
	std::string export_save;
	std::string dump_bgra;
	std::vector<Press> presses;
	std::vector<AxisEv> axes;

	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = strtoull(argv[++i], nullptr, 10);
		else if (!strcmp(argv[i], "--stall-ms") && i + 1 < argc) stall_ms = strtoull(argv[++i], nullptr, 10);
		else if (!strcmp(argv[i], "--export-save") && i + 1 < argc) export_save = argv[++i];
		else if (!strcmp(argv[i], "--dump-bgra") && i + 1 < argc) dump_bgra = argv[++i];
		else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
			Press p{};
			sscanf(argv[++i], "%lu:%lu:%d", &p.start, &p.len, &p.wire);
			presses.push_back(p);
		} else if (!strcmp(argv[i], "--axis") && i + 1 < argc) {
			AxisEv a{};
			sscanf(argv[++i], "%lu:%d:%d", &a.frame, &a.axis, &a.value);
			axes.push_back(a);
		}
	}

	char cwd[1024];
	if (!getcwd(cwd, sizeof(cwd))) cwd[0] = '\0';
	std::string absExport = export_save;
	if (!absExport.empty() && absExport[0] != '/') absExport = std::string(cwd) + "/" + absExport;
	std::string absDump = dump_bgra;
	if (!absDump.empty() && absDump[0] != '/') absDump = std::string(cwd) + "/" + absDump;

	if (chdir(workdir) != 0) { perror(workdir); return 1; }
	if (Init() != 1) {
		fprintf(stderr, "init failed: %s\n", GetLoadError());
		return 1;
	}

	uint64_t video_acc = 0xcbf29ce484222325ULL;
	uint64_t audio_acc = 0xcbf29ce484222325ULL;
	uint64_t polled = 0;

	uint8_t btnSent[128] = {};
	for (uint64_t f = 0; f < frames; f++) {
		if (stall_ms > 0 && f == frames / 2) {
			struct timespec ts = { (time_t)(stall_ms / 1000), (long)((stall_ms % 1000) * 1000000UL) };
			nanosleep(&ts, nullptr);
		}
		for (const auto& a : axes) {
			if (f == a.frame) SetAxis(a.axis, a.value);
		}
		uint8_t btnWant[128] = {};
		for (const auto& p : presses) {
			if (p.wire >= 0 && p.wire < 128 && f >= p.start && f < p.start + p.len) btnWant[p.wire] = 1;
		}
		for (int w = 0; w < 128; w++) {
			if (btnWant[w] != btnSent[w]) {
				SetButton(w, btnWant[w]);
				btnSent[w] = btnWant[w];
			}
		}
		FrameAdvance(0);
		if (InputWasRead()) polled++;

		size_t vw = (size_t)GetVideoWidth(), vh = (size_t)GetVideoHeight();
		video_acc ^= fnv1a(GetVideoBgra(), vw * vh * 4);
		video_acc *= 0x100000001b3ULL;

		size_t ac = (size_t)GetAudioSampleCount();
		audio_acc ^= fnv1a((const uint8_t*)GetAudio(), ac * 4);
		audio_acc *= 0x100000001b3ULL;
	}

	printf("frames=%lu ticks=%lu time_ns=%lu polled=%lu video=%016lx audio=%016lx domains=[",
	       (unsigned long)GetFrameCount(), (unsigned long)GetExecutedTicks(),
	       (unsigned long)GetMachineTimeNs(), (unsigned long)polled,
	       (unsigned long)video_acc, (unsigned long)audio_acc);
	int nd = GetMemoryDomainCount();
	for (int d = 0; d < nd; d++) {
		const uint8_t* ptr = GetMemoryDomainPtr(d);
		size_t sz = (size_t)GetMemoryDomainSize(d);
		printf("%s%s=%016lx", d ? "," : "", GetMemoryDomainName(d), (unsigned long)(ptr && sz ? fnv1a(ptr, sz) : 0));
	}
	printf("]\n");

	if (!absDump.empty()) {
		size_t vw = (size_t)GetVideoWidth(), vh = (size_t)GetVideoHeight();
		FILE* f = fopen(absDump.c_str(), "wb");
		if (f) { fwrite(GetVideoBgra(), 1, vw * vh * 4, f); fclose(f); }
	}
	if (!absExport.empty()) {
		mkdir(absExport.c_str(), 0755);
		int ns = GetSaveDataFileCount();
		for (int s = 0; s < ns; s++) {
			const char* name = GetSaveDataFileName(s);
			size_t sz = (size_t)GetSaveDataFileSize(s);
			const uint8_t* buf = GetSaveDataFileBuffer(s);
			if (name && buf && sz) {
				std::string out = absExport + "/" + name;
				FILE* f = fopen(out.c_str(), "wb");
				if (f) { fwrite(buf, 1, sz, f); fclose(f); }
			}
		}
	}
	return 0;
}
