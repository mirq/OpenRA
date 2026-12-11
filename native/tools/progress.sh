#!/bin/bash
# native/tools/progress.sh -- one screen of progress for the parallel port work.
#   native/tools/progress.sh            (or: watch -n 10 -c native/tools/progress.sh)
# Campaign wins: per worktree branch wins-*, a mission counts as "orders" when its
# orders-<map>-win.txt exists there and as "verified" when the file is committed on the branch
# (the agents commit after the C# check). UI packages: commits on ui-* since the base, last one.
# Gates: the newest gate log in $GATE_LOG (default: the lead's scratch log, if given).
ROOT=$(cd "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)
BASE=${PROGRESS_BASE:-c2d5f52ce0}

bar() { # done total width
	local d=$1 t=$2 w=${3:-30} f=0
	[ "$t" -gt 0 ] && f=$((d * w / t))
	printf '['; printf '%*s' "$f" '' | tr ' ' '#'; printf '%*s' $((w - f)) '' | tr ' ' '.'; printf '] %3d/%-3d' "$d" "$t"
}

declare -A MISSIONS
MISSIONS[atreides]="atreides-01b atreides-04 atreides-06a atreides-06b atreides-07 atreides-08 atreides-09a atreides-09b"
MISSIONS[harkonnen]="harkonnen-03a harkonnen-03b harkonnen-04 harkonnen-05 harkonnen-06a harkonnen-06b harkonnen-07 harkonnen-08 harkonnen-09a harkonnen-09b"
MISSIONS[ordos]="ordos-02a ordos-03a ordos-04 ordos-05 ordos-06a ordos-06b ordos-07 ordos-08 ordos-09a ordos-09b"

wt_of() { git -C "$ROOT" worktree list --porcelain | awk -v b="refs/heads/$1" '/^worktree /{w=$2} $0=="branch "b{print w}'; }
age() { local t=$1 n; n=$(date +%s); local m=$(( (n - t) / 60 )); [ $m -lt 60 ] && echo "${m}m ago" || echo "$((m / 60))h$((m % 60))m ago"; }

echo "OpenRA WarpOS port -- progress $(date +%H:%M:%S)   load $(cut -d' ' -f1-3 /proc/loadavg)   disk free $(df -h / | awk 'NR==2{print $4}')"
echo
echo "Campaign wins (orders generated / committed after the C# check)"
tv=0; tt=0
for c in atreides harkonnen ordos; do
	w=$(wt_of "wins-$c"); set -- ${MISSIONS[$c]}; t=$#; g=0; v=0; missing=""
	for m in "$@"; do
		f=native/tests/world/orders-$m-win.txt
		[ $m = atreides-04 ] && [ -n "$w" ] && ! git -C "$w" log --oneline "$BASE"..HEAD -- native/tests/world/orders-04-win.txt native/tests/world/orders-atreides-04-win.txt 2>/dev/null | grep -q . && f=none
		if [ -n "$w" ] && [ -f "$w/$f" ]; then
			g=$((g + 1))
			git -C "$w" log --oneline "$BASE"..HEAD -- "$f" 2>/dev/null | grep -q . && v=$((v + 1)) || missing="$missing ${m#*-}?"
		else missing="$missing ${m#*-}"; fi
	done
	tv=$((tv + v)); tt=$((tt + t))
	last=$([ -n "$w" ] && git -C "$w" log -1 --format='%ct %s' 2>/dev/null)
	printf '  %-10s ' "$c"; bar $v $t 20; printf '  orders %2d  todo:%s\n' $g "${missing:- none}"
	[ -n "$last" ] && printf '             last commit %s: %.70s\n' "$(age ${last%% *})" "${last#* }"
done
printf '  %-10s ' total; bar $tv $tt 20; printf '  (+14 won before -> %d/42 missions)\n' $((tv + 14))
echo
echo "Feature branches (commits since $BASE)"
for p in ui-buildings ui-effects ui-units ui-chrome music-settings saveload; do
	w=$(wt_of "$p")
	if [ -z "$w" ]; then printf '  %-15s (no branch yet)\n' "$p"; continue; fi
	n=$(git -C "$w" rev-list --count "$BASE"..HEAD 2>/dev/null); dirty=$(git -C "$w" status --short 2>/dev/null | wc -l)
	last=$(git -C "$w" log -1 --format='%ct %s' 2>/dev/null)
	printf '  %-15s %2s commits, %3s files changed uncommitted' "$p" "$n" "$dirty"
	[ "$n" -gt 0 ] && printf ', last %s: %.50s' "$(age ${last%% *})" "${last#* }"
	echo
done
echo
L=${GATE_LOG:-}
if [ -n "$L" ] && [ -f "$L" ]; then
	total=$(grep -c '^step "' "$ROOT/native/tests/run_host_tests.sh")
	done=$(grep -cE '(PASS|FAIL|NOT RUN)' "$L"); fail=$(grep -c 'FAIL' "$L")
	cur=$(tail -c 2000 "$L" | tr '\r' '\n' | grep -E '^[0-9]+ ' | tail -1 | cut -c1-60)
	printf 'Host gates  '; bar "$done" "$total" 30; printf '  FAIL %d   now: %s\n' "$fail" "$cur"
fi
C=$ROOT/gamedata/csref
[ -d "$C" ] && echo "C# reference cache: $(ls "$C"/*.done 2>/dev/null | wc -l) runs cached ($(du -sh "$C" | cut -f1))"
