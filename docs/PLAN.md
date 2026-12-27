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
