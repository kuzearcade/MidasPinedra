#!/bin/sh
# Hard-float ARM ABI audit of the Midas tree (run after a build): recompiles every game C file
# with Midas's -w removed, then lists the mismatches that break on the MiSTer but not on x86 -
# function pointers whose float/int parameters differ, and functions called without a prototype
# whose real definition takes or returns a float. Fixes go in tool/mpbuild/steps.py (_COMPAT).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${MP_WORK:-$HOME/.cache/midas-pinedra/work}
B=$WORK/build-arm-video-release
OUT=${1:-/tmp/mp_abi_audit}
mkdir -p "$OUT"
cd "$B"
ninja -t commands ge | grep -E ' -c [^ ]+[.]c$' | sed -E 's/ -w / /; s/ -o [^ ]+ / -o \/dev\/null /; s/ -MD -MT [^ ]+ -MF [^ ]+ / /; s/ -c / -fsyntax-only -Wincompatible-pointer-types -c /' > "$OUT/cmds.sh"
xargs -d '\n' -P "$(nproc)" -I{} sh -c '{} 2>&1' < "$OUT/cmds.sh" > "$OUT/warnings.txt" || true
echo "== function pointer mismatches"
grep -B1 -E "note: expected .*\(\*\)\(" "$OUT/warnings.txt" | grep -vE "^--$" || true
grep -oE "implicit declaration of function ‘[^’]+’" "$OUT/warnings.txt" | sed -E 's/.*‘(.*)’/\1/' | sort -u > "$OUT/implicit.txt"
echo "== implicitly declared functions with float arguments or results"
python3 -I "$HERE/abi_audit_impl.py" "$WORK/src" "$OUT/implicit.txt"
