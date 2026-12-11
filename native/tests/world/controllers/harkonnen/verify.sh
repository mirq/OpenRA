#!/bin/sh
# verify.sh <map> <ticks> [orders-file] -- C# (WorldHarness) vs native for native/tests/world/orders-harkonnen-<map>-win.txt;
# PASS when compare_world.py says identical and the C# trace records "W Harkonnen Won". Traces go through gzip
# (FIFOs): a 20000-tick trace is several GB uncompressed. Run from anywhere.
set -u
ROOT=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
M=harkonnen-$1; N=$2
ORD=${3:-native/tests/world/orders-$M-win.txt}
D2K_DATA="${D2K_DATA:-/home/mirek/OpenRA/gamedata}"
D2K_OUT="${D2K_OUT:-$D2K_DATA/d2k-out-harkonnen}"
export DOTNET_ROOT=${DOTNET_ROOT:-$HOME/.dotnet10} PATH=$HOME/.dotnet10:$PATH
T=/tmp/opencode/harkonnen-v-$1$$; mkdir -p /tmp/opencode
cd "$ROOT" || exit 1
rm -f $T-cs.fifo $T-n.fifo; mkfifo $T-cs.fifo $T-n.fifo
gzip -1 < $T-cs.fifo > $T-cs.trace.gz & g1=$!
gzip -1 < $T-n.fifo > $T-n.trace.gz & g2=$!
native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/$M "$ORD" $N $T-cs.fifo > $T-cs.log 2>&1
( cd native/build/linux && ./openra_native --simworld --lua --pack "$D2K_OUT/$M/mission.pack" \
	--orders "$ROOT/$ORD" --ticks $N --trace $T-n.fifo > $T-n.log 2>&1 )
wait $g1 $g2
c=$(python3 native/tests/world/compare_world.py $T-cs.trace.gz $T-n.trace.gz 2>&1 | head -5)
echo "$c"
wt=$(zcat $T-cs.trace.gz | awk '/^T /{t=$2} /^W Harkonnen Won/{print t; exit}')
rm -f $T-cs.fifo $T-n.fifo $T-cs.trace.gz $T-n.trace.gz
case "$c" in *identical*) [ -n "$wt" ] && { echo "PASS $M: identical, C# W Harkonnen Won at tick $wt"; exit 0; };; esac
echo "FAIL $M"; exit 1
