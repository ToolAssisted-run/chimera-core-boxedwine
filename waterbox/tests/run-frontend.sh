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

echo
echo "$ok ok, $failed failed, $skipped skipped"
[ "$failed" -eq 0 ]
