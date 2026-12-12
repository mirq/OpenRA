#!/bin/bash
# skirmish.sh <orders file> <ticks> : C# harness (csref.sh, cached; HeadlessWorld.CreateSkirmish) vs the native skirmish world
# (--simworld, the pack of the order file's "skirmish map" line from $D2K_SKIRMISH_OUT, default $D2K_DATA/d2k-out-skirmish: PackBuilder
# d2kskirmish), compare_world. Prints the result; exit 0 when identical. Needs bin/OpenRA.WorldHarness.dll and native/build/linux.
o=$1; n=$2
R=$(cd "$(dirname "$0")/../../.." && pwd)
D2K_DATA=${D2K_DATA:-$(cd "$(git -C "$R" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}
OUT=${D2K_SKIRMISH_OUT:-$D2K_DATA/d2k-out-skirmish}
m=$(awk '$1=="skirmish" && $2=="map" {print $3}' "$R/$o")
map=mods/d2k/maps/$m; [ -d "$R/$map" ] || map=mods/d2k/maps/$m.oramap
T=$(mktemp -d "${TMPDIR:-/tmp}/skirmish.XXXXXX")
( cd "$R" && native/tests/world/csref.sh "$D2K_DATA/d2k-support" $map "$o" $n $T/cs.trace nolua >$T/cs.log 2>&1 )
( cd "$R/native/build/linux" && timeout 900 ./openra_native --simworld --pack "$OUT/$m.pack" --orders "$R/$o" --ticks $n --trace $T/n.trace >$T/n.log 2>&1 )
grep -a "abort\|SimAbort\|simworld: [a-z]*:" $T/n.log | grep -v "ticks," | head -5
python3 "$R/native/tests/world/compare_world.py" $T/cs.trace $T/n.trace 2>&1 | tail -4
rc=${PIPESTATUS[0]}
grep -a "^W " $T/cs.trace | sort | uniq -c | grep -v Undefined
rm -rf $T
exit $rc
