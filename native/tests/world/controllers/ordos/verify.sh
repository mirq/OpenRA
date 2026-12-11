#!/bin/sh
# verify.sh MAP ORDERS-FILE TICKS: C# WorldHarness vs native --simworld (+Lua) as gate 40 does; needs D2K_OUT, DOTNET_ROOT.
# Both traces are streamed through gzip (a long C# trace is several GB) and deleted afterwards.
# Prints compare_world's verdict, the winner lines of the C# trace, and the refused-order count of the native run.
set -u
M=$1; F=$2; N=$3
ROOT=$(cd "$(dirname "$0")/../../../../.." && pwd)
D2K_DATA=${D2K_DATA:-/home/mirek/OpenRA/gamedata}
D2K_OUT=${D2K_OUT:-$D2K_DATA/d2k-out-ordos}
mkdir -p /tmp/opencode
D=$(mktemp -d /tmp/opencode/ordos-v.XXXXXX)
T=$D/$M
trap 'rm -rf $D' EXIT
cd "$ROOT" || exit 2
export DOTNET_ROOT=${DOTNET_ROOT:-$HOME/.dotnet10} PATH=$HOME/.dotnet10:$PATH
mkfifo $T-cs.fifo $T-n.fifo
gzip -1 < $T-cs.fifo > $T-cs.trace.gz &
G1=$!
gzip -1 < $T-n.fifo > $T-n.trace.gz &
G2=$!
D2K_DATA=$D2K_DATA native/tests/world/csref.sh "${D2K_SUPPORT:-$D2K_DATA/d2k-support-ordos}" mods/d2k/maps/$M "$F" "$N" $T-cs.fifo >$T-cs.log 2>&1 || : > $T-cs.fifo   # a failed C# run must not leave gzip waiting for a writer
( cd native/build/linux && ./openra_native --simworld --lua --pack "$D2K_OUT/$M/mission.pack" --orders "$ROOT/$F" --ticks "$N" \
	--trace $T-n.fifo >$T-n.log 2>&1 )
wait $G1 $G2
python3 native/tests/world/compare_world.py $T-cs.trace.gz $T-n.trace.gz 2>&1 | head -12
zcat $T-cs.trace.gz | grep "^W " | sort | uniq -c | grep -v Undefined | head -4
echo "refused/no-actor lines in native log: $(grep -c "refused\|no map actor" $T-n.log)"
