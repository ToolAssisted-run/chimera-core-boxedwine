#!/bin/bash
# Frontend test script for BoxedWine: runs boxedwine.chimeraCore through
# Chimera's real chimera-run on the synthetic 32-bit x86 ELF test program.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
chimera_root="${CHIMERA_ROOT:-}"
while [ $# -gt 0 ]; do
	case "$1" in
		--chimera-root) chimera_root="$2"; shift 2 ;;
		*) shift ;;
	esac
done
[ -n "$chimera_root" ] || for c in "$root/chimera-checkout" "$root/../chimera" "$HOME/chimera"; do
	[ -x "$c/build/meson-linux/chimera-run" ] && { chimera_root="$c"; break; }
done
[ -n "$chimera_root" ] || { echo "chimera checkout not found; pass --chimera-root <path>" >&2; exit 1; }
chimera_root="$(cd "$chimera_root" && pwd)"

crun="$chimera_root/build/meson-linux/chimera-run"
pkg="$chimera_root/build/Cores/boxedwine.chimeraCore"
gen="$here/gen-x86-elf.py"

[ -x "$crun" ] || { echo "missing $crun" >&2; exit 1; }
[ -f "$pkg" ] || { echo "missing $pkg - run waterbox/build-package.sh" >&2; exit 1; }

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

ok=0; failed=0; skipped=0
report() {
	printf "%-24s %-6s %s\n" "$1" "$2" "$3"
	case "$2" in
		PASS) ok=$((ok + 1)) ;;
		FAIL) failed=$((failed + 1)) ;;
		SKIP) skipped=$((skipped + 1)) ;;
	esac
}

printf "%-24s %-6s %s\n" "Check" "Result" "Detail"
printf "%-24s %-6s %s\n" "-----" "------" "------"

python3 "$gen" "$work/test.elf"
printf '[Input]\nLogKey:#\n' > "$work/empty.txt"

proj="$work/game.chimeraProject"
"$crun" --new-project "$proj" "$pkg" "$work/test.elf" "$work/empty.txt" \
	--settings '{"resolution":"320x240","rtc_start":946684800}' >/dev/null 2>&1
if "$crun" --project "$proj" "$pkg" --files "$work" \
	--frames 20 --dump "System State=$work/st1.bin" \
	--record "$work/rec.txt" >/dev/null 2>&1 && [ -s "$work/st1.bin" ]; then
	report "project:runs" PASS "20 frames of synthetic 32-bit x86 ELF ran cleanly through chimera-run"
else
	report "project:runs" FAIL "chimera-run failed to boot test.elf"
fi

proj_turbo="$work/turbo.chimeraProject"
"$crun" --new-project "$proj_turbo" "$pkg" "$work/test.elf" "$work/rec.txt" \
	--settings '{"resolution":"320x240","rtc_start":946684800}' >/dev/null 2>&1
if "$crun" --project "$proj_turbo" "$pkg" --files "$work" \
	--check-turbo-states 10,20 >"$work/turbo.log" 2>&1; then
	report "turbo:states" PASS "states at frames 10 and 20 are identical drawn or undrawn"
else
	report "turbo:states" FAIL "$(tail -n 3 "$work/turbo.log" | tr '\n' ' ')"
fi

proj2="$work/rtc.chimeraProject"
"$crun" --new-project "$proj2" "$pkg" "$work/test.elf" "$work/empty.txt" \
	--settings '{"resolution":"320x240","rtc_start":1262304000}' >/dev/null 2>&1
"$crun" --project "$proj2" "$pkg" --files "$work" \
	--frames 20 --dump "System State=$work/st2.bin" >/dev/null 2>&1
if [ -s "$work/st2.bin" ] && ! cmp -s "$work/st1.bin" "$work/st2.bin"; then
	report "settings:clock" PASS "changing rtc_start changes System State digest through chimera-run"
else
	report "settings:clock" FAIL "changing rtc_start did not change System State"
fi

# Optional x86-64 JIT CPU mode through chimera-run (crosses 1000 ms at frame 60)
proj_jit="$work/jit.chimeraProject"
"$crun" --new-project "$proj_jit" "$pkg" "$work/test.elf" "$work/empty.txt" \
	--settings '{"resolution":"320x240","cpu":"jit","rtc_start":946684800}' >/dev/null 2>&1
if "$crun" --project "$proj_jit" "$pkg" --files "$work" \
	--frames 70 --record "$work/rec_jit.txt" --dump "System State=$work/st_jit.bin" >/dev/null 2>&1 && \
   [ -s "$work/st_jit.bin" ]; then
	proj_jit_tb="$work/jit_tb.chimeraProject"
	"$crun" --new-project "$proj_jit_tb" "$pkg" "$work/test.elf" "$work/rec_jit.txt" \
		--settings '{"resolution":"320x240","cpu":"jit","rtc_start":946684800}' >/dev/null 2>&1
	if "$crun" --project "$proj_jit_tb" "$pkg" --files "$work" \
		--check-turbo-states 30,70 >"$work/jit_tb.log" 2>&1; then
		report "settings:cpu-jit" PASS "70 frames under cpu=jit ran cleanly and passed turbo state invariance"
	else
		report "settings:cpu-jit" FAIL "turbo check failed under cpu=jit: $(tail -n 3 "$work/jit_tb.log" | tr '\n' ' ')"
	fi
else
	report "settings:cpu-jit" FAIL "chimera-run failed under cpu=jit"
fi

# OpenGL hardware GPU bridge (opengl-hw) + CHIMERA_NO_GPU=1 OSMesa fallback
python3 "$gen" --gl-draw-probe "$work/gldraw.elf"
proj_hw="$work/glhw.chimeraProject"
"$crun" --new-project "$proj_hw" "$pkg" "$work/gldraw.elf" "$work/empty.txt" \
	--settings '{"resolution":"320x240","renderer":"opengl-hw"}' >/dev/null 2>&1

check_green_tga() {
	python3 - "$1" <<'PY'
import os, struct, sys
p = sys.argv[1]
if not os.path.exists(p):
    print("MISSING")
    sys.exit(0)
b = open(p, "rb").read()
if len(b) < 18:
    print("SHORT")
    sys.exit(0)
w, h, bpp = struct.unpack_from("<HHB", b, 12)
pix = b[18:]
green = 0
for off in range(0, min(len(pix), w * h * 4), 4):
    bl, g, r, a = pix[off:off+4]
    if 40 <= r <= 65 and 190 <= g <= 220 and 90 <= bl <= 115:
        green += 1
print(f"OK {w}x{h} green={green}" if green >= (w * h) // 2 else f"BAD {w}x{h} green={green}")
PY
}

mkdir -p "$work/hw_save"
"$crun" --gpu --project "$proj_hw" "$pkg" --files "$work" \
	--frames 10 --record "$work/rec_hw.txt" --screenshot "8=$work/hw.tga" \
	--export-savedata "$work/hw_save" \
	>"$work/hw.out" 2>"$work/hw.err" || true
hw_px="$(check_green_tga "$work/hw.tga")"
hw_ext_ok="$(python3 - "$work/hw_save/overlay.zip" <<'PY'
import os, struct, sys, zipfile
p = sys.argv[1]
if not os.path.exists(p):
    print("MISSING_OVERLAY")
    sys.exit(0)
z = zipfile.ZipFile(p)
rec = z.read("tmp/gldraw.bin")
ext_str = z.read("tmp/glext.txt").decode("ascii", "replace")
exts = set(ext_str.split())
errs = []
if len(rec) < 17:
    errs.append(f"short gldraw.bin ({len(rec)})")
else:
    p_act, p_buf, p_fbo, p_blit, p_shd = rec[12:17]
    if p_act != 1: errs.append(f"glActiveTextureARB={p_act}")
    if p_buf != 1: errs.append(f"glBindBufferARB={p_buf}")
    if p_fbo != 1: errs.append(f"glGenFramebuffersEXT={p_fbo}")
    if p_blit != 1: errs.append(f"glBlitFramebufferEXT={p_blit}")
    if p_shd != 0: errs.append(f"glCreateShaderObjectARB={p_shd}")
for bad in ("GL_ARB_shader_objects", "GL_ARB_geometry_shader4", "GL_NV_fence", "GL_ATI_fragment_shader", "GL_EXT_depth_bounds_test"):
    if bad in exts:
        errs.append(f"unbacked {bad} advertised")
for good in ("GL_ARB_multitexture", "GL_ARB_vertex_buffer_object", "GL_EXT_framebuffer_object"):
    if good not in exts:
        errs.append(f"missing {good}")
print("OK" if not errs else "; ".join(errs))
PY
)"
if grep -q "chimera gl:" "$work/hw.err" && grep -q "boxedwine opengl-hw:" "$work/hw.err" && \
   printf '%s' "$hw_px" | grep -q "^OK " && [ "$hw_ext_ok" = "OK" ]; then
	gl_line="$(grep "boxedwine opengl-hw:" "$work/hw.err" | head -1)"
	report "renderer:opengl-hw" PASS "GPU bridge drew bright green 320x240 frame, ARB/EXT aliases resolved, unbacked exts filtered ($hw_px; $gl_line)"
else
	report "renderer:opengl-hw" FAIL "px=[$hw_px] ext=[$hw_ext_ok] err=[$(grep -E 'chimera gl|boxedwine' "$work/hw.err" | tr '\n' '; ')]"
fi

CHIMERA_NO_GPU=1 "$crun" --gpu --project "$proj_hw" "$pkg" --files "$work" \
	--frames 10 --record "$work/rec_fb.txt" --screenshot "8=$work/fb.tga" \
	>"$work/fb.out" 2>"$work/fb.err" || true
fb_px="$(check_green_tga "$work/fb.tga")"
if grep -q "falling back to software OpenGL (OSMesa)" "$work/fb.err" && \
   printf '%s' "$fb_px" | grep -q "^OK "; then
	report "renderer:hw-fallback" PASS "CHIMERA_NO_GPU=1 fell back cleanly to OSMesa and drew bright green frame ($fb_px)"
else
	report "renderer:hw-fallback" FAIL "px=[$fb_px] err=[$(grep -E 'chimera gl|boxedwine' "$work/fb.err" | tr '\n' '; ')]"
fi

echo
echo "$ok ok, $failed failed, $skipped skipped"
[ "$failed" -eq 0 ]
