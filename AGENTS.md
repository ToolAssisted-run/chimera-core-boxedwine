# AGENTS.md - chimera-core-boxedwine

BoxedWine (32-bit x86 Linux / Wine) core for Chimera, wrapping upstream `danoon2/Boxedwine` (C++, GPL-2.0-or-later) in single-threaded deterministic interpreter mode as a miniBox guest (`boxedwine.chimeraCore`).

## Layout

- `extern/boxedwine` - upstream BoxedWine pinned as a git submodule (never edit in place; all upstream changes live in `patches/`).
- `patches/` - numbered patches applied by `waterbox/apply-patches.sh`.
- `waterbox/chimera-platform.{h,cpp}` - headless deterministic Chimera platform layer (virtual clock, in-memory `/chimera-root` overlay filesystem, 32-bit BGRA `KNativeScreen`, `/dev/fb0`, `KNativeInput`, 44.1 kHz `KDspAudio`, optional static OSMesa).
- `waterbox/sdl-shim/` - minimal `SDL3/SDL.h` scancode enum header eliminating SDL3 host dependencies.
- `waterbox/cinterface.cpp` - Chimera C ABI exports.
- `waterbox/run-native.cpp` & `waterbox/run-wbx.c` - native reference and miniBox host test drivers.
- `waterbox/tests/gen-x86-elf.py` - generates a 100% original 32-bit x86 static Linux ELF binary for public CI test scripts.
- `meson.build`, `meson_options.txt`, `waterbox/setup-guest.sh`, `waterbox/build-package.sh`, `waterbox/run-gate.sh`, `waterbox/tests/run-frontend.sh`.

## Build and test commands

With Chimera at `$CHIMERA` and `MB="$CHIMERA/extern/chimera-common-minibox"`:

```sh
sh waterbox/apply-patches.sh
meson setup build/meson-native -Dminibox_dir="$MB"
ninja -C build/meson-native
MINIBOX_DIR="$MB" sh waterbox/setup-guest.sh
ninja -C build/meson-guest core.wbx
./waterbox/build-package.sh -m "$MB" -r "$CHIMERA"
./waterbox/run-gate.sh
python3 "$CHIMERA/tools/check-core-texts.py" .
"$CHIMERA/build/meson-linux/source/ui/test-packages" "$CHIMERA/build/Cores"
env -u DISPLAY ./waterbox/tests/run-frontend.sh --chimera-root "$CHIMERA"
```

## Rules

- Keep prose plain and ASCII-only in `.md` files.
- Never commit TinyCore rootfs zips, Wine binaries, or Windows games.
- Keep `knativesocket.cpp` and `kbrowsersocket.cpp` excluded (zero network code).
- Every commit body starts with `For TASers:` and `Impact:`.
