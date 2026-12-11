#!/bin/sh
# verify.sh <map> <ticks>  -- C# (WorldHarness) vs native for native/tests/world/orders-harkonnen-<map>-win.txt;
# exit 0 when compare_world.py says identical and the C# log records "W Harkonnen Won". Run from anywhere.
set -u
ROOT=$(cd "$(dirname "$0")/../../../.." && pwd)
M=harkonnen-$1; N=$2
D2K_OUT="${D2K_OUT:-$HOME/d2k-out-harkonnen}"
export DOTNET_ROOT=${DOTNET_ROOT:-$HOME/.dotnet10} PATH=$HOME/.dotnet10:$PATH
T=/tmp/opencode/harkonnen-v-$1; mkdir -p /tmp/opencode
cd "$ROOT" || exit 1
dotnet bin/OpenRA.WorldHarness.dll "$HOME/d2k-support" mods/d2k/maps/$M native/tests/world/orders-$M-win.txt $N $T-cs.trace > $T-cs.log 2>&1
( cd native/build/linux && ./openra_native --simworld --lua --pack "$D2K_OUT/$M/mission.pack" \
	--orders ../../tests/world/orders-$M-win.txt --ticks $N --trace $T-n.trace > $T-n.log 2>&1 )
c=$(python3 native/tests/world/compare_world.py $T-cs.trace $T-n.trace 2>&1 | head -5); rc=$?
echo "$c"
w=$(grep -m1 "^W Harkonnen Won" $T-cs.trace); wt=$(awk '/^T /{t=$2} /^W Harkonnen Won/{print t; exit}' $T-cs.trace)
rm -f $T-cs.trace $T-n.trace
case "$c" in *identical*) [ -n "$w" ] && { echo "PASS $M: identical, C# W Harkonnen Won at tick $wt"; exit 0; };; esac
echo "FAIL $M"; exit 1
