#ifndef CHIMERA_BOXEDWINE_PLATFORM_H
#define CHIMERA_BOXEDWINE_PLATFORM_H

#include <cstdint>
#include <string>
#include <vector>

static constexpr const char* CHIMERA_RAM_ROOT = "/chimera-root";
static constexpr int CHIMERA_AUDIO_RATE = 44100;
static constexpr int CHIMERA_AUDIO_PAIRS_PER_FRAME = 735;

// Deterministic virtual time & instruction counters (unsigned long long matches BoxedWine's U64)
void chimeraClockReset(unsigned long long rtcStartUnixSeconds);
void chimeraAdvanceVirtualMicros(unsigned long long us);
void chimeraSetVirtualMicros(unsigned long long us);
unsigned long long chimeraGetVirtualMicros();
unsigned long long chimeraGetExecutedInstructions();
void chimeraAddExecutedInstructions(unsigned long long count);

// In-memory overlay filesystem under /chimera-root (zero host writes)
void chimeraRamFsReset();
void chimeraRamFsMkdirP(const std::string& path);
void chimeraRamFsPutFile(const std::string& path, const uint8_t* data, size_t len);
bool chimeraRamFsImportZipBytes(const uint8_t* zipData, size_t zipLen);
bool chimeraRamFsImportZipFile(const char* zipPath);
std::vector<uint8_t> chimeraRamFsExportZipBytes();
uint64_t chimeraRamFsDigest();
bool chimeraZipListFiles(const char* zipPath, std::vector<std::string>& outFiles);

// Headless video framebuffer (32-bit BGRA, updated by KNativeScreen & /dev/fb0)
void chimeraScreenConfigure(uint32_t w, uint32_t h, uint32_t bpp);
const uint8_t* chimeraScreenBgra();
uint32_t chimeraScreenWidth();
uint32_t chimeraScreenHeight();

// Headless audio mixer (44.1 kHz stereo, 735 pairs per 60 Hz frame)
void chimeraAudioReset();
void chimeraAudioRenderFrame(int16_t* outStereo, int pairs);

// Headless input injection & lag polling flag
void chimeraInputResetAll();
void chimeraInputResetFrame();
void chimeraInputPushKey(uint32_t sdlScancode, bool down);
void chimeraInputPushMouseMove(int x, int y);
void chimeraInputPushMouseButton(uint32_t button, bool down, int x, int y);
bool chimeraInputWasPolled();

// Optional x86-64 JIT execution toggle (false = interpreter, true = JIT)
extern bool g_chimeraUseJit;
void chimeraSetUseJit(bool useJit);

// Defined in patched source/kernel/kscheduler.cpp
void chimeraStepFrame(unsigned long long frameEndMicros, unsigned int instructionsPerQuantum, unsigned int microsPerQuantum);

#endif
