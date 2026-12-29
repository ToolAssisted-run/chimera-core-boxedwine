#!/bin/bash
# Core test script for BoxedWine: runs a 100% original synthetic 32-bit x86
# Linux ELF test program (waterbox/tests/gen-x86-elf.py) through both native
# and miniBox flavors, proving equivalence, virtual time, deterministic
# /dev/urandom, framebuffer drawing, savestate rerecord/session, turbo
# invariance, overlay.zip save-data round-trip, and refusal without rootfs for
# a Windows .exe.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/.." && pwd)"

native="$root/build/meson-native/run-native"
wbx="$root/build/meson-native/run-wbx"
core="$root/build/meson-guest/core.wbx"
gen="$here/tests/gen-x86-elf.py"

[ -x "$native" ] || { echo "missing $native" >&2; exit 1; }
[ -x "$wbx" ] && [ -f "$core" ] || { echo "missing $wbx / $core" >&2; exit 1; }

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

# 1. Refuses a .exe cleanly when no TinyCore+Wine rootfs zip is mounted
d="$work/noroot"
mkdir -p "$d"
printf 'MZ\x90\x00' > "$d/app.exe"
printf '{"game":["app.exe"]}' > "$d/slots"
printf '{}' > "$d/settings"
n_err="$("$native" "$d" --frames 1 2>&1 || true)"
w_err="$("$wbx" "$core" "$d" --frames 1 2>&1 || true)"
if printf '%s' "$n_err" | grep -q 'error.no_rootfs' && printf '%s' "$w_err" | grep -q 'error.no_rootfs'; then
	report "norootfs:refuses" PASS "both native and sandbox refuse a Windows .exe without rootfs"
else
	report "norootfs:refuses" FAIL "native=[$n_err] wbx=[$w_err]"
fi

# Helpers: BoxedWine logs startup lines (including __DATE__/__TIME__) to stdout;
# isolate the runner's structured `frames=...` summary line.
run_nat() { "$native" "$@" | grep '^frames=' | tail -1; }
run_wbx() { "$wbx" "$core" "$@" | grep '^frames=' | tail -1; }

# 2. Boot 32-bit x86 ELF, prove native == sandbox and dynamic /dev/fb0 video
d="$work/boot"
mkdir -p "$d" "$work/exp_n" "$work/exp_w"
cp "$work/test.elf" "$d/test.elf"
printf '{"game":["test.elf"]}' > "$d/slots"
printf '{"resolution":"320x240","renderer":"gdi","rtc_start":946684800}' > "$d/settings"
n_out="$(run_nat "$d" --frames 20 --export-save "$work/exp_n")"
w_out="$(run_wbx "$d" --frames 20 --export-save "$work/exp_w")"
w_early="$(run_wbx "$d" --frames 5)"
ticks="$(printf '%s' "$w_out" | sed -n 's/.*ticks=\([0-9]*\).*/\1/p')"
if [ -n "$w_out" ] && [ "$n_out" = "$w_out" ] && [ "$w_out" != "$w_early" ] && [ "${ticks:-0}" -gt 100 ]; then
	report "boot:equivalence" PASS "20 frames of 32-bit x86 ELF ($ticks instructions), native == sandbox"
else
	report "boot:equivalence" FAIL "native=[$n_out] wbx=[$w_out]"
fi

# 3. Video drew changing frames via /dev/fb0
v5="$(printf '%s' "$w_early" | sed -n 's/.*video=\([0-9a-f]*\).*/\1/p')"
v20="$(printf '%s' "$w_out" | sed -n 's/.*video=\([0-9a-f]*\).*/\1/p')"
if [ -n "$v5" ] && [ -n "$v20" ] && [ "$v5" != "$v20" ]; then
	report "video:drew" PASS "framebuffer drew changing pixels (5f=$v5, 20f=$v20), native == sandbox"
else
	report "video:drew" FAIL "video did not change (5f=$v5, 20f=$v20)"
fi

# 4. Virtual time & deterministic /dev/urandom: host stall changes nothing; rtc_start reaches gettimeofday
w_stall="$(run_wbx "$d" --frames 20 --stall-ms 250)"
d_rtc="$work/rtc"
mkdir -p "$d_rtc" "$work/exp_rtc"
cp "$work/test.elf" "$d_rtc/test.elf"
printf '{"game":["test.elf"]}' > "$d_rtc/slots"
printf '{"resolution":"320x240","renderer":"gdi","rtc_start":1262304000}' > "$d_rtc/settings"
n_rtc="$(run_nat "$d_rtc" --frames 10)"
w_rtc="$(run_wbx "$d_rtc" --frames 10 --export-save "$work/exp_rtc")"
t1="$(python3 -c 'import struct,zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); b=z.read("tmp/out.bin"); print(struct.unpack_from("<I",b,0)[0], struct.unpack_from("<I",b,36)[0], b[8:16].hex(), b[28:36].hex())' "$work/exp_w/overlay.zip")"
t2="$(python3 -c 'import struct,zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); b=z.read("tmp/out.bin"); print(struct.unpack_from("<I",b,0)[0], struct.unpack_from("<I",b,36)[0], b[8:16].hex(), b[28:36].hex())' "$work/exp_rtc/overlay.zip")"
read -r t1_tod t1_utime t1_urand t1_getrand <<EOF
$t1
EOF
read -r t2_tod t2_utime t2_urand t2_getrand <<EOF
$t2
EOF
if [ "$w_stall" = "$w_out" ] && [ "$w_rtc" = "$n_rtc" ] && [ "$t1_tod" = "946684800" ] && [ "$t2_tod" = "1262304000" ] && [ "$t1_utime" = "946684800" ] && [ "$t2_utime" = "1262304000" ] && [ "$t1_urand" = "$t2_urand" ] && [ "$t1_getrand" = "$t2_getrand" ]; then
	report "time:virtual" PASS "250 ms stall invariant; gettimeofday & utime(NULL) match rtc_start; /dev/urandom & getrandom deterministic"
else
	report "time:virtual" FAIL "stall_eq=$([ "$w_stall" = "$w_out" ] && echo yes || echo no) t1=[$t1] t2=[$t2]"
fi

# 5. Savestate rerecord and cross-process session
w_rerec="$(run_wbx "$d" --frames 20 --rerecord)"
"$wbx" "$core" "$d" --frames 10 --save-state 10 "$work/mid.state" >/dev/null
w_sess="$(run_wbx "$d" --frames 20 --load-state "$work/mid.state")"
s1="$(printf '%s' "$w_out" | sed 's/.*ticks=/ticks=/; s/ polled=[0-9]*//; s/ video=.*domains=/ domains=/')"
s2="$(printf '%s' "$w_sess" | sed 's/.*ticks=/ticks=/; s/ polled=[0-9]*//; s/ video=.*domains=/ domains=/')"
sess_polled="$(printf '%s' "$w_sess" | sed -n 's/.*polled=\([0-9]*\).*/\1/p')"
if [ "$w_rerec" = "$w_out" ] && [ "$s1" = "$s2" ] && [ "$sess_polled" = "10" ]; then
	report "state:roundtrip" PASS "per-frame rerecord and cross-process session resume match straight run"
else
	report "state:roundtrip" FAIL "rerec_eq=$([ "$w_rerec" = "$w_out" ] && echo yes || echo no) sess=[$s2] want=[$s1] polled=$sess_polled"
fi

# 6. Turbo invariance
w_turbo="$(run_wbx "$d" --frames 20 --turbo-every 3)"
if [ "$w_turbo" = "$w_out" ]; then
	report "turbo:invariant" PASS "toggling SetRenderingEnabled leaves machine identical"
else
	report "turbo:invariant" FAIL "turbo=[$w_turbo] want=[$w_out]"
fi

# 7. Save-data overlay.zip import & export round-trip (DEFLATE-compressed input)
d_sd="$work/sd"
mkdir -p "$d_sd" "$work/exp_sd"
cp "$work/test.elf" "$d_sd/test.elf"
python3 -c '
import zipfile
with zipfile.ZipFile("'"$d_sd/overlay.zip"'", "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("tmp/seed.bin", b"CHIMERA!")
'
printf '{"game":["test.elf"],"savedata":["overlay.zip"]}' > "$d_sd/slots"
printf '{"resolution":"320x240","renderer":"gdi","rtc_start":946684800}' > "$d_sd/settings"
n_sd="$(run_nat "$d_sd" --frames 10)"
w_sd="$(run_wbx "$d_sd" --frames 10 --export-save "$work/exp_sd")"
seed_out="$(python3 -c 'import zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); print(z.read("tmp/out.bin")[16:24].decode("ascii","replace"))' "$work/exp_sd/overlay.zip")"
if [ "$n_sd" = "$w_sd" ] && cmp -s "$work/exp_n/overlay.zip" "$work/exp_w/overlay.zip" && [ "$seed_out" = "CHIMERA!" ]; then
	report "savedata:overlay" PASS "deflated overlay.zip imported (seed='CHIMERA!') and exported identically in native == sandbox"
else
	report "savedata:overlay" FAIL "eq=$([ "$n_sd" = "$w_sd" ] && echo yes || echo no) seed=[$seed_out]"
fi

# 8. Wine launch: stacked rootfs layers (TinyCore + Wine depends.txt + runtime override),
#    mounted game.zip with nested .exe + bundled DLL, companion msvbvm60.dll in game slot,
#    intact dosdevices/c: symlink, windows_version user.reg patch, WINEDLLOVERRIDES merge,
#    and copy-on-write inside the mounted game directory.
python3 "$gen" --wine-probe "$work/wine-probe.elf"
d_wine="$work/wine_zip"
mkdir -p "$d_wine" "$work/exp_wine_n" "$work/exp_wine_w"
python3 - "$work/wine-probe.elf" "$d_wine" <<'PY'
import os, sys, zipfile
probe = open(sys.argv[1], "rb").read()
out = sys.argv[2]

# Base layer (simulates TinyCore.zip with fullfills.txt)
with zipfile.ZipFile(os.path.join(out, "tinycore.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("fullfills.txt", "tinycore.zip")
    z.writestr("home/username/.wine/drive_c/windows/system32/base.txt", "FROM_TINYCORE")

# Wine layer (depends on tinycore.zip; ships /bin/wine, dosdevices/c: symlink, user.reg, stub override.dll)
with zipfile.ZipFile(os.path.join(out, "wine.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("depends.txt", "tinycore.zip")
    z.writestr("bin/wine", probe)
    z.writestr("home/username/.wine/dosdevices/c(_colon_).link", "../drive_c")
    z.writestr("home/username/.wine/drive_c/windows/system32/override.dll", "WINE_BUILTIN_STUB")
    z.writestr("home/username/.wine/user.reg", "WINE REGISTRY Version 2\n\n[Software\\\\Wine]\n\"Version\"=\"win98\"\n")

# Extra offline runtime layer (simulates vbrun6.zip overriding a builtin DLL)
with zipfile.ZipFile(os.path.join(out, "vbrun6.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("home/username/.wine/drive_c/windows/system32/override.dll", "FROM_RUNTIME_LAYER")

# Compressed game archive with an uninstaller at root and the real game in a subdir + bundled DLL
with zipfile.ZipFile(os.path.join(out, "game.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("unins000.exe", "UNINSTALLER")
    z.writestr("SubApp/smbx.exe", "MZ_SMBX_TEST")
    z.writestr("SubApp/bundled.dll", "BUNDLED_DLL")

with open(os.path.join(out, "msvbvm60.dll"), "wb") as f:
    f.write(b"COMPANION_VB6")
PY
# Deliberately list wine.zip BEFORE tinycore.zip and vbrun6.zip LAST to test dependency + override ordering
printf '{"game":["msvbvm60.dll","game.zip"],"rootfs":["wine.zip","tinycore.zip","vbrun6.zip"]}' > "$d_wine/slots"
printf '{"resolution":"320x240","renderer":"gdi","windows_version":"winxp","dll_overrides":"oleaut32=n,b"}' > "$d_wine/settings"
n_wine="$(run_nat "$d_wine" --frames 8 --export-save "$work/exp_wine_n")"
w_wine="$(run_wbx "$d_wine" --frames 8 --export-save "$work/exp_wine_w")"
w_wine_rr="$(run_wbx "$d_wine" --frames 8 --rerecord)"
probe_check="$(python3 - "$work/exp_wine_w/overlay.zip" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
txt = z.read("tmp/probe.txt").decode("ascii", "replace")
saved = z.read("home/username/.wine/drive_c/app/SubApp/save_check.txt").decode("ascii", "replace")
errs = []
def need(sub, label):
    if sub not in txt:
        errs.append(f"missing {label}")
need("cwd=/home/username/.wine/drive_c/app/SubApp\n", "cwd")
need("arg1=smbx.exe\n", "arg1")
need("winedebug=WINEDEBUG=fixme-all\n", "WINEDEBUG=fixme-all")
need("c_base=FROM_TINYCORE\n", "dosdevices/c: symlink")
need("override=FROM_RUNTIME_LAYER\n", "runtime rootfs layer override")
need("comp=COMPANION_VB6\n", "companion msvbvm60.dll in system32")
need("exe_hdr=MZ_SMBX_TEST\n", "mounted game.zip exe")
need('"Version"="winxp"', "windows_version user.reg patch")
need('"renderer"="gdi"', "Direct3D gdi user.reg patch")
env_line = next((l for l in txt.splitlines() if l.startswith("env=")), "")
for tok in ("bundled=n,b", "msvbvm60=n,b", "oleaut32=n,b"):
    if tok not in env_line:
        errs.append(f"env missing {tok} ({env_line})")
if env_line.find("oleaut32=n,b") < env_line.find("msvbvm60=n,b"):
    errs.append(f"user dll_overrides not last ({env_line})")
if saved != "SAVED_IN_APP":
    errs.append(f"save_check={saved!r}")
print("OK" if not errs else "; ".join(errs))
PY
)"
if [ -n "$w_wine" ] && [ "$n_wine" = "$w_wine" ] && [ "$w_wine_rr" = "$w_wine" ] && cmp -s "$work/exp_wine_n/overlay.zip" "$work/exp_wine_w/overlay.zip" && [ "$probe_check" = "OK" ]; then
	report "wine:layers-and-zip" PASS "stacked rootfs, game.zip auto-exe, companion DLL, symlink c:, user.reg, WINEDLLOVERRIDES, rerecord all pass"
else
	report "wine:layers-and-zip" FAIL "eq=$([ "$n_wine" = "$w_wine" ] && echo yes || echo no) rr=$([ "$w_wine_rr" = "$w_wine" ] && echo yes || echo no) probe=[$probe_check]"
fi

# 9. Standalone .exe + companion DLL using firmware rootfs.zip fallback (empty rootfs slot)
d_fw="$work/wine_fw"
mkdir -p "$d_fw" "$work/exp_fw_n" "$work/exp_fw_w"
python3 - "$work/wine-probe.elf" "$d_fw" <<'PY'
import os, sys, zipfile
probe = open(sys.argv[1], "rb").read()
out = sys.argv[2]
with zipfile.ZipFile(os.path.join(out, "rootfs.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("bin/wine", probe)
    z.writestr("home/username/.wine/dosdevices/c(_colon_).link", "../drive_c")
    z.writestr("home/username/.wine/drive_c/windows/system32/base.txt", "FROM_FW_ROOTFS")
    z.writestr("home/username/.wine/user.reg", "WINE REGISTRY Version 2\n\n[Software\\\\Wine]\n\"Version\"=\"win98\"\n")
with open(os.path.join(out, "demo.exe"), "wb") as f:
    f.write(b"MZ_STANDALONE")
with open(os.path.join(out, "msvbvm60.dll"), "wb") as f:
    f.write(b"FW_COMPANION_VB6")
PY
printf '{"game":["demo.exe","msvbvm60.dll"]}' > "$d_fw/slots"
printf '{"resolution":"320x240","renderer":"gdi","windows_version":"win7"}' > "$d_fw/settings"
n_fw="$(run_nat "$d_fw" --frames 6 --export-save "$work/exp_fw_n")"
w_fw="$(run_wbx "$d_fw" --frames 6 --export-save "$work/exp_fw_w")"
fw_check="$(python3 - "$work/exp_fw_w/overlay.zip" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
txt = z.read("tmp/probe.txt").decode("ascii", "replace")
errs = []
for sub, label in [
    ("cwd=/home/username/.wine/drive_c/app\n", "cwd"),
    ("arg1=demo.exe\n", "arg1"),
    ("c_base=FROM_FW_ROOTFS\n", "dosdevices/c: symlink"),
    ("comp=FW_COMPANION_VB6\n", "companion DLL"),
    ("exe_hdr=MZ_STANDALONE\n", "staged exe"),
    ('"Version"="win7"', "windows_version win7"),
    ("msvbvm60=n,b", "auto WINEDLLOVERRIDES"),
]:
    if sub not in txt:
        errs.append(f"missing {label}")
print("OK" if not errs else "; ".join(errs))
PY
)"
if [ -n "$w_fw" ] && [ "$n_fw" = "$w_fw" ] && cmp -s "$work/exp_fw_n/overlay.zip" "$work/exp_fw_w/overlay.zip" && [ "$fw_check" = "OK" ]; then
	report "wine:exe-and-fw" PASS "standalone .exe + companion DLL + rootfs.zip firmware fallback pass identically"
else
	report "wine:exe-and-fw" FAIL "eq=$([ "$n_fw" = "$w_fw" ] && echo yes || echo no) probe=[$fw_check]"
fi

# 10. Default renderer=osmesa: verify static OSMesa resolves GL entry points in
#     core.wbx (and writes Direct3D renderer=gl), stays deterministic across runs
#     and rerecord, and confirm native (built without OSMesa) returns 0 as control.
python3 "$gen" --gl-probe "$work/gl-probe.elf"
d_mesa="$work/wine_mesa"
mkdir -p "$d_mesa" "$work/exp_mesa_n" "$work/exp_mesa_w1" "$work/exp_mesa_w2"
python3 - "$work/gl-probe.elf" "$d_mesa" <<'PY'
import os, sys, zipfile
probe = open(sys.argv[1], "rb").read()
out = sys.argv[2]
with zipfile.ZipFile(os.path.join(out, "rootfs.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("bin/wine", probe)
    z.writestr("home/username/.wine/dosdevices/c(_colon_).link", "../drive_c")
    z.writestr("home/username/.wine/user.reg", "WINE REGISTRY Version 2\n\n[Software\\\\Wine\\\\Direct3D]\n\"VideoMemorySize\"=\"512\"\n")
with open(os.path.join(out, "demo.exe"), "wb") as f:
    f.write(b"MZ_GL_TEST")
PY
printf '{"game":["demo.exe"],"rootfs":["rootfs.zip"]}' > "$d_mesa/slots"
printf '{"resolution":"320x240"}' > "$d_mesa/settings"
n_mesa="$(run_nat "$d_mesa" --frames 6 --export-save "$work/exp_mesa_n" 2>/dev/null || true)"
w_mesa_err="$work/mesa_w.err"
w_mesa1="$(run_wbx "$d_mesa" --frames 6 --export-save "$work/exp_mesa_w1" 2>"$w_mesa_err" || true)"
w_mesa2="$(run_wbx "$d_mesa" --frames 6 --export-save "$work/exp_mesa_w2" 2>/dev/null || true)"
w_mesa_rr="$(run_wbx "$d_mesa" --frames 6 --rerecord 2>/dev/null || true)"
mesa_check="$(python3 - "$work/exp_mesa_n/overlay.zip" "$work/exp_mesa_w1/overlay.zip" "$w_mesa_err" <<'PY'
import sys, zipfile
nat = zipfile.ZipFile(sys.argv[1]).read("tmp/glprobe.txt").decode("ascii", "replace")
wbx = zipfile.ZipFile(sys.argv[2]).read("tmp/glprobe.txt").decode("ascii", "replace")
err = open(sys.argv[3]).read()
errs = []
if "clear=0\n" not in nat:
    errs.append("native control did not report clear=0")
for sub, label in [
    ("clear=1\n", "glClearColor via OSMesa"),
    ("fbo=1\n", "glGenFramebuffers via OSMesa"),
    ("bogus=0\n", "unknown GL proc rejected"),
    ('"renderer"="gl"', "Direct3D renderer=gl in user.reg"),
]:
    if sub not in wbx:
        errs.append(f"missing {label}")
if "not built into this package" in err:
    errs.append("unexpected GDI fallback notice in core.wbx")
print("OK" if not errs else "; ".join(errs))
PY
)"
if [ -n "$w_mesa1" ] && [ "$w_mesa1" = "$w_mesa2" ] && [ "$w_mesa1" = "$w_mesa_rr" ] && cmp -s "$work/exp_mesa_w1/overlay.zip" "$work/exp_mesa_w2/overlay.zip" && [ "$mesa_check" = "OK" ]; then
	report "gl:osmesa-static" PASS "default osmesa resolves GL/FBO procs, sets Direct3D=gl, deterministic & rerecord match"
else
	report "gl:osmesa-static" FAIL "eq=$([ "$w_mesa1" = "$w_mesa2" ] && echo yes || echo no) rr=$([ "$w_mesa1" = "$w_mesa_rr" ] && echo yes || echo no) check=[$mesa_check]"
fi

# 11. Virtual MHz instruction budget: 100 MHz runs ~100,000 inst/ms (~16.6M inst in 10 frames)
python3 "$gen" --cpu-burn "$work/burn.elf"
d_cpu="$work/cpu_budget"
mkdir -p "$d_cpu"
cp "$work/burn.elf" "$d_cpu/burn.elf"
printf '{"game":["burn.elf"]}' > "$d_cpu/slots"
printf '{"resolution":"320x240","renderer":"gdi","cpu_mhz":100}' > "$d_cpu/settings"
n_cpu="$(run_nat "$d_cpu" --frames 10)"
w_cpu="$(run_wbx "$d_cpu" --frames 10)"
cpu_ticks="$(printf '%s' "$w_cpu" | sed -n 's/.*ticks=\([0-9]*\).*/\1/p')"
if [ -n "$w_cpu" ] && [ "$n_cpu" = "$w_cpu" ] && [ "${cpu_ticks:-0}" -ge 10000000 ]; then
	report "cpu:mhz-budget" PASS "10 frames at 100 MHz executed $cpu_ticks instructions (native == sandbox)"
else
	report "cpu:mhz-budget" FAIL "ticks=${cpu_ticks:-0} (expected >= 10000000) native=[$n_cpu] wbx=[$w_cpu]"
fi

echo
echo "$ok ok, $failed failed, $skipped skipped"
[ "$failed" -eq 0 ]
