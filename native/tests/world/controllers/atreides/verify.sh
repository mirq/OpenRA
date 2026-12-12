#!/bin/sh
# verify.sh <mission e.g. 01b> <ticks> : C# WorldHarness vs native on orders-atreides-<mission>-win.txt
# (cwd-independent; needs D2K_OUT, ~/d2k-support, bin/OpenRA.WorldHarness.dll, DOTNET_ROOT=~/.dotnet10)
m=$1; n=$2
R=$(cd "$(dirname "$0")/../../../../.." && pwd)
D2K_DATA=${D2K_DATA:-/home/mirek/OpenRA/gamedata}
D2K_OUT=${D2K_OUT:-$D2K_DATA/d2k-out-atreides}
T=${CTRL_TMP:-/tmp/opencode}/atreides-v-$m; mkdir -p $T
o=native/tests/world/orders-atreides-$m-win.txt
( cd $R && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$m $o $n $T/cs.trace >$T/cs.log 2>&1 )
( cd $R/native/build/linux && ./openra_native --simworld --lua --pack "$D2K_OUT/$m/mission.pack" --orders ../../../$o --ticks $n --trace $T/n.trace >$T/n.log 2>&1 )
python3 $R/native/tests/world/compare_world.py $T/cs.trace $T/n.trace | tail -3
grep -a "^W " $T/cs.trace | sort | uniq -c
[ -n "$KEEP" ] || rm -f $T/cs.trace $T/n.trace
