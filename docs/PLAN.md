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
