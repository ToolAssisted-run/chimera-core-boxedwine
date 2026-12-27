/* Chimera C ABI adapter for BoxedWine (single-threaded x86 interpreter +
 * Linux syscall layer + optional TinyCore/Wine rootfs + GDI/OSMesa).
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "boxedwine.h"
#include "chimera-platform.h"
#include "knativesystem.h"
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
static uint32_t g_cpuMhz = 100;
static uint8_t g_btnNow[NUM_BUTTONS] = {};
static uint8_t g_btnPrev[NUM_BUTTONS] = {};
static int32_t g_axis[2] = { 32768, 32768 };
static int g_lastMouseX = -1, g_lastMouseY = -1;
static int16_t g_audioBuf[CHIMERA_AUDIO_PAIRS_PER_FRAME * 2] = {};
static std::vector<uint8_t> g_saveZip;
static std::vector<uint8_t> g_stateDomain; // live snapshot domain (registers + RAM digest + frame)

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

int Init() {
	g_loadError[0] = '\0';
	g_running = false;
	g_frameCount = 0;
	memset(g_btnNow, 0, sizeof(g_btnNow));
	memset(g_btnPrev, 0, sizeof(g_btnPrev));
	g_axis[0] = 32768;
	g_axis[1] = 32768;
	g_lastMouseX = -1;
	g_lastMouseY = -1;

	// Parse settings
	std::string settingsJson;
	readFileText("settings", settingsJson);

	std::string resolution = "640x480";
	std::string bppStr = "32";
	std::string renderer = "gdi";
	std::string winVer = "win98";
	std::string program;
	std::string arguments;
	std::string cpuMhzStr = "100";
	std::string rtcStr = "946684800";

	jsonGetString(settingsJson, "resolution", resolution);
	jsonGetString(settingsJson, "bpp", bppStr);
	jsonGetString(settingsJson, "renderer", renderer);
	jsonGetString(settingsJson, "windows_version", winVer);
	jsonGetString(settingsJson, "program", program);
	jsonGetString(settingsJson, "arguments", arguments);
	jsonGetString(settingsJson, "cpu_mhz", cpuMhzStr);
	jsonGetString(settingsJson, "rtc_start", rtcStr);

	g_cpuMhz = (uint32_t)std::clamp((int)strtol(cpuMhzStr.c_str(), nullptr, 10), 10, 1000);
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

	std::string gamePath = resolveMounted(gameFiles[0]);
	if (!fileExists(gamePath)) {
		return failInit("error.not_read", gamePath.c_str());
	}

	std::string rootfsPath;
	if (!rootfsFiles.empty()) {
		rootfsPath = resolveMounted(rootfsFiles[0]);
		if (!fileExists(rootfsPath)) {
			return failInit("error.not_read", rootfsPath.c_str());
		}
	}

	const bool isElf = endsWithCI(gamePath, ".elf");
	if (!isElf && rootfsPath.empty()) {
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

	// Import savedata overlay.zip if present
	if (!saveFiles.empty()) {
		std::string savePath = resolveMounted(saveFiles[0]);
		std::vector<uint8_t> saveBytes;
		if (!readFileBytes(savePath.c_str(), saveBytes)) {
			return failInit("error.not_read", savePath.c_str());
		}
		if (!chimeraRamFsImportZipBytes(saveBytes.data(), saveBytes.size())) {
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
	if (renderer == "osmesa") {
		argvStr.push_back("-mesa");
	} else {
		argvStr.push_back("-env");
		argvStr.push_back("WINEDEBUG=-all");
	}
	if (!rootfsPath.empty()) {
		argvStr.push_back("-zip");
		argvStr.push_back(rootfsPath);
	}

	if (isElf) {
		std::vector<uint8_t> elfBytes;
		if (!readFileBytes(gamePath.c_str(), elfBytes) || elfBytes.size() < 52 ||
		    memcmp(elfBytes.data(), "\x7f" "ELF", 4) != 0) {
			return failInit("error.bad_elf", gamePath.c_str());
		}
		chimeraRamFsPutFile(std::string(CHIMERA_RAM_ROOT) + "/bin/app.elf", elfBytes.data(), elfBytes.size());
		argvStr.push_back("/bin/app.elf");
	} else if (endsWithCI(gamePath, ".exe") || endsWithCI(gamePath, ".bat")) {
		std::vector<uint8_t> exeBytes;
		if (!readFileBytes(gamePath.c_str(), exeBytes)) {
			return failInit("error.not_read", gamePath.c_str());
		}
		std::string base = basenameOf(gamePath);
		std::string appDir = std::string(CHIMERA_RAM_ROOT) + "/home/username/.wine/dosdevices/c:/app";
		chimeraRamFsPutFile(appDir + "/" + base, exeBytes.data(), exeBytes.size());
		argvStr.push_back("-w");
		argvStr.push_back("/home/username/.wine/dosdevices/c:/app");
		argvStr.push_back("/bin/wine");
		argvStr.push_back(base);
	} else if (endsWithCI(gamePath, ".zip")) {
		argvStr.push_back("-mount_drive");
		argvStr.push_back(gamePath);
		argvStr.push_back("d");
		argvStr.push_back("-w");
		argvStr.push_back("/home/username/.wine/dosdevices/d:");
		argvStr.push_back("/bin/wine");
		argvStr.push_back(program.empty() ? "explorer.exe" : program);
	} else if (endsWithCI(gamePath, ".iso") || endsWithCI(gamePath, ".cue") || endsWithCI(gamePath, ".bin")) {
		argvStr.push_back("-cdrom");
		argvStr.push_back("e:" + gamePath);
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
		g_btnNow[index] = state ? 1 : 0;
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
	// Buttons 0..63 also arrive in the 64-bit bitmask when SetButton isn't used
	for (int i = 0; i < 64 && i < NUM_BUTTONS; i++) {
		if ((buttons >> i) & 1ULL) g_btnNow[i] = 1;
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
		if (g_btnNow[b] != g_btnPrev[b]) {
			chimeraInputPushMouseButton((uint32_t)b, g_btnNow[b] != 0, mx, my);
		}
	}
	// Keyboard buttons 3..101
	for (int k = 3; k < NUM_BUTTONS; k++) {
		if (g_btnNow[k] != g_btnPrev[k]) {
			chimeraInputPushKey(kButtonScancode[k], g_btnNow[k] != 0);
		}
	}
	memcpy(g_btnPrev, g_btnNow, sizeof(g_btnPrev));
	memset(g_btnNow, 0, sizeof(g_btnNow)); // cleared for next frame's SetButton calls

	KNativeSystem::getCurrentInput()->processEvents();

	// Advance exactly 1/60s of virtual time (16666/16667 us alternating)
	g_frameCount++;
	uint64_t frameEndMicros = (g_frameCount * 1000000ULL) / 60ULL;
	uint32_t instPerQuantum = std::max(500u, g_cpuMhz * 100u);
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
