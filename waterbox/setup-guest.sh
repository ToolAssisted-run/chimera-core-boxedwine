#!/bin/sh
# Configures build/meson-guest for BoxedWine under miniBox's C++ guest kit.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/.." && pwd)"
mb="${MINIBOX_DIR:-}"
[ -n "$mb" ] || { echo "setup-guest.sh: set MINIBOX_DIR" >&2; exit 1; }
mb="$(cd "$mb" && pwd)"
sr="$mb/build/meson-cpp/guest-sysroot"
[ -f "$sr/lib/libstdc++.a" ] || { echo "miniBox C++ guest kit missing at $sr" >&2; exit 1; }
gccver="$(basename "$(ls -d "$sr"/include/c++/* | head -1)")"

sh "$here/apply-patches.sh"

mkdir -p "$root/build"
cross="$root/build/guest-cross.ini"
cat > "$cross" <<EOF
[binaries]
c = 'gcc'
cpp = 'g++'
ar = 'ar'
strip = 'strip'

[built-in options]
c_args = ['-specs=$sr/lib/musl-gcc.specs', '-mcmodel=large', '-mstack-protector-guard=global', '-fno-stack-protector', '-fno-pic', '-fno-pie', '-fcf-protection=none', '-Dthread_local=', '-D_Thread_local=', '-D__thread=']
cpp_args = ['-specs=$sr/lib/musl-gcc.specs', '-mcmodel=large', '-mstack-protector-guard=global', '-fno-stack-protector', '-fno-pic', '-fno-pie', '-fcf-protection=none', '-nostdinc++', '-I$sr/include/c++/$gccver', '-I$sr/include/c++/$gccver/x86_64-linux-musl', '-Dthread_local=', '-D_Thread_local=', '-D__thread=']
c_link_args = ['-specs=$sr/lib/musl-gcc.specs', '-mcmodel=large', '-fno-pic', '-fno-pie', '-static', '-no-pie']
cpp_link_args = ['-specs=$sr/lib/musl-gcc.specs', '-mcmodel=large', '-fno-pic', '-fno-pie', '-static', '-no-pie']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF

mesa_opt=""
if [ -n "${MESA_GUEST_DIR:-}" ] && [ -d "${MESA_GUEST_DIR:-}" ]; then
	mesa_opt="-Dmesa_guest_dir=$MESA_GUEST_DIR"
fi

rm -rf "$root/build/meson-guest"
meson setup "$root/build/meson-guest" "$root" --cross-file "$cross" \
	-Dguest_build=true -Dminibox_dir="$mb" $mesa_opt "$@"
