#!/bin/bash
# skirmish_ai_runner.sh ORDERS TICKS : skirmish.sh with this checkout's skirmish packs built on the fly (the pack of the order file's map, PackBuilder
# d2kskirmish, cached in $SKIRMISH_AI_PACKS or a scratch directory) and the comparison without the lines no bot package owns yet (compare_bot.sh).
o=$1; n=$2
R=$(cd "$(dirname "$0")/../../.." && pwd)
D2K_DATA=${D2K_DATA:-$(cd "$(git -C "$R" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}
export DOTNET_ROOT=${DOTNET_ROOT:-$HOME/.dotnet10} PATH=$HOME/.dotnet10:$PATH
m=$(awk '$1=="skirmish" && $2=="map" {print $3}' "$R/$o")
PK=${SKIRMISH_AI_PACKS:-${TMPDIR:-/tmp}/skirmish-ai-packs}
mkdir -p "$PK"
map=mods/d2k/maps/$m; [ -d "$R/$map" ] || map=mods/d2k/maps/$m.oramap
if [ ! -f "$PK/$m.pack" ] || [ "$R/PackBuilder/D2kBot3.cs" -nt "$PK/$m.pack" ] || [ "$R/PackBuilder/D2kScript.cs" -nt "$PK/$m.pack" ]; then
	( cd "$R" && dotnet bin/OpenRA.PackBuilder.dll d2kskirmish $map "$D2K_DATA/d2k-content/base" "$PK/$m.pack" "$D2K_DATA/d2k-support" > "$PK/$m.log" 2>&1 ) || { echo "pack failed: $(tail -2 $PK/$m.log | cut -c1-200)"; exit 2; }
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/skirmairun.XXXXXX")
( cd "$R" && "$R/native/tests/world/csref.sh" "$D2K_DATA/d2k-support" $map "$o" $n $T/cs.trace nolua >$T/cs.log 2>&1 )
( cd "$R/native/build/linux" && SIMWORLD_LOG=$T/n.botlog timeout 1800 ./openra_native --simworld --lua --botlog --pack "$PK/$m.pack" --orders "$R/$o" --ticks $n --trace $T/n.trace >$T/n.log 2>&1 )
out=$(python3 "$R/native/tests/world/compare_world.py" $T/cs.trace $T/n.trace 2>&1); rc=$?
(cd "$R" && echo "$out" | head -${HEADLINES:-4})
[ $rc -ne 0 ] && tail -2 $T/n.log | cut -c1-200
if [ -n "${KEEP:-}" ]; then echo "kept: $T"; else rm -rf "$T"; fi
exit $rc
