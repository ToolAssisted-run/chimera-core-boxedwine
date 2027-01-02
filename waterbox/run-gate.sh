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

# 12. POSIX unlink-while-open on the in-memory overlay filesystem (Wine shared memory tmpmap)
python3 "$gen" --unlink-probe "$work/unlink.elf"
d_ul="$work/unlink_case"
mkdir -p "$d_ul" "$work/exp_ul_n" "$work/exp_ul_w"
cp "$work/unlink.elf" "$d_ul/unlink.elf"
printf '{"game":["unlink.elf"]}' > "$d_ul/slots"
printf '{"resolution":"320x240","renderer":"gdi"}' > "$d_ul/settings"
n_ul="$(run_nat "$d_ul" --frames 6 --export-save "$work/exp_ul_n")"
w_ul="$(run_wbx "$d_ul" --frames 6 --export-save "$work/exp_ul_w")"
ul_check="$(python3 - "$work/exp_ul_w/overlay.zip" <<'PY'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
b = z.read("tmp/unlink.bin")
wr_rc, rd_rc, st_rc = struct.unpack_from("<iii", b, 0)
msg = b[12:19].decode("ascii", "replace")
if wr_rc == 7 and rd_rc == 7 and st_rc == -2 and msg == "OPENOK!" and "tmp/unlinked.tmp" not in z.namelist():
    print("OK")
else:
    print(f"wr={wr_rc} rd={rd_rc} stat={st_rc} msg={msg!r} names={z.namelist()}")
PY
)"
if [ -n "$w_ul" ] && [ "$n_ul" = "$w_ul" ] && [ "$ul_check" = "OK" ]; then
	report "fs:unlinked-open" PASS "unlinked open file read/write succeeds while path returns -ENOENT (native == sandbox)"
else
	report "fs:unlinked-open" FAIL "eq=$([ "$n_ul" = "$w_ul" ] && echo yes || echo no) check=[$ul_check]"
fi

# 13. Case-insensitive program lookup inside game.zip (stem without .exe/subfolder)
#     and uppercase companion DLL shadowing a lowercase Wine system32 builtin.
d_prog="$work/wine_prog"
mkdir -p "$d_prog" "$work/exp_prog_n" "$work/exp_prog_w"
python3 - "$work/wine-probe.elf" "$d_prog" <<'PY'
import os, sys, zipfile
probe = open(sys.argv[1], "rb").read()
out = sys.argv[2]
with zipfile.ZipFile(os.path.join(out, "rootfs.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("bin/wine", probe)
    z.writestr("home/username/.wine/dosdevices/c(_colon_).link", "../drive_c")
    z.writestr("home/username/.wine/drive_c/windows/system32/msvbvm60.dll", "OLD_BUILTIN_STUB")
    z.writestr("home/username/.wine/user.reg", "WINE REGISTRY Version 2\n\n[Software\\\\Wine]\n\"Version\"=\"win98\"\n")
with zipfile.ZipFile(os.path.join(out, "SMBX.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("readme.exe", "OTHER_EXE")
    z.writestr("SMBX38A/SMBX38A.EXE", "MZ_SMBX38A")
with open(os.path.join(out, "MSVBVM60.DLL"), "wb") as f:
    f.write(b"UPPER_COMPANION_VB6")
PY
printf '{"game":["SMBX.zip","MSVBVM60.DLL"],"rootfs":["rootfs.zip"]}' > "$d_prog/slots"
printf '{"resolution":"320x240","renderer":"gdi","program":"smbx38a"}' > "$d_prog/settings"
n_prog="$(run_nat "$d_prog" --frames 6 --export-save "$work/exp_prog_n")"
w_prog="$(run_wbx "$d_prog" --frames 6 --export-save "$work/exp_prog_w")"
prog_check="$(python3 - "$work/exp_prog_w/overlay.zip" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
txt = z.read("tmp/probe.txt").decode("ascii", "replace")
errs = []
for sub, label in [
    ("cwd=/home/username/.wine/drive_c/app/SMBX38A\n", "nested cwd"),
    ("arg1=SMBX38A.EXE\n", "resolved arg1"),
    ("exe_hdr=MZ_SMBX38A\n", "resolved exe bytes"),
    ("comp=UPPER_COMPANION_VB6\n", "uppercase companion DLL shadowed lowercase system32"),
    ("msvbvm60=n,b", "WINEDLLOVERRIDES"),
]:
    if sub not in txt:
        errs.append(f"missing {label}")
print("OK" if not errs else "; ".join(errs))
PY
)"
if [ -n "$w_prog" ] && [ "$n_prog" = "$w_prog" ] && [ "$prog_check" = "OK" ]; then
	report "wine:program-and-dll-case" PASS "archive program stem matched nested exe and uppercase companion DLL shadowed system32"
else
	report "wine:program-and-dll-case" FAIL "eq=$([ "$n_prog" = "$w_prog" ] && echo yes || echo no) probe=[$prog_check]"
fi

# 14. X11 mouse + keyboard input: Left/Right click coords & buttons, SDL->X11 keycodes,
#     same-frame Shift+A modifier ordering, and held key >= 64 (Space) persisting across frames.
python3 "$gen" --x11-input-probe "$work/x11in.elf"
d_in="$work/x11_input"
mkdir -p "$d_in" "$work/exp_in_n" "$work/exp_in_w"
cp "$work/x11in.elf" "$d_in/x11in.elf"
printf '{"game":["x11in.elf"]}' > "$d_in/slots"
printf '{"resolution":"320x240","renderer":"gdi"}' > "$d_in/settings"
# Frame 2: move mouse to (160, 120) -> axes (32768, 32768)
# Frame 3..4: Left click (wire 0 -> X11 button 1)
# Frame 5..6: Right click (wire 2 -> X11 button 3)
# Frame 7..8: Left Shift (wire 59 -> X11 0x32) + A (wire 47 -> X11 0x26) on same frame
# Frame 10..13 (4 frames): Space (wire 73 >= 64 -> X11 0x41), must release at frame 14 (~233ms), NOT frame 11 (~183ms)
IN_ARGS="--frames 18 --axis 2:0:32768 --axis 2:1:32768 --press 3:2:0 --press 5:2:2 --press 7:2:59 --press 7:2:47 --press 10:4:73"
n_in="$(run_nat "$d_in" $IN_ARGS --export-save "$work/exp_in_n")"
w_in="$(run_wbx "$d_in" $IN_ARGS --export-save "$work/exp_in_w")"
in_check="$(python3 - "$work/exp_in_w/overlay.zip" <<'PY'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
raw = z.read("tmp/x11events.bin")
evs = []
for off in range(0, len(raw), 64):
    ev_type = struct.unpack_from("<i", raw, off)[0]
    tm = struct.unpack_from("<I", raw, off + 28)[0]
    x, y = struct.unpack_from("<ii", raw, off + 32)
    state, detail = struct.unpack_from("<II", raw, off + 48)
    evs.append((ev_type, detail, x, y, state, tm))

errs = []
# ButtonPress=4, ButtonRelease=5
b1_down = [e for e in evs if e[0] == 4 and e[1] == 1 and e[2] == 160 and e[3] == 120]
b1_up   = [e for e in evs if e[0] == 5 and e[1] == 1 and e[2] == 160 and e[3] == 120]
b3_down = [e for e in evs if e[0] == 4 and e[1] == 3 and e[2] == 160 and e[3] == 120]
b3_up   = [e for e in evs if e[0] == 5 and e[1] == 3 and e[2] == 160 and e[3] == 120]
if not b1_down or not b1_up:
    errs.append(f"missing Left button press/release at (160,120): {evs}")
if not b3_down or not b3_up:
    errs.append(f"missing Right button press/release at (160,120): {evs}")

# KeyPress=2, KeyRelease=3: Shift (0x32) + A (0x26) with ShiftMask (0x1) set on A
a_down = [e for e in evs if e[0] == 2 and e[1] == 0x26]
a_up   = [e for e in evs if e[0] == 3 and e[1] == 0x26]
if not a_down or not (a_down[0][4] & 1):
    errs.append(f"Key A press missing or without ShiftMask: {a_down}")
if not a_up:
    errs.append("Key A release missing")

# Space (wire 73, X11 0x41) held frames 10..13 (4 frames = ~66ms) -> release must be >= 50ms after press
sp_down = [e for e in evs if e[0] == 2 and e[1] == 0x41]
sp_up   = [e for e in evs if e[0] == 3 and e[1] == 0x41]
if not sp_down or not sp_up:
    errs.append(f"Space press/release missing: down={sp_down} up={sp_up}")
else:
    held_ms = sp_up[0][5] - sp_down[0][5]
    if held_ms < 50:
        errs.append(f"Space released early after {held_ms}ms (expected >= 50ms for 4-frame hold)")
print("OK" if not errs else "; ".join(errs))
PY
)"
if [ -n "$w_in" ] && [ "$n_in" = "$w_in" ] && cmp -s "$work/exp_in_n/overlay.zip" "$work/exp_in_w/overlay.zip" && [ "$in_check" = "OK" ]; then
	report "input:x11-mouse-kbd" PASS "mouse buttons/coords, SDL->X11 keycodes, Shift+A, and 4-frame held Space (>=64) match native == sandbox"
else
	report "input:x11-mouse-kbd" FAIL "eq=$([ "$n_in" = "$w_in" ] && echo yes || echo no) check=[$in_check]"
fi

# 15. Optional x86-64 JIT CPU mode: verify native == sandbox == rerecord == cross-process
#     session resume == turbo invariance on test.elf (matching interpreter output), and verify
#     burn.elf runs 70 frames (> 1000 ms virtual time, exercising BNativeHeap delayedFree)
#     with JIT block chaining active.
d_jit="$work/jit_test"
mkdir -p "$d_jit" "$work/exp_jit_n" "$work/exp_jit_w"
cp "$work/test.elf" "$d_jit/test.elf"
printf '{"game":["test.elf"]}' > "$d_jit/slots"
printf '{"resolution":"320x240","renderer":"gdi","cpu":"jit","rtc_start":946684800}' > "$d_jit/settings"
n_jit="$(run_nat "$d_jit" --frames 20 --export-save "$work/exp_jit_n")"
w_jit="$(run_wbx "$d_jit" --frames 20 --export-save "$work/exp_jit_w")"
w_jit_rr="$(run_wbx "$d_jit" --frames 20 --rerecord)"
w_jit_tb="$(run_wbx "$d_jit" --frames 20 --turbo-every 3)"
"$wbx" "$core" "$d_jit" --frames 10 --save-state 10 "$work/jit_mid.state" >/dev/null
w_jit_ss="$(run_wbx "$d_jit" --frames 20 --load-state "$work/jit_mid.state")"
js1="$(printf '%s' "$w_jit" | sed 's/.*ticks=/ticks=/; s/ polled=[0-9]*//; s/ video=.*domains=/ domains=/')"
js2="$(printf '%s' "$w_jit_ss" | sed 's/.*ticks=/ticks=/; s/ polled=[0-9]*//; s/ video=.*domains=/ domains=/')"

d_jburn="$work/jit_burn"
mkdir -p "$d_jburn"
cp "$work/burn.elf" "$d_jburn/burn.elf"
printf '{"game":["burn.elf"]}' > "$d_jburn/slots"
printf '{"resolution":"320x240","renderer":"gdi","cpu":"interpreter","cpu_mhz":200}' > "$d_jburn/settings"
w_jb_int="$(run_wbx "$d_jburn" --frames 10)"
jb_int_ticks="$(printf '%s' "$w_jb_int" | sed -n 's/.*ticks=\([0-9]*\).*/\1/p')"
printf '{"resolution":"320x240","renderer":"gdi","cpu":"jit","cpu_mhz":200}' > "$d_jburn/settings"
w_jb10="$(run_wbx "$d_jburn" --frames 10)"
jb10_ticks="$(printf '%s' "$w_jb10" | sed -n 's/.*ticks=\([0-9]*\).*/\1/p')"
n_jb="$(run_nat "$d_jburn" --frames 70)"
w_jb="$(run_wbx "$d_jburn" --frames 70)"
w_jb_rr="$(run_wbx "$d_jburn" --frames 70 --rerecord)"
jb_ticks="$(printf '%s' "$w_jb" | sed -n 's/.*ticks=\([0-9]*\).*/\1/p')"
if [ -n "$w_jit" ] && [ "$n_jit" = "$w_jit" ] && [ "$w_jit_rr" = "$w_jit" ] && [ "$w_jit_tb" = "$w_jit" ] && \
   [ "$js1" = "$js2" ] && cmp -s "$work/exp_w/overlay.zip" "$work/exp_jit_w/overlay.zip" && \
   [ -n "$w_jb" ] && [ "$n_jb" = "$w_jb" ] && [ "$w_jb_rr" = "$w_jb" ] && \
   [ "${jb_ticks:-0}" -ge 200000000 ] && [ "$jb10_ticks" != "$jb_int_ticks" ]; then
	report "cpu:jit-equivalence" PASS "x86-64 JIT matches native == sandbox == rerecord == session == turbo and crosses 1000 ms ($jb_ticks inst, 10f jit=$jb10_ticks vs interp=$jb_int_ticks)"
else
	report "cpu:jit-equivalence" FAIL "test_eq=$([ "$n_jit" = "$w_jit" ] && echo yes || echo no) burn_eq=$([ "$n_jb" = "$w_jb" ] && echo yes || echo no) ticks=${jb_ticks:-0} 10f_jit=${jb10_ticks:-0} 10f_int=${jb_int_ticks:-0}"
fi

# 16. OSMesa real framebuffer drawing + GL_FRAMEBUFFER_BINDING == 0 check
python3 "$gen" --gl-draw-probe "$work/gldraw.elf"
d_gld="$work/gl_draw"
mkdir -p "$d_gld" "$work/exp_gld"
cp "$work/gldraw.elf" "$d_gld/gldraw.elf"
printf '{"game":["gldraw.elf"]}' > "$d_gld/slots"
printf '{"resolution":"320x240","renderer":"osmesa"}' > "$d_gld/settings"
w_gld1="$(run_wbx "$d_gld" --frames 8 --export-save "$work/exp_gld" --dump-bgra "$work/gld.bgra")"
w_gld2="$(run_wbx "$d_gld" --frames 8 --rerecord)"
gld_check="$(python3 - "$work/gld.bgra" "$work/exp_gld/overlay.zip" <<'PY'
import struct, sys, zipfile
raw = open(sys.argv[1], "rb").read()
z = zipfile.ZipFile(sys.argv[2])
rec = z.read("tmp/gldraw.bin")
magic, fbo, ctx = struct.unpack_from("<III", rec, 0)
# Expect bright green clear (0.2, 0.8, 0.4) -> B~102, G~204, R~51
green_px = 0
for off in range(0, len(raw), 4):
    b, g, r, a = raw[off:off+4]
    if 40 <= r <= 65 and 190 <= g <= 220 and 90 <= b <= 115:
        green_px += 1
errs = []
if magic != 0x4B4F4C47: errs.append(f"bad magic {magic:#x}")
if ctx == 0: errs.append("ctx=0")
if fbo != 0: errs.append(f"fbo={fbo} != 0")
if green_px < 320 * 240 // 2: errs.append(f"green_px={green_px} too low")
print("OK" if not errs else "; ".join(errs))
PY
)"
if [ -n "$w_gld1" ] && [ "$w_gld1" = "$w_gld2" ] && [ "$gld_check" = "OK" ]; then
	report "gl:osmesa-draw" PASS "OSMesa cleared 320x240 window to bright green (RGB ~51,204,102), fbo=0, rerecord identical"
else
	report "gl:osmesa-draw" FAIL "rr=$([ "$w_gld1" = "$w_gld2" ] && echo yes || echo no) check=[$gld_check]"
fi

# 17. Multi-thread exit_group teardown (issue #900): sibling thread must not crash on null KMemoryData
python3 "$gen" --exit-group-probe "$work/eg.elf"
d_eg="$work/exit_group"
mkdir -p "$d_eg"
cp "$work/eg.elf" "$d_eg/eg.elf"
printf '{"game":["eg.elf"]}' > "$d_eg/slots"
printf '{"resolution":"320x240","renderer":"gdi","cpu":"interpreter"}' > "$d_eg/settings"
n_eg_i="$(run_nat "$d_eg" --frames 10)"
w_eg_i="$(run_wbx "$d_eg" --frames 10)"
printf '{"resolution":"320x240","renderer":"gdi","cpu":"jit"}' > "$d_eg/settings"
n_eg_j="$(run_nat "$d_eg" --frames 10)"
w_eg_j="$(run_wbx "$d_eg" --frames 10)"
if [ -n "$w_eg_i" ] && [ "$n_eg_i" = "$w_eg_i" ] && [ -n "$w_eg_j" ] && [ "$n_eg_j" = "$w_eg_j" ]; then
	report "proc:exit-group-mt" PASS "multi-thread exit_group exited cleanly under interpreter and jit (native == sandbox)"
else
	report "proc:exit-group-mt" FAIL "interp_eq=$([ "$n_eg_i" = "$w_eg_i" ] && echo yes || echo no) jit_eq=$([ "$n_eg_j" = "$w_eg_j" ] && echo yes || echo no)"
fi

echo
echo "$ok ok, $failed failed, $skipped skipped"
[ "$failed" -eq 0 ]
