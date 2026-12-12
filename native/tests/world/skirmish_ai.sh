#!/bin/bash
# skirmish_ai.sh ORDERS TICKS [MAPDIR] : a skirmish AI game, C# harness vs the native world, every tick identical.
#
# The order file's "lobby <id> <value>" lines are the lobby the C# harness builds (HeadlessWorld.Create: "bot:<slot> <type>" puts a
# bot into that playable slot, "botoff <Module+Module>" removes bot modules, the rest are lobby options); the same lines, as
# PACKBUILDER_LOBBY, give PackBuilder the same world, so the pack's "bot3" entry carries the bots. A pack is built per run
# (about 15 s; $D2K_DATA/d2k-content and the support directory are needed), then the C# trace (csref.sh, cached) and the native
# trace are compared with compare_bot.sh (without the skirmish world's own shroud / objective lines, see there).
#
#   skirmish_ai.sh native/tests/world/orders-skirm-pm-omnius.txt 6000 [mods/d2k/maps/pasty-mesa]
# Exit 0 when identical. Env: D2K_DATA, KEEP=1 keeps the scratch directory (traces, pack, bot logs; its path is printed).
O=$1; N=$2
R=$(cd "$(dirname "$0")/../../.." && pwd)
MAP=${3:-mods/d2k/maps/pasty-mesa}
D2K_DATA=${D2K_DATA:-$(cd "$(git -C "$R" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}
export DOTNET_ROOT=${DOTNET_ROOT:-$HOME/.dotnet10} PATH=$HOME/.dotnet10:$PATH
T=$(mktemp -d "${TMPDIR:-/tmp}/skirmai.XXXXXX")
cd "$R" || exit 2
cp "$D2K_DATA/d2k-out/mission.palette" "$D2K_DATA/d2k-out/mission.palette.map" "$T/" || { echo "no palette in $D2K_DATA/d2k-out"; exit 2; }
PL=$(grep '^lobby ' "$O" | awk '{print $2"="$3}' | paste -sd,)
PACKBUILDER_LOBBY="$PL" dotnet bin/OpenRA.PackBuilder.dll d2kmap "$MAP" "$D2K_DATA/d2k-content/base" "$T/mission.pack" "$T/mission.render" \
	mission "$D2K_DATA/d2k-support" > "$T/pack.log" 2>&1 || { echo "pack failed: $(tail -2 $T/pack.log | cut -c1-200)"; exit 2; }
WORLDHARNESS_BOTLOG=1 native/tests/world/csref.sh "$D2K_DATA/d2k-support" "$MAP" "$O" "$N" "$T/cs.trace" nolua > "$T/cs.log" 2> "$T/cs.err"
( cd native/build/linux && SIMWORLD_LOG="$T/n.botlog" ./openra_native --simworld --lua --botlog --pack "$T/mission.pack" --orders "$R/$O" \
	--ticks "$N" --trace "$T/n.trace" > "$T/n.log" 2>&1 )
out=$(native/tests/world/compare_bot.sh "$T/cs.trace" "$T/n.trace" 2>&1); rc=$?
echo "$out" | head -${HEADLINES:-4}
[ $rc -ne 0 ] && tail -2 "$T/n.log" | cut -c1-200
if [ -n "${KEEP:-}" ]; then echo "kept: $T"; else rm -rf "$T"; fi
exit $rc
