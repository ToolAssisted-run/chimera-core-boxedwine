# Building chimera-core-boxedwine

## Requirements

- Linux x86_64 host (Ubuntu 24.04 on CI)
- Meson, Ninja, GCC/G++ (C++20), Python 3, Git
- A [Chimera](https://github.com/ToolAssisted-run/chimera) checkout with miniBox built for both host (`build/meson-linux`) and C++ guest kit (`build/meson-cpp`, `-Dguest_cpp=true`), plus `chimera-run` and `test-packages`

## Build

```sh
export CHIMERA=/path/to/chimera
export MB="$CHIMERA/extern/chimera-common-minibox"

sh waterbox/apply-patches.sh
meson setup build/meson-native -Dminibox_dir="$MB"
ninja -C build/meson-native
MINIBOX_DIR="$MB" sh waterbox/setup-guest.sh
ninja -C build/meson-guest core.wbx
./waterbox/build-package.sh -m "$MB" -r "$CHIMERA"
```

To enable software OpenGL (OSMesa) support in addition to 2D/GDI, pass `-Dmesa_guest_dir=<path-to-guest-mesa>` (or set `MESA_GUEST_DIR`).

## Test scripts

```sh
./waterbox/run-gate.sh
python3 "$CHIMERA/tools/check-core-texts.py" .
"$CHIMERA/build/meson-linux/source/ui/test-packages" "$CHIMERA/build/Cores"
env -u DISPLAY ./waterbox/tests/run-frontend.sh --chimera-root "$CHIMERA"
```
