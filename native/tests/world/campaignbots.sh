#!/bin/bash
# campaignbots.sh : the campaign runs that have a bot (ModularBot + BaseBuilderBotModule from the "bot" BOT2 entry), C# harness vs the
# native world: every tick identical. The bot registry (engine/bot.cpp) must leave these exactly as they were.
#   campaignbots.sh [run ...]      run = <map dir name>:<pack dir under $D2K_OUT>:<orders file name without .txt>:<ticks>
# Without arguments the default list below. Needs D2K_DATA (default: the main checkout's gamedata), the built harness and native.
R=$(cd "$(dirname "$0")/../../.." && pwd)
D2K_DATA=${D2K_DATA:-$(cd "$(git -C "$R" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}
D2K_OUT=${D2K_OUT:-$D2K_DATA/d2k-out}
export DOTNET_ROOT=${DOTNET_ROOT:-$HOME/.dotnet10} PATH=$HOME/.dotnet10:$PATH
runs=("$@")
[ ${#runs[@]} -eq 0 ] && runs=(
	atreides-03a:03a:orders-03a-prod:6000
	atreides-03b:03b:orders-03b-prod:6000
	atreides-06a:06a:orders-06a-hard:6000
	atreides-06b:06b:orders-06b-hard:6000
	atreides-05:05:orders-05-hard:9000
	harkonnen-03a:harkonnen-03a:orders-harkonnen-03a-win:10900
	ordos-05:ordos-05:orders-ordos-05-hard:9000
)
T=$(mktemp -d "${TMPDIR:-/tmp}/campaignbots.XXXXXX")
fail=0
for run in "${runs[@]}"; do
	IFS=: read -r map pk orders ticks <<< "$run"
	( cd "$R" && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/$map native/tests/world/$orders.txt $ticks $T/cs.trace >$T/cs.log 2>&1 )
	( cd "$R/native/build/linux" && timeout 3600 ./openra_native --simworld --lua --pack "$D2K_OUT/$pk/mission.pack" \
		--orders "$R/native/tests/world/$orders.txt" --ticks $ticks --trace $T/n.trace >$T/n.log 2>&1 )
	if c=$(python3 "$R/native/tests/world/compare_world.py" $T/cs.trace $T/n.trace 2>&1); then
		echo "PASS $map $orders $ticks: $c"
	else
		echo "FAIL $map $orders $ticks: $(echo "$c" | head -3 | tr '\n' ' ')"
		fail=1
	fi
done
rm -rf "$T"
exit $fail
