# Plan and Design Log - chimera-core-boxedwine

## Feasibility (2026-12-27, Chimera issue #885)

- **Upstream:** `danoon2/Boxedwine` pinned at `3381eccc19a5e7a3b9c6114f268bd347ad0ee3bd` (27.0.0 development line).
- **Licence:** GPL-2.0-or-later (bundled zlib/minizip under Zlib, Berkeley SoftFloat under BSD-3-Clause, libudfread under LGPL-2.1-or-later).
- **Single-threaded and deterministic:** Building without `BOXEDWINE_MULTI_THREADED` and without `BOXEDWINE_JIT` uses BoxedWine's cooperative single-threaded scheduler (`source/kernel/kscheduler.cpp`) and C++ x86 interpreter (`source/emulation/cpu/normal`) over `softmmu` (no SIGSEGV fastmem, no host threads, no x86 JIT code-cache portability hazards).
- **Virtual clock & RNG:** `patches/0001-chimera-hooks.patch` routes `Platform::getMicroCounter()`, `Platform::getSystemTimeAsMicroSeconds()`, and `schedulerMicroCounter()` through a deterministic virtual microsecond clock driven by frame boundaries and executed instruction quanta, and seeds `/dev/urandom` deterministically instead of `std::random_device`.
- **In-memory writable overlay filesystem:** `waterbox/chimera-platform.cpp` intercepts every `Platform::*` filesystem call under `/chimera-root` and stores all created/modified files in an ordered `std::map` inside guest RAM (zero host disk writes). Savestates capture all file changes automatically, and `GetSaveDataFile*` exports them as a deterministic `overlay.zip` (which `Init()` reloads from the `savedata` slot).
- **Video & audio:** `ChimeraNativeScreen` renders 8/16/24/32-bpp GDI blits and `/dev/fb0` writes directly into a 32-bit BGRA framebuffer with zero SDL3 dependency (via a minimal `SDL_SCANCODE_*` shim header). `ChimeraDspAudio` resamples OSS PCM writes to 44,100 Hz stereo (735 pairs per 60 Hz frame). Optional static OSMesa support is wired behind `-Dmesa_guest_dir`.
- **Public CI test coverage:** `waterbox/tests/gen-x86-elf.py` generates a 100% original 32-bit x86 static Linux ELF binary that exercises the x86 interpreter, `gettimeofday`, `/dev/urandom`, `/dev/fb0`, `nanosleep`, and `/tmp` overlay file import/export. Commercial Windows games and TinyCore+Wine rootfs zips are not bundled and were not run on CI.

## Decisions

### 2026-12-27: Initial port (owner-approved, Chimera issue #885)

- Start with single-threaded x86 interpreter + 2D/GDI software framebuffer (with optional static OSMesa build flag) and full in-memory overlay filesystem.
- Exclude host socket backends (`knativesocket.cpp`, `kbrowsersocket.cpp`) so the core contains zero network code.
- Provide `rootfs` (TinyCore + Wine `.zip`), `game` (`.exe`/`.bat`/`.zip`/`.iso`/`.cue`/`.bin`/`.elf`), and `savedata` (`overlay.zip`) project slots.

### 2026-12-28: Windows launch, archive, and offline runtime layering fixes (Chimera issue #888)

- Stage standalone `.exe`/`.bat` and companion files in `/home/username/.wine/drive_c/app` (instead of `dosdevices/c:`, which overwrote Wine's `c: -> ../drive_c` symlink from `rootfs.zip`).
- Mount `.zip` game archives directly at `/home/username/.wine/drive_c/app` via BoxedWine's `-mount` copy-on-write zip mount, auto-selecting the shallowest non-uninstaller `.exe`/`.bat` when `program` is blank.
- Support multiple `.zip` archives in the `rootfs` slot (e.g., split `Wine.zip` + `TinyCore.zip` plus offline runtime layers such as Visual Basic 6 DLLs), falling back to a `rootfs.zip` firmware file when the slot is empty.
- Support companion `.dll`/`.ocx` files alongside the game (staged into both the game directory and `drive_c/windows/system32`), auto-register `<stem>=n,b` in `WINEDLLOVERRIDES`, and expose a `dll_overrides` setting for explicit Wine DLL overrides.
- Apply the `windows_version` setting to `/home/username/.wine/user.reg` before process launch, fix `-cdrom` argument syntax, support DEFLATE-compressed `overlay.zip` imports, and route `BReadFile`/`BWriteFile`, `FsZipOpenNode` direct handles, and `Fs::deleteNativeDirAndAllFilesInDir` through the in-memory RAM filesystem hooks.
- Added synthetic `/bin/wine` x86 ELF probe tests in `waterbox/tests/gen-x86-elf.py` and `waterbox/run-gate.sh` covering stacked `rootfs` zips, `game.zip` auto-detection, companion DLLs, intact `dosdevices/c:` symlink traversal, `windows_version` registry patching, `WINEDLLOVERRIDES` merging, and `rootfs.zip` firmware fallback. Real commercial Windows games and Microsoft runtime DLLs remain excluded and untested on CI.

### 2026-12-29: Wine 11.0 boot speed, scheduler IPC budget, determinism, OSMesa option, and Wine error logging (Chimera issue #888)

- Fixed a 10x undercount in the per-frame instruction budget (`g_cpuMhz * 100u` gave 10 MIPS instead of 100 MIPS at 100 MHz) and raised the default `cpu_mhz` from 100 to 500 (range 10-2000) so Wine 11.0 finishes starting its services and drawing the first window in ~2 seconds of emulated time instead of ~75+ seconds of black screen.
- Raised `chimeraStepFrame`'s per-frame scheduling limit from 256 to 16,384 turns and accumulated fractional microsecond time across short yields so multi-process `wineserver` IPC no longer discards half of each frame's CPU budget.
- Fixed the `renderer=osmesa` option: replaced the invalid `-mesa` CLI flag (which stopped option parsing before `-zip` and failed with "Could not find -mesa") with `-opengl osmesa` when compiled with static OSMesa, and fall back cleanly to GDI with a log note when the build does not include guest Mesa.
- Changed default `WINEDEBUG` from `-all` to `fixme-all` (matching upstream BoxedWine) so missing DLL and runtime errors appear in Chimera's Core Log.
- Fixed host nondeterminism leaks discovered while running real Wine 11.0: seeded `syscall_getrandom` deterministically (instead of `std::random_device`), replaced glibc/musl-dependent `rand()` in ELF `AT_RANDOM` stack setup with a deterministic generator, routed `utimes`/`utimensat`/`utimesat64` and `KInotifyObject` timestamps through the virtual clock instead of host `time(nullptr)`, and guarded MSVC `__rdtsc()` in `normal_rdtsc` under `CHIMERA_CORE`.
- Verified locally with upstream `TinyCore15Wine11.0.zip` running Wine's built-in `notepad.exe` and `winemine.exe` (native and `core.wbx` match bit-for-bit on instruction count, video, audio, and System State hash across repeated runs), plus new public tests in `waterbox/run-gate.sh` (`wine:osmesa-flag`, `cpu:mhz-budget`, `WINEDEBUG=fixme-all`, and `getrandom` + `utime(NULL)` determinism in `time:virtual`). Commercial Windows games remain excluded and untested.

### 2026-12-29: Static Mesa 24.0.9 softpipe/OSMesa OpenGL and Wine Direct3D support (Chimera issue #895)

- Added `waterbox/setup-mesa.sh` (Mesa 24.0.9 softpipe + gallium OSMesa, static, no LLVM, pure C software rasterizer inside the sandbox) and wired it into `.github/workflows/chimera.yml` with build caching and `waterbox/mesa-LICENSE.txt` in `waterbox/package-licenses.json`.
- Fixed BoxedWine's static OSMesa integration: added `gles.cpp` for EGL dispatch fallback, linked Mesa's weak `pthread_mutexattr_*` symbols, fixed `KNativeSystem::getOpenGL` (`KSystem::openglLib == "osmesa"`), fixed `OsMesaGL::isAvailable()`, added `vis24` and `fbNativeConfigsSorted` in `XServer::initVisuals()`, fixed `KOpenGLMesa::glMakeCurrent` unbinding (`contextId == 0`) and zero-sized drawable handling, added `glCreatePbuffer` and cooperative `glRestoreCurrentContext` for single-threaded `CHIMERA_CORE`, and passed `-DGLH=<SDL3/SDL_opengl.h>` with `APIENTRY`/`APIENTRYP`.
- Patched `[Software\\Wine\\Direct3D]` `"renderer"` in `/home/username/.wine/user.reg` (`"gl"` under `osmesa`, `"gdi"` under `gdi`) and defaulted `renderer` to `osmesa` so DirectDraw, Direct3D, OpenGL, and GDI Windows applications work out of the box.
- Verified locally on `core.wbx` with upstream `TinyCore15Wine11.0.zip`: Wine's `ddraw_test.exe d3d` executed 2,499/2,499 Direct3D tests with 0 failures and 0 skipped (bit-for-bit identical instruction count, video, audio, and System State hashes across repeated runs), and `ddraw_test.exe visual` executed 279/279 3D rendering verification tests with 0 failures and 0 skipped. Commercial Windows games (SMBX-38A, Undertale, Truelab) remain excluded and untested.
