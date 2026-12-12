#!/bin/bash
# devmode.sh <map e.g. atreides-02a or a fixture map of native/tests/world/maps> <pack dir> <orders file> <ticks> [nolua] : C# harness (csref.sh, cached) vs native, compare_world.
# Prints the compare_world result; exit 0 when identical. Needs D2K_DATA (default: the main checkout's gamedata), bin/OpenRA.WorldHarness.dll.
m=$1; pk=$2; o=$3; n=$4; nolua=${5:-}
R=$(cd "$(dirname "$0")/../../.." && pwd)
D2K_DATA=${D2K_DATA:-$(cd "$(git -C "$R" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}
map=mods/d2k/maps/$m; [ -d "$R/native/tests/world/maps/$m" ] && map=native/tests/world/maps/$m # parity fixture maps
T=$(mktemp -d "${TMPDIR:-/tmp}/devmode.XXXXXX")
( cd "$R" && native/tests/world/csref.sh "$D2K_DATA/d2k-support" $map "$o" $n $T/cs.trace $nolua >$T/cs.log 2>&1 )
lua=--lua; [ -n "$nolua" ] && lua=
( cd "$R/native/build/linux" && timeout 600 ./openra_native --simworld $lua --pack "$pk" --orders "$R/$o" --ticks $n --trace $T/n.trace >$T/n.log 2>&1 )
grep -a "orders:\|abort\|SimAbort" $T/n.log | head -5
python3 "$R/native/tests/world/compare_world.py" $T/cs.trace $T/n.trace 2>&1 | tail -4
rc=${PIPESTATUS[0]}
grep -a "^W " $T/cs.trace | sort | uniq -c
rm -rf $T
exit $rc
