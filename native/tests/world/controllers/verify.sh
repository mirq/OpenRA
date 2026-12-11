#!/bin/sh
# verify.sh MAP ORDERS-FILE TICKS: C# WorldHarness vs native --simworld (+Lua) as gate 40 does; needs D2K_OUT, DOTNET_ROOT.
# Prints "identical" and the C# win line, or the first differences.
set -u
M=$1; F=$2; N=$3
ROOT=$(cd "$(dirname "$0")/../../../.." && pwd)
D2K_OUT=${D2K_OUT:-$HOME/d2k-out-ordos}
T=/tmp/opencode/ordos-v-$M
mkdir -p /tmp/opencode
cd "$ROOT" || exit 2
export DOTNET_ROOT=${DOTNET_ROOT:-$HOME/.dotnet10} PATH=$HOME/.dotnet10:$PATH
dotnet bin/OpenRA.WorldHarness.dll "$HOME/d2k-support" mods/d2k/maps/$M "$F" "$N" $T-cs.trace >$T-cs.log 2>&1
( cd native/build/linux && ./openra_native --simworld --lua --pack "$D2K_OUT/$M/mission.pack" --orders "$ROOT/$F" --ticks "$N" \
	--trace $T-n.trace >$T-n.log 2>&1 )
python3 native/tests/world/compare_world.py $T-cs.trace $T-n.trace 2>&1 | head -5
grep -h "^W " $T-cs.trace | sort | uniq -c | head -4
echo "refused/no-actor lines in native log: $(grep -c "refused\|no map actor" $T-n.log)"
rm -f $T-cs.trace $T-n.trace
