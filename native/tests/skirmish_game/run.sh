#!/bin/sh
# native/tests/skirmish_game/run.sh -- skirmish game flow on Linux (PASS / FAIL per check; see docs/porting-agent-log.md "skirmish game").
# Needs build/linux/openra_native and the skirmish GAME packs (PackBuilder d2kskirmish with skirmish.palette beside the pack) in
# $D2K_SKIRMISH_GAME_OUT (default $D2K_DATA/d2k-out-skirmish-game): pasty-mesa.pack, worm-graveyard.pack, ui.pack, music.pack, and a
# campaign pack for the menu background (harkonnen-01a from $D2K_OUT).
D2K_DATA="${D2K_DATA:-$(cd "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}"
HERE=$(cd "$(dirname "$0")" && pwd)
BIN="${BIN:-$HERE/../../build/linux/openra_native}"
SK="${D2K_SKIRMISH_GAME_OUT:-$D2K_DATA/d2k-out-skirmish-game}"
OUT="${D2K_OUT:-$D2K_DATA/d2k-out}"
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
for f in pasty-mesa.pack worm-graveyard.pack ui.pack; do
    [ -f "$SK/$f" ] || { echo "NOT RUN: $SK/$f missing"; exit 0; }
done
W=$(mktemp -d /tmp/opencode/skgame.XXXXXX 2>/dev/null || mktemp -d) || exit 1
trap 'rm -rf "$W"' EXIT
fail=0
ok() { echo "PASS  $1"; }
bad() { echo "FAIL  $1"; fail=1; }
mkdir "$W/data"
ln -s "$SK/ui.pack" "$W/data/ui.pack"
[ -f "$SK/music.pack" ] && ln -s "$SK/music.pack" "$W/data/music.pack"
ln -s "$SK/pasty-mesa.pack" "$W/data/pasty-mesa.pack"
ln -s "$SK/worm-graveyard.pack" "$W/data/worm-graveyard.pack"
ln -s "$OUT/harkonnen-01a/mission.pack" "$W/data/harkonnen-01a.pack"
cd "$W" || exit 1
run() { "$BIN" --data data/ "$@" >/dev/null 2>&1; }

# 1 starts: both maps, the log says so; the local player's faction art / colours came from the pack
run --skirmish "$HERE/pm-save.txt" --ticks 20
grep -q "skirmish: pasty-mesa started: local player Multi0 (atreides" openra.log && ok "1 pasty-mesa starts (atreides vs ordos, 2 factions)" || bad "1 pasty-mesa starts"
run --skirmish "$HERE/wg-teams.txt" --ticks 20
grep -q "worm-graveyard started: local player Multi0 (atreides, slot 0), 4 players, 3 factions" openra.log && ok "2 worm-graveyard starts (4 players, 3 factions, teams)" || bad "2 worm-graveyard starts"

# 3 conquest: Victory after the enemy MCV is killed
run --skirmish "$HERE/pm-win.txt" --replay "$HERE/pm-win.txt" --ticks 400 --fast 25
grep -q "skirmish: Victory at tick" openra.log && ok "3 conquest victory" || bad "3 conquest victory"

# 4 save at tick 100 (pause menu, scripted), load, trace identical
OPENRA_GAMETRACE=A.trace run --skirmish "$HERE/pm-save.txt" --replay "$HERE/pm-save.txt" --input "$HERE/save.in" --ticks 400
[ -f saves/pasty-mesa-01.orsave ] && ok "4 skirmish save written" || bad "4 skirmish save written"
grep -q "^#! skirmish 1" saves/pasty-mesa-01.orsave && grep -q "^skirmish slot 1 0 human ordos 184FF2 0" saves/pasty-mesa-01.orsave && ok "5 save carries the skirmish lines" || bad "5 save carries the skirmish lines"
OPENRA_GAMETRACE=B.trace run --load pasty-mesa-01 --ticks 400
grep -q "hash ok" openra.log && ok "6 load: hash ok" || bad "6 load: hash ok"
n=$(wc -c < A.trace)
[ "$n" -gt 100000 ] && cmp -s -n "$n" A.trace B.trace && ok "7 loaded trace == live trace" || bad "7 loaded trace == live trace"
[ $fail = 0 ] && echo "skirmish_game: all PASS" || echo "skirmish_game: FAILED"
exit $fail
