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
printf '{"resolution":"320x240","rtc_start":946684800}' > "$d/settings"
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
printf '{"resolution":"320x240","rtc_start":1262304000}' > "$d_rtc/settings"
n_rtc="$(run_nat "$d_rtc" --frames 10)"
w_rtc="$(run_wbx "$d_rtc" --frames 10 --export-save "$work/exp_rtc")"
t1="$(python3 -c 'import struct,zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); b=z.read("tmp/out.bin"); print(struct.unpack_from("<I",b,0)[0], b[8:16].hex())' "$work/exp_w/overlay.zip")"
t2="$(python3 -c 'import struct,zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); b=z.read("tmp/out.bin"); print(struct.unpack_from("<I",b,0)[0], b[8:16].hex())' "$work/exp_rtc/overlay.zip")"
if [ "$w_stall" = "$w_out" ] && [ "$w_rtc" = "$n_rtc" ] && [ "${t1%% *}" = "946684800" ] && [ "${t2%% *}" = "1262304000" ] && [ "${t1#* }" = "${t2#* }" ]; then
	report "time:virtual" PASS "250 ms stall invariant; gettimeofday matches rtc_start ($t1 vs $t2); /dev/urandom deterministic"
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

# 7. Save-data overlay.zip import & export round-trip
d_sd="$work/sd"
mkdir -p "$d_sd" "$work/exp_sd"
cp "$work/test.elf" "$d_sd/test.elf"
python3 -c '
import zipfile
with zipfile.ZipFile("'"$d_sd/overlay.zip"'", "w", zipfile.ZIP_STORED) as z:
    z.writestr("tmp/seed.bin", b"CHIMERA!")
'
printf '{"game":["test.elf"],"savedata":["overlay.zip"]}' > "$d_sd/slots"
printf '{"resolution":"320x240","rtc_start":946684800}' > "$d_sd/settings"
n_sd="$(run_nat "$d_sd" --frames 10)"
w_sd="$(run_wbx "$d_sd" --frames 10 --export-save "$work/exp_sd")"
seed_out="$(python3 -c 'import zipfile,sys; z=zipfile.ZipFile(sys.argv[1]); print(z.read("tmp/out.bin")[16:24].decode("ascii","replace"))' "$work/exp_sd/overlay.zip")"
if [ "$n_sd" = "$w_sd" ] && cmp -s "$work/exp_n/overlay.zip" "$work/exp_w/overlay.zip" && [ "$seed_out" = "CHIMERA!" ]; then
	report "savedata:overlay" PASS "overlay.zip imported (seed='CHIMERA!') and exported identically in native == sandbox"
else
	report "savedata:overlay" FAIL "eq=$([ "$n_sd" = "$w_sd" ] && echo yes || echo no) seed=[$seed_out]"
fi

echo
echo "$ok ok, $failed failed, $skipped skipped"
[ "$failed" -eq 0 ]
