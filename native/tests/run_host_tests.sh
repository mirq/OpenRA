#!/bin/sh
# native/tests/run_host_tests.sh -- every host-side gate in one command.
#
#   native/tests/run_host_tests.sh [--csharp]
#
#  1. Makefile.wos check-files (SDL exclusion by name)
#  2. Linux build, warning count must be 0
#  3. WarpOS build (ET_REL contract is checked inside the makefile)
#  4. M1 RNG fixture on Linux: two runs byte-identical + equal to the C# expected file
#  5. --csharp: the upstream NUnit baseline (509 pass / 0 fail / 2 skipped expected)
#
# Never regenerates expected files (PORTING-TESTS.md rule 1). The emulated
# WarpOS run is separate: native/tools/emu/wos_parity.sh.
# Game data (never in git; /gamedata/ is in .git/info/exclude): the main checkout's gamedata/, shared by worktrees.
D2K_DATA="${D2K_DATA:-$(cd "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}"
export D2K_DATA

set -u
NATIVE=$(cd "$(dirname "$0")/.." && pwd)
cd "$NATIVE" || exit 1
EXPECTED=tests/traces/expected/mt_seed42_1000.bin
fail=0
# Per-machine cross-toolchain paths (WOS_TOOLCHAIN_BIN, MOS2WOS_ROOT), when present.
[ -f "$HOME/amiga/env.sh" ] && . "$HOME/amiga/env.sh"
# The option, kept: later gates reuse the positional parameters (set -- $run).
CSHARP="${1:-}"
step() { printf '%-44s' "$1"; }
ok() { echo "PASS${1:+ ($1)}"; }
bad() { echo "FAIL${1:+ ($1)}"; fail=1; }

# Traces of an earlier run must never stand in for a crashed one (a failed harness leaves no new file).
# A private scratch dir per run: several checkouts (worktree agents) run these gates at the same time and
# shared /tmp/opencode/<name> files clobbered each other (and the old rm -f /tmp/opencode/*.trace deleted
# other runs' traces).
mkdir -p /tmp/opencode && T=$(mktemp -d /tmp/opencode/gates.XXXXXX) || exit 1
trap 'rm -rf "$T"' EXIT

step "1 check-files (SDL exclusion)"
make -s -f Makefile.wos check-files >/dev/null 2>&1 && ok || bad

step "2 Linux build, 0 warnings"
w=$(make -f Makefile.linux 2>&1 | grep -cE 'warning|error')
[ -x build/linux/openra_native ] && [ "$w" = 0 ] && ok || bad "$w warnings/errors"

step "3 WarpOS build + ET_REL check"
if ! make -s -f Makefile.wos check-tools >/dev/null 2>&1; then echo "NOT RUN (no WarpOS cross toolchain; see ~/amiga/env.sh)"
else make -f Makefile.wos >/tmp/openra-wos-build.log 2>&1 && ok || bad "see /tmp/openra-wos-build.log"; fi

step "4 M1 RNG parity, Linux"
rm -f build/linux/t1.bin build/linux/t2.bin
( cd build/linux && SDL_VIDEODRIVER=dummy ./openra_native --sim 1000 --seed 42 --trace t1.bin \
  && SDL_VIDEODRIVER=dummy ./openra_native --sim 1000 --seed 42 --trace t2.bin ) >/dev/null 2>&1
if cmp -s build/linux/t1.bin build/linux/t2.bin && cmp -s build/linux/t1.bin "$EXPECTED"; then ok "byte-identical x2 + vs C#"
else bad; python3 tests/traces/compare_traces.py "$EXPECTED" build/linux/t1.bin; fi

step "5 M3 pack loader, Linux"
pt() { ( cd build/linux && ./openra_native --packtest --pack "$1" --dump $T/pack-dump.out >/dev/null 2>&1 ); }
rm -rf $T/pk && mkdir -p $T/pk
P="$NATIVE/tests/packs/fixture.pack"
head -c $(( $(stat -c%s "$P") - 20 )) "$P" > $T/pk/truncated.pack
cp "$P" $T/pk/badmagic.pack
printf 'XPAK' | dd of=$T/pk/badmagic.pack bs=1 seek=0 count=4 conv=notrunc 2>/dev/null
cp "$P" $T/pk/badver.pack
printf '\377' | dd of=$T/pk/badver.pack bs=1 seek=7 count=1 conv=notrunc 2>/dev/null
t=0
pt $T/pk/truncated.pack && { echo "truncated accepted"; t=1; }
pt $T/pk/badmagic.pack && { echo "badmagic accepted"; t=1; }
pt $T/pk/badver.pack && { echo "badver accepted"; t=1; }
if pt "$P" && cmp -s $T/pack-dump.out tests/packs/fixture-expected.dump && [ "$t" = 0 ]; then ok "fixture + dump identical; truncated/badmagic/badver rejected"
else bad "valid-load or rejection failed"; fi

step "6 M3 render parity, Linux"
( cd build/linux && ./openra_native --rendertest --pack "$NATIVE/tests/packs/fixture.pack" --out $T/render.out >/dev/null 2>&1 )
cmp -s $T/render.out tests/packs/render-expected.bin && ok "framebuffer+palette identical to C#" || bad

step "7 M4 integer math parity, Linux"
( cd build/linux && ./openra_native --mathtest --out $T/math.out >/dev/null 2>&1 )
cmp -s $T/math.out tests/math/math-expected.txt && ok "$(wc -l < tests/math/math-expected.txt) results identical to C#" || bad

step "8 M4 A* (PathSearch) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --pathtest --out $T/path.out >/dev/null 2>&1 )
cmp -s $T/path.out tests/path/path-expected.txt && ok "$(wc -l < tests/path/path-expected.txt) trace lines identical to C#" || bad

step "9 M4 dense graph (GridPathGraph) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --densetest --out $T/dense.out >/dev/null 2>&1 )
cmp -s $T/dense.out tests/dense/dense-expected.txt && ok "$(wc -l < tests/dense/dense-expected.txt) trace lines identical to C#" || bad

step "10 M4 movement (MoveStepper) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --movetest --out $T/move.out >/dev/null 2>&1 )
cmp -s $T/move.out tests/move/move-expected.txt && ok "$(wc -l < tests/move/move-expected.txt) trace lines identical to C#" || bad

step "11 M4 actor blocking (CanMoveFreelyInto) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --blocktest --out $T/block.out >/dev/null 2>&1 )
cmp -s $T/block.out tests/block/block-expected.txt && ok "$(wc -l < tests/block/block-expected.txt) table rows identical to C#" || bad

step "12 M4 actor map / occupancy (UpdateCellBlocking + IsBlockedBy) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --occtest --out $T/occ.out >/dev/null 2>&1 )
cmp -s $T/occ.out tests/occ/occ-expected.txt && ok "$(wc -l < tests/occ/occ-expected.txt) rows identical to C#" || bad

step "13 M4 Move activity (arcs, turn-in-place, chaining) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --acttest --out $T/act.out >/dev/null 2>&1 )
cmp -s $T/act.out tests/act/act-expected.txt && ok "$(wc -l < tests/act/act-expected.txt) trace lines identical to C#" || bad

step "14 M3 renderer (scroll, player-colour sprites, glyphs) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --spritetest --palette ../../tests/sprite/palette.bin --out $T/sprite.out >/dev/null 2>&1 )
cmp -s $T/sprite.out tests/sprite/sprite-expected.bin && ok "40 frames ($(wc -c < tests/sprite/sprite-expected.bin) bytes) identical to C# reference" || bad

# Real Dune 2000 content is never in the repo: this gate runs only when a pack built from the
# user's own copy exists (PackBuilder d2kmap ... -> $D2K_OUT/a01a.pack + a01a.render).
D2K_OUT="${D2K_OUT:-$D2K_DATA/d2k-out}"
step "15 M3 real D2k map render, Linux"
if [ -f "$D2K_OUT/a01a.pack" ] && [ -f "$D2K_OUT/a01a.render" ]; then
	( cd build/linux && timeout 60 ./openra_native --d2krender --pack "$D2K_OUT/a01a.pack" --out $T/d2k.out >/dev/null 2>&1 )
	cmp -s $T/d2k.out "$D2K_OUT/a01a.render" && ok "2 views of real atreides-01a terrain identical to C# (upstream R8 decode)" || bad
else
	echo "15 M3 real D2k map render, Linux             NOT RUN (no pack in $D2K_OUT)"
fi

step "16 M3 real D2k unit/building sprites, Linux"
if [ -f "$D2K_OUT/spr.pack" ] && [ -f "$D2K_OUT/spr.render" ]; then
	( cd build/linux && timeout 60 ./openra_native --d2ksprites --pack "$D2K_OUT/spr.pack" --out $T/spr.out >/dev/null 2>&1 )
	cmp -s $T/spr.out "$D2K_OUT/spr.render" && ok "33 real sprite frames identical to C# (upstream R8 decode)" || bad
else
	echo "16 M3 real D2k unit/building sprites, Linux  NOT RUN (no pack in $D2K_OUT)"
fi

step "17 M5 scene (reduced palette + player banks) parity, Linux"
if [ -f "$D2K_OUT/scene.pack" ] && [ -f "$D2K_OUT/scene.render" ]; then
	( cd build/linux && timeout 60 ./openra_native --d2kscene --pack "$D2K_OUT/scene.pack" --out $T/scene.out >/dev/null 2>&1 )
	cmp -s $T/scene.out "$D2K_OUT/scene.render" && ok "terrain + 8 player-coloured quads identical to C#" || bad
else
	echo "17 M5 scene parity, Linux                     NOT RUN (no pack in $D2K_OUT)"
fi

step "18 M4 blocked-path Move (wait / repath / unblock) parity, Linux"
( cd build/linux && timeout 60 ./openra_native --blockmovetest --out $T/blockedmove.out >/dev/null 2>&1 )
cmp -s $T/blockedmove.out tests/blockedmove/blockedmove-expected.txt && ok "$(wc -l < tests/blockedmove/blockedmove-expected.txt) trace lines identical to C# (10 scenarios)" || bad

# The live scroll path shares LiveScene with the static scene; its frame 50 must be the very
# frame the static gate compares (scroll 100,50).
step "19 M3 live scene scroll (frame 50 == static view), Linux"
if [ -f "$D2K_OUT/scene.pack" ] && [ -f "$D2K_OUT/scene.render" ]; then
	( cd build/linux && timeout 60 ./openra_native --scenelive --pack "$D2K_OUT/scene.pack" --out $T/scenelive.out >/dev/null 2>&1 )
	tail -c +307201 $T/scenelive.out | head -c 307200 > $T/scenelive.f50
	cmp -s $T/scenelive.f50 "$D2K_OUT/scene.render" && ok "frame 50 of the live scroll == static C# expected (4 frames written)" || bad
else
	echo "19 M3 live scene scroll, Linux             NOT RUN (no pack in $D2K_OUT)"
fi

# The real PathFinder.FindPathToTargetCell (HierarchicalPathFinder) on atreides-01a at tick 0; the
# native side reads the queries from the expected file. Needs a mission pack with the "pathing"
# entry (PackBuilder d2kmap ... mission SUPPORTDIR from this tree).
step "26 M4 path finder (HierarchicalPathFinder) parity, Linux"
if [ -f "$D2K_OUT/mission.pack" ]; then
	( cd build/linux && timeout 60 ./openra_native --hpftest --pack "$D2K_OUT/mission.pack" --queries ../../tests/hpf/hpf-expected.txt --out $T/hpf.out >$T/hpf.log 2>&1 )
	cmp -s $T/hpf.out tests/hpf/hpf-expected.txt && ok "$(wc -l < tests/hpf/hpf-expected.txt) paths identical to C#" || bad "$(tail -1 $T/hpf.log)"
else
	echo "26 M4 path finder parity, Linux               NOT RUN (no mission.pack in $D2K_OUT)"
fi

# The native world against the real OpenRA world (OpenRA.WorldHarness, headless, no Lua) on
# atreides-01a (4 order files, 400-1000 ticks): positions, facings, activities, health, per-player
# shroud (visible / explored cells), frozen actors and the SharedRandom draw
# count on every tick. Needs the support dir, a mission pack with the "combat" + "shroud" entries, the built
# harness (dotnet build -c Release native/tests/world/csharp/WorldHarness.csproj).
step "27 01a world (4 runs) identical to OpenRA"
if [ -f "$D2K_OUT/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run in "orders-01a 400" "orders-01a-combat 1000" "orders-01a-attack 800" "orders-01a-fog 800"; do
		o=${run% *}; n=${run#* }
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-01a \
			native/tests/world/$o.txt $n $T/world-cs.trace nolua >$T/world-cs.log 2>&1 )
		( cd build/linux && timeout 120 ./openra_native --simworld --pack "$D2K_OUT/mission.pack" \
			--orders ../../tests/world/$o.txt --ticks $n --trace $T/world-n.trace >$T/world-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/world-cs.trace $T/world-n.trace 2>&1) \
			&& r="$r$o: $c; " || { r="$r$o: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Plan P6: base building on 01a against the real OpenRA world: production, placement, concrete,
# power, the refinery's carryall delivery and the harvester's loop (orders-01a-base.txt, 4000 ticks;
# P/Q/R trace lines: cash and power, queue items, resource cells). Needs a mission pack with the
# "economy" (ECO1) and "combat" (CMB2) entries.
step "28 01a base building 4000 ticks identical to OpenRA"
if [ -f "$D2K_OUT/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-01a \
		native/tests/world/orders-01a-base.txt 4000 $T/base-cs.trace nolua >$T/base-cs.log 2>&1 )
	( cd build/linux && timeout 300 ./openra_native --simworld --pack "$D2K_OUT/mission.pack" \
		--orders ../../tests/world/orders-01a-base.txt --ticks 4000 --trace $T/base-n.trace >$T/base-n.log 2>&1 )
	c=$(python3 tests/world/compare_world.py $T/base-cs.trace $T/base-n.trace 2>&1) \
		&& ok "$c" || bad "$(echo "$c" | head -3 | tr '\n' ' ')"
else
	echo "NOT RUN (no mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Plan P7: 01a WITH the mission script (atreides01a.lua, campaign.lua, utils.lua run unchanged) against
# the real OpenRA world with its Lua: the Harkonnen wave (Reinforcements + Hunt), the Atreides
# reinforcements, mentat hints, objectives, win states, messages, speech (M/N/X/W/O trace lines) on
# every tick. orders-01a-lua: the trikes kill the Harkonnen, the secondary objective completes;
# orders-01a-win: base building until 2500 spice are stored, the Atreides win (4990 ticks: OpenRA's
# ActorSpawnManager sends a sandworm at 5000); orders-01a-long (plan P9): 20000 ticks with the spice
# bloom's burst, three sandworms swallowing four harvesters, HarvesterInsurance; orders-01a-lose: the
# conyard burns (WithDamageOverlay draws) and dies (FireProjectilesOnDeath debris bullets with bounces,
# FireWarheadsOnDeath), the Atreides lose at 459. Needs a mission pack
# with the "script" and "creeps" entries.
step "29 01a with Lua (4 runs) identical to OpenRA"
if [ -f "$D2K_OUT/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run in "orders-01a-lua 3000" "orders-01a-win 4990" "orders-01a-lose 1000" "orders-01a-long 20000"; do
		o=${run% *}; n=${run#* }
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-01a \
			native/tests/world/$o.txt $n $T/lua-cs.trace >$T/lua-cs.log 2>&1 )
		( cd build/linux && timeout 300 ./openra_native --simworld --lua --pack "$D2K_OUT/mission.pack" \
			--orders ../../tests/world/$o.txt --ticks $n --trace $T/lua-n.trace >$T/lua-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/lua-cs.trace $T/lua-n.trace 2>&1) \
			&& r="$r$o: $c; " || { r="$r$o: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# The rest of a game (WITH Lua, "units" UNT1 entry): veterancy, concrete damage, damage-state speed,
# NotifyBlocker / Nudge (orders-01a-veteran); a harvester killed empty and its husk (orders-01a-husk);
# a unit crushing the spice bloom (orders-01a-crush); two refineries, dock occupancy, a full harvester's
# shrapnel (orders-01a-tworef); the carryall's landing search and holding pattern (orders-01a-carryall);
# Atreides 01b with its own pack ($D2K_OUT/01b/mission.pack: base, husk, veterancy; orders-01b-rest).
step "30 01a / 01b rest of a game (6 runs) identical to OpenRA"
if [ -f "$D2K_OUT/mission.pack" ] && [ -f "$D2K_OUT/01b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run in "orders-01a-veteran 3000 01a" "orders-01a-husk 3500 01a" "orders-01a-crush 3800 01a" \
		"orders-01a-tworef 7000 01a" "orders-01a-carryall 3600 01a" "orders-01b-rest 4500 01b"; do
		set -- $run
		o=$1; n=$2; m=$3
		p="$D2K_OUT/mission.pack"; [ "$m" = 01b ] && p="$D2K_OUT/01b/mission.pack"
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$m \
			native/tests/world/$o.txt $n $T/rest-cs.trace >$T/rest-cs.log 2>&1 )
		( cd build/linux && timeout 300 ./openra_native --simworld --lua --pack "$p" \
			--orders ../../tests/world/$o.txt --ticks $n --trace $T/rest-n.trace >$T/rest-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/rest-cs.trace $T/rest-n.trace 2>&1) \
			&& r="$r$o: $c; " || { r="$r$o: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no mission.pack / 01b/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 02a / 02b WITH their Lua scripts (campaign.lua, utils.lua, the map's script and its AI): the
# Harkonnen campaign AI (player.Build at the barracks, SendAttack / IdleHunt, DefendAndRepairBase:
# OnDamaged -> CheckArea, StartBuildingRepairs), the carryall waves (ReinforceWithTransport: Cargo,
# Land, UnloadCargo, ReturnToCell), the Atreides' own production (every ClassicProductionQueue: exits,
# LeaveProductionActivity, rally points, the primary building), ActorMap bin order (SpreadDamage,
# AutoTarget, Map.ActorsInCircle). Per map: production (20000 ticks: a long game, three waves survived),
# win (the Harkonnen destroyed by attack-moves and attacks) and lose (no orders: the Atreides fall); 02a also
# a crate pickup (Crate.OnCrush: the selection shares of every crate action, GiveCash).
# Needs $D2K_OUT/02a/mission.pack and $D2K_OUT/02b/mission.pack (PackBuilder d2kmap ... atreides-02a / 02b).
step "31 02a / 02b with Lua (7 runs) identical to OpenRA"
if [ -f "$D2K_OUT/02a/mission.pack" ] && [ -f "$D2K_OUT/02b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run in "orders-02a-prod 20000 02a" "orders-02a-win 12500 02a" "orders-02a-lose 13000 02a" "orders-02a-crate 3000 02a" \
		"orders-02b-prod 20000 02b" "orders-02b-win 11500 02b" "orders-02b-lose 13000 02b"; do
		set -- $run
		o=$1; n=$2; m=$3
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$m \
			native/tests/world/$o.txt $n $T/m02-cs.trace >$T/m02-cs.log 2>&1 )
		( cd build/linux && timeout 300 ./openra_native --simworld --lua --pack "$D2K_OUT/$m/mission.pack" \
			--orders ../../tests/world/$o.txt --ticks $n --trace $T/m02-n.trace >$T/m02-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m02-cs.trace $T/m02-n.trace 2>&1) \
			&& r="$r$o: $c; " || { r="$r$o: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 02a/mission.pack / 02b/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 03a / 03b WITH their Lua scripts: the Ordos campaign AI (actor.Produce of its upgrades,
# player.Build at the barracks and light factory, 03b's defence perimeter and scouts), the map refinery's
# load delivery, the Upgrade queue (upgrade actors without IOccupySpace) and the units it unlocks
# (troopers: Bazooka, quads: Rocket -- armament Bullets), StoresPlayerResources.Killed, AffectsShroud's
# first-tick update. Per map: production (20000 ticks: a long game), win (5000 Solaris stored: two
# refineries, two silos) and loss (03a: no orders; 03b: the Atreides units attack-move into the Ordos base);
# 03a also debris and crates (crate_explosion, a carryall.debris force-fired: crate + debris.large).
# Needs $D2K_OUT/03a/mission.pack and $D2K_OUT/03b/mission.pack (PackBuilder d2kmap ... atreides-03a / 03b).
step "32 03a / 03b with Lua (7 runs) identical to OpenRA"
if [ -f "$D2K_OUT/03a/mission.pack" ] && [ -f "$D2K_OUT/03b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run in "orders-03a-prod 20000 03a" "orders-03a-win 7500 03a" "orders-03a-lose 13800 03a" "orders-03a-debris 5000 03a" \
		"orders-03b-prod 20000 03b" "orders-03b-win 6500 03b" "orders-03b-lose 16500 03b"; do
		set -- $run
		o=$1; n=$2; m=$3
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$m \
			native/tests/world/$o.txt $n $T/m03-cs.trace >$T/m03-cs.log 2>&1 )
		( cd build/linux && timeout 300 ./openra_native --simworld --lua --pack "$D2K_OUT/$m/mission.pack" \
			--orders ../../tests/world/$o.txt --ticks $n --trace $T/m03-n.trace >$T/m03-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m03-cs.trace $T/m03-n.trace 2>&1) \
			&& r="$r$o: $c; " || { r="$r$o: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m03-cs.trace $T/m03-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 03a/mission.pack / 03b/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 03a / 03b above easy ("lobby difficulty normal|hard" in the order file): the script's
# Ordos.GrantCondition("base-rebuilder") enables BaseBuilderBotModule@Ordos (rally points, building choice and
# placement, refineries, the campaign bot's auto concrete; its World.LocalRandom is the harness's BotTickSwap
# stream), the always-ticking ResourceMapBotModule, UnloadCargo's blocked exits (03a hard); 03b's
# HarvesterDebris.Deploy() (Transforms -> sandworm.script, WithMakeAnimation pausing its Mobile).
step "33 03a / 03b difficulties + debris transform (4 runs) identical to OpenRA"
if [ -f "$D2K_OUT/03a/mission.pack" ] && [ -f "$D2K_OUT/03b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run in "orders-03a-normal 14000 03a" "orders-03a-hard 16000 03a" "orders-03b-normal 20000 03b" "orders-03b-debris 9000 03b"; do
		set -- $run
		o=$1; n=$2; m=$3
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$m \
			native/tests/world/$o.txt $n $T/m33-cs.trace >$T/m33-cs.log 2>&1 )
		( cd build/linux && timeout 300 ./openra_native --simworld --lua --pack "$D2K_OUT/$m/mission.pack" \
			--orders ../../tests/world/$o.txt --ticks $n --trace $T/m33-n.trace >$T/m33-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m33-cs.trace $T/m33-n.trace 2>&1) \
			&& r="$r$o: $c; " || { r="$r$o: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m33-cs.trace $T/m33-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 03a/mission.pack / 03b/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 04 WITH its Lua scripts: combat tanks and gun turrets (AttackTurreted / AttackFollow + Turreted, turret
# facings as "U" trace lines, recoil), the fremen's two armaments, walls (BlocksProjectiles stopping 80mm shells,
# PlaceBuilding of a wall = the LineBuild order), map spice blooms (also killed by a shell), the sietch's production
# (Fremen.Build nsfremen) and guards (actor.Guard: AttackMove + Follow), proximity triggers (HarkonnenRally1's
# reinforcements, the fremen leaving the sietch), Actor.Create (upgrade.barracks, invisibleBlocker), frigate debris.
# Runs: production (easy, 20000), win (easy, 15500: won 15244), lose (easy), normal, hard. Needs $D2K_OUT/04/mission.pack (PackBuilder d2kmap ... atreides-04).
step "34 04 with Lua (5 runs) identical to OpenRA"
if [ -f "$D2K_OUT/04/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run04 in orders-04-prod:20000 orders-04-win:15500 orders-04-lose:16000 orders-04-normal:16000 orders-04-hard:9500; do
		o04=${run04%%:*}; n04=${run04##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-04 \
			native/tests/world/$o04.txt $n04 $T/m34-cs.trace >$T/m34-cs.log 2>&1 )
		( cd build/linux && timeout 600 ./openra_native --simworld --lua --pack "$D2K_OUT/04/mission.pack" \
			--orders ../../tests/world/$o04.txt --ticks $n04 --trace $T/m34-n.trace >$T/m34-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m34-cs.trace $T/m34-n.trace 2>&1) \
			&& r="$r$o04: $c; " || { r="$r$o04: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m34-cs.trace $T/m34-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 04/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 05 WITH its Lua scripts: the Harkonnen carryall ferrying its harvesters (AutoCarryall: PickupUnit, Land on
# the cargo, the "notmobile" pause), the map aircraft's creation, the repair pad's transit-only cells, footprint (cell)
# triggers (Trigger.OnEnteredFootprint), CVec, Utils.FormatTime (the contraband timer), the Smugglers' frigate (a
# non-sliding, hovering Cargo transport) landing at the starport at 15000, the campaign bot above easy.
# Runs: production (easy, 20000; lost 14236), lose (easy, 8500: lost 8177), normal (20000), hard (20000); win (easy, 10500:
# engineers capture the Harkonnen barracks 10371, won 10446: Captures / CaptureActor / ChangeOwnerSync / Trigger.OnCapture),
# starport (9500: the starport captured, contraband frigate with the mcv, the Smugglers' wind traps sold by Lua), sell (1200:
# Sellable, make animation backwards, SpawnActorsOnSell), repair (1500: Repairable / Resupply at the repair pad).
# Needs $D2K_OUT/05/mission.pack (PackBuilder d2kmap ... atreides-05).
step "35 05 with Lua (8 runs) identical to OpenRA"
if [ -f "$D2K_OUT/05/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run05 in orders-05-prod:20000 orders-05-lose:8500 orders-05-normal:20000 orders-05-hard:20000 orders-05-win:10500 \
		orders-05-starport:9500 orders-05-sell:1200 orders-05-repair:1500; do
		o05=${run05%%:*}; n05=${run05##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-05 \
			native/tests/world/$o05.txt $n05 $T/m35-cs.trace >$T/m35-cs.log 2>&1 )
		( cd build/linux && timeout 600 ./openra_native --simworld --lua --pack "$D2K_OUT/05/mission.pack" \
			--orders ../../tests/world/$o05.txt --ticks $n05 --trace $T/m35-n.trace >$T/m35-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m35-cs.trace $T/m35-n.trace 2>&1) \
			&& r="$r$o05: $c; " || { r="$r$o05: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m35-cs.trace $T/m35-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 05/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 06a / 06b WITH their Lua scripts: the siege tank (AttackFrontal TargetFrozenActors, a Turreted that never turns),
# the Missile projectile (missile tanks, the rocket turret's TowerMissile, DebrisMissile from FireProjectilesOnDeath),
# Map.ClosestEdgeCell, the RevealMap crate, a map harvester, Mobile.OnBecomingIdle out of the repair pad's transit-only
# cells, the mcv's DeployTransform into a construction yard (06a prod), runtime gun turrets with their make animation
# (AttackTurreted paused by build-incomplete), the rocket turret paused at low power (06b), the campaign bot above easy.
# Needs $D2K_OUT/06a|06b/mission.pack (PackBuilder d2kmap ... atreides-06a / 06b). 06a win: not at parity yet.
step "36 06a / 06b with Lua (8 runs) identical to OpenRA"
if [ -f "$D2K_OUT/06a/mission.pack" ] && [ -f "$D2K_OUT/06b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run06 in orders-06a-prod:16000:06a orders-06a-lose:12000:06a orders-06a-normal:9000:06a orders-06a-hard:6000:06a \
		orders-06b-hard:6000:06b orders-06b-normal:13500:06b orders-06b-easy:9000:06b orders-06b-prod:12000:06b; do
		o06=${run06%%:*}; rest06=${run06#*:}; n06=${rest06%%:*}; m06=${rest06##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$m06 \
			native/tests/world/$o06.txt $n06 $T/m36-cs.trace >$T/m36-cs.log 2>&1 )
		( cd build/linux && timeout 600 ./openra_native --simworld --lua --pack "$D2K_OUT/$m06/mission.pack" \
			--orders ../../tests/world/$o06.txt --ticks $n06 --trace $T/m36-n.trace >$T/m36-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m36-cs.trace $T/m36-n.trace 2>&1) \
			&& r="$r$o06: $c; " || { r="$r$o06: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m36-cs.trace $T/m36-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 06a or 06b mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 07 with Lua against OpenRA: Map.CenterOfCell (proximity triggers), the SonicBlast projectile and the
# devastator in the pack (its deploy / meltdown not ported: never ordered), long voice entry names.
# Needs $D2K_OUT/07/mission.pack (PackBuilder d2kmap ... atreides-07).
step "37 07 with Lua (4 runs) identical to OpenRA"
if [ -f "$D2K_OUT/07/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run07 in orders-07-attack:12000 orders-07-hard:12000 orders-07-normal:12500 orders-07-easy:9000; do
		o07=${run07%%:*}; n07=${run07##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-07 \
			native/tests/world/$o07.txt $n07 $T/m37-cs.trace >$T/m37-cs.log 2>&1 )
		( cd build/linux && timeout 600 ./openra_native --simworld --lua --pack "$D2K_OUT/07/mission.pack" \
			--orders ../../tests/world/$o07.txt --ticks $n07 --trace $T/m37-n.trace >$T/m37-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m37-cs.trace $T/m37-n.trace 2>&1) \
			&& r="$r$o07: $c; " || { r="$r$o07: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m37-cs.trace $T/m37-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 07/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 08 with Lua against OpenRA: the sonic tank's SonicBlast (SpreadDamage on a hit shape's vertical offsets),
# smugglers changing owner (ChangeOwnerSync with AutoTarget), Utils.Concat, Player.GetActors, Actor.Attack, a paused
# Mobile (carryall pickup lock) as an immovable blocker of the hierarchical path finder (the saboteur: gate 40's
# atreides-08-sab fixture).
step "38 08 with Lua (3 runs) identical to OpenRA"
if [ -f "$D2K_OUT/08/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run08 in orders-08-hard:7000 orders-08-normal:12500 orders-08-easy:9000; do
		o08=${run08%%:*}; n08=${run08##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-08 \
			native/tests/world/$o08.txt $n08 $T/m38-cs.trace >$T/m38-cs.log 2>&1 )
		( cd build/linux && timeout 600 ./openra_native --simworld --lua --pack "$D2K_OUT/08/mission.pack" \
			--orders ../../tests/world/$o08.txt --ticks $n08 --trace $T/m38-n.trace >$T/m38-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m38-cs.trace $T/m38-n.trace 2>&1) \
			&& r="$r$o08: $c; " || { r="$r$o08: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m38-cs.trace $T/m38-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 08/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Atreides 09a / 09b with Lua against OpenRA: map-placed starport / high tech factory / research centre / repair pad /
# palace (PrimaryBuilding inert), Corrino, Actor.Cost (SCR4 cost table), GetActorsByTypes, the bot's refinery placement
# (ResourceMapModule values no resource type: "spice" vs "Spice", BOT2) and its starport rally point (the bulk queue's
# locomotors, ECO8), the Death Hand (NukePower / NukeLaunch / FireCluster, CMB8) in the normal runs (12500 ticks).
step "39 09a / 09b with Lua (6 runs) identical to OpenRA"
if [ -f "$D2K_OUT/09a/mission.pack" ] && [ -f "$D2K_OUT/09b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run09 in 09a-hard:9900 09a-normal:12500 09a-easy:9900 09b-hard:9900 09b-normal:12500 09b-easy:9900; do
		n09=${run09##*:}; run09=${run09%%:*}; m09=${run09%%-*}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$m09 \
			native/tests/world/orders-$run09.txt $n09 $T/m39-cs.trace >$T/m39-cs.log 2>&1 )
		( cd build/linux && timeout 600 ./openra_native --simworld --lua --pack "$D2K_OUT/$m09/mission.pack" \
			--orders ../../tests/world/orders-$run09.txt --ticks $n09 --trace $T/m39-n.trace >$T/m39-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m39-cs.trace $T/m39-n.trace 2>&1) \
			&& r="$r$run09: $c; " || { r="$r$run09: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m39-cs.trace $T/m39-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 09a / 09b mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# The Ordos and Harkonnen campaigns with Lua against OpenRA (no orders): each map's pack in $D2K_OUT/<map> (run_all_tests).
# ordos-08 / 09a / 09b run past their first AirstrikePower (tick 8000); harkonnen-06b / 09a, ordos-08 / 09b to 20000
# (cell triggers with dead actors, cloak in Target.IsValidFor, MoveOnto generation, airborne TargetTypes). Every
# mission was checked to 20000 with these orders (docs/porting-agent-log.md).
# Fixture maps (tests/world/maps): ordos-08-orni shoots an ornithopter down (FallsToEarth), atreides-08-sab sends the
# saboteur early (Demolition / Demolishable), atreides-08-port gives the player a starport (BulkProductionQueue,
# PurchaseOrder, the frigate's DeliverBulkOrder), a palace (the Fremen ProduceActorPower) and a repair pad built in the game
# (Resupply), harkonnen-08-nuke fires
# the player's Death Hand (NukePower) at the Ordos palace (then the script hands the Atreides base over: player actors
# change owner, harvesters dock with a refinery of another owner, the Ordos bot builds a high tech factory),
# atreides-06a-win wins Atreides 06a (weakened Ordos bases; two Ordos reinforcement carryalls shot down: their husks' debris).
# <map>-win (harkonnen / ordos 01a / 01b): wind trap, refinery, silo built, the harvest goal reached: the player wins.
# harkonnen-02a-win: a base built by trial (genbase.py), light infantry and trikes, then every 200 ticks all units attack
# the nearest Atreides actor until the Atreides fall.
# harkonnen-02b / ordos-02b / ordos-03b-win (genbase2.py): base by trial, production every 200 ticks, waves of 32 units.
step "40 Ordos / Harkonnen with Lua identical to OpenRA"
if [ -f "$D2K_OUT/ordos-01a/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run40 in ordos-01a:easy:5000 ordos-01b:hard:5100 ordos-02a:hard:6800 ordos-02b:hard:6000 ordos-03a:hard:5600 \
		ordos-03b:hard:8000 ordos-04:hard:9000 ordos-05:hard:8000 ordos-06a:hard:3500 ordos-06b:hard:7600 ordos-06b:easy:6000 \
		harkonnen-01a:hard:4500 harkonnen-01b:hard:4400 harkonnen-02a:hard:4500 harkonnen-02b:hard:3800 harkonnen-03a:hard:4100 \
		harkonnen-05:hard:7400 ordos-07:hard:10000 ordos-07:easy:8000 harkonnen-03b:hard:7000 \
		harkonnen-04:hard:6300 harkonnen-06a:hard:9800 harkonnen-06b:hard:20000 harkonnen-07:hard:9400 harkonnen-08:hard:8500 \
		harkonnen-09b:hard:16000 harkonnen-09a:hard:20000 ordos-08:easy:20000 ordos-09a:easy:10000 ordos-09b:hard:20000 \
		ordos-08-orni:easy:19800 atreides-08-sab:hard:6000 atreides-08-port:hard:2600 \
		harkonnen-08-nuke:hard:12000 atreides-06a-win:easy:1200 \
		harkonnen-01a:win:6000 harkonnen-01b:win:5000 ordos-01a:win:5000 ordos-01b:win:6000 \
		harkonnen-02a:win:10700 harkonnen-02b:win:20510 ordos-02b:win:13110 ordos-03b:win:18310; do
		m40=${run40%%:*}; rest40=${run40#*:}; d40=${rest40%%:*}; n40=${rest40##*:}
		map40=mods/d2k/maps/$m40; [ -d tests/world/maps/$m40 ] && map40=native/tests/world/maps/$m40 # parity fixture maps
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" $map40 \
			native/tests/world/orders-$m40-$d40.txt $n40 $T/m40-cs.trace >$T/m40-cs.log 2>&1 )
		( cd build/linux && timeout 1800 ./openra_native --simworld --lua --pack "$D2K_OUT/$m40/mission.pack" \
			--orders ../../tests/world/orders-$m40-$d40.txt --ticks $n40 --trace $T/m40-n.trace >$T/m40-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m40-cs.trace $T/m40-n.trace 2>&1) \
			&& r="$r$m40-$d40: ok; " || { r="$r$m40-$d40: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m40-cs.trace $T/m40-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no ordos-01a/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Package D (ui chrome): the orders of the UI's hotkeys and production palette against the real OpenRA world: the
# production hold / resume (PauseProduction), cancel (CancelProduction), Stop, Guard, RepairBuilding (orders-02a-ui.txt,
# Atreides 02a WITH Lua, 1800 ticks), and selling (orders-02a-sell, 4500 ticks). Needs $D2K_OUT/02a/mission.pack.
step "41 UI orders (stop, guard, hold, cancel, repair) and selling identical to OpenRA"
if [ -f "$D2K_OUT/02a/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""; c=ok
	# orders-02a-sell: a refinery sold while its harvester unloads (DockHost preventDock / UnreserveAll) and the construction
	# yard (SpawnActorsOnSell: light infantry and engineers from templates the pack exports for it)
	for run41 in orders-02a-ui:1800 orders-02a-sell:4500; do
		o41=${run41%%:*}; n41=${run41##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-02a \
			native/tests/world/$o41.txt $n41 $T/m41-cs.trace >$T/m41-cs.log 2>&1 )
		( cd build/linux && timeout 300 ./openra_native --simworld --lua --pack "$D2K_OUT/02a/mission.pack" \
			--orders ../../tests/world/$o41.txt --ticks $n41 --trace $T/m41-n.trace >$T/m41-n.log 2>&1 )
		cmp41=$(python3 tests/world/compare_world.py $T/m41-cs.trace $T/m41-n.trace 2>&1) && r="$r$o41: $cmp41; " \
			|| { r="$r$o41: $(echo "$cmp41" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m41-cs.trace $T/m41-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 02a/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# WarpOS malloc (platform/wos_malloc.c, from OpenCMR2) over test system calls, at the 68k's
# alignment and at the WarpOS cache line's.
step "21 WarpOS malloc (wos_malloc.c) host test"
m=0
for a in 8 32; do
	g++ -O1 -I. -DAMIGA_MALLOC_HOST_TEST -DAMIGA_MALLOC_ALIGN=${a}u -x c platform/wos_malloc.c \
		-x c++ tests/malloc/malloc_test.cpp -o $T/malloc$a >/dev/null 2>&1 \
		&& $T/malloc$a >/dev/null 2>&1 || m=1
done
[ $m = 0 ] && ok "all checks passed at alignment 8 and 32" || bad

step "22 camera and pointer shape host test"
g++ -O1 -Wall -I. engine/camera.cpp tests/camera/camera_test.cpp -o $T/camtest >/dev/null 2>&1 \
	&& $T/camtest >/dev/null 2>&1 && ok "edge, drag, keys, blocked cursor" || bad

step "23 mission pack sprites == OpenRA's source frames"
if [ -f "$D2K_OUT/mission.pack" ] && [ -f "$D2K_DATA/d2k-support/Content/d2k/v3/DATA.R16" ]; then
	r=$(python3 tests/mission/check_sprites.py "$D2K_OUT/mission.pack" "$D2K_OUT/mission.palette.map" \
		"$D2K_DATA/d2k-support/Content/d2k/v3/DATA.R16" 2>&1) && ok "$r" || bad "$r"
else
	echo "NOT RUN (no mission pack / support dir)"
fi

step "24 embedded Lua 5.1.5 == OpenRA's lua51.so"
r=$(python3 tests/lua/check_lua.py build/linux/openra_native ../bin/lua51.so 2>&1) && ok "$r" || bad "$r"

step "25 audio mixer (OpenCMR2's) host test"
g++ -std=c++11 -O1 -Wall -I. audio/mixer.cpp tests/audio/mixer_test.cpp -o $T/mixtest >/dev/null 2>&1 \
	&& r=$($T/mixtest 2>&1) && ok "$r" || bad "$r"

step "44 music MUS1 / MPL1 + ADPCM stream decoder == OpenRA's AUD loader"
# tests/music/{music.pack,expected.bin}: PackBuilder d2kmusicfixture (synthetic AUDs; the expected PCM is what OpenRA's
# AudLoader decodes). The native Music path (pack, 4 KB blocks, ring) must reproduce it sample for sample; broken packs are rejected.
g++ -std=c++11 -O1 -Wall -I. audio/music.cpp audio/mixer.cpp engine/pack.cpp engine/log.cpp tests/audio/music_test.cpp -o $T/musictest >/dev/null 2>&1 \
	&& r=$($T/musictest tests/music $T 2>&1) && ok "$r" || bad "$r"

# Atreides campaign wins (controllers/atreides/genbase.py + a<map>.py generate the orders; easy difficulty, the lobby
# line is in each file): the C# WorldHarness and the native world are identical to the tick shown and C# records
# "W Atreides Won". <mission>:<ticks>; the pack of mission M is $D2K_OUT/M/mission.pack.
step "42 Atreides campaign wins identical to OpenRA, C# says Won"
if [ -f "$D2K_OUT/01b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""; c=ok
	for runA in 01b:4100 04:21900 06a:44900 06b:600 07:600 08:600 09a:600 09b:600; do
		mA=${runA%%:*}; nA=${runA##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/atreides-$mA \
			native/tests/world/orders-atreides-$mA-win.txt $nA $T/atreides-cs.trace >$T/atreides-cs.log 2>&1 )
		( cd build/linux && timeout 1800 ./openra_native --simworld --lua --pack "$D2K_OUT/$mA/mission.pack" \
			--orders ../../tests/world/orders-atreides-$mA-win.txt --ticks $nA --trace $T/atreides-n.trace >$T/atreides-n.log 2>&1 )
		if cmp=$(python3 tests/world/compare_world.py $T/atreides-cs.trace $T/atreides-n.trace 2>&1) \
			&& grep -aq "^W Atreides Won" $T/atreides-cs.trace; then r="$r$mA: won, identical; "
		else r="$r$mA: $(echo "$cmp" | head -3 | tr '\n' ' ') (no win or diverged)"; c=FAIL; break; fi
	done
	rm -f $T/atreides-cs.trace $T/atreides-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 01b/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# Harkonnen campaign wins (controllers/harkonnen/ctl.py / ictl.py + <map>.py generate the orders; easy difficulty, the lobby line
# is in each file): the C# WorldHarness and the native world are identical to the tick shown and C# records "W Harkonnen Won".
# <mission>:<ticks>; the pack of mission M is $D2K_OUT/harkonnen-M/mission.pack.
step "43 Harkonnen campaign wins identical to OpenRA, C# says Won"
if [ -f "$D2K_OUT/harkonnen-03a/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""; c=ok
	for runH in 03a:10900 03b:16000 06b:9000 06a:18100 04:48800 05:44000 07:700 08:200 09a:200 09b:200; do
		mH=${runH%%:*}; nH=${runH##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/harkonnen-$mH \
			native/tests/world/orders-harkonnen-$mH-win.txt $nH $T/harkonnen-cs.trace >$T/harkonnen-cs.log 2>&1 )
		( cd build/linux && timeout 3600 ./openra_native --simworld --lua --pack "$D2K_OUT/harkonnen-$mH/mission.pack" \
			--orders ../../tests/world/orders-harkonnen-$mH-win.txt --ticks $nH --trace $T/harkonnen-n.trace >$T/harkonnen-n.log 2>&1 )
		if cmp=$(python3 tests/world/compare_world.py $T/harkonnen-cs.trace $T/harkonnen-n.trace 2>&1) \
			&& grep -aq "^W Harkonnen Won" $T/harkonnen-cs.trace; then r="$r$mH: won, identical; "
		else r="$r$mH: $(echo "$cmp" | head -3 | tr '\n' ' ') (no win or diverged)"; c=FAIL; break; fi
	done
	rm -f $T/harkonnen-cs.trace $T/harkonnen-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no harkonnen-03a/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

if [ "$CSHARP" = "--csharp" ]; then
	step "20 C# NUnit baseline"
	# A user-local SDK 10 where the system one is too old.
	[ -d "$HOME/.dotnet10" ] && export DOTNET_ROOT="$HOME/.dotnet10" PATH="$HOME/.dotnet10:$PATH"
	out=$(DOTNET_CLI_UI_LANGUAGE=en dotnet test ../OpenRA.Test/OpenRA.Test.csproj 2>&1 | grep -E 'Passed!|Failed!')
	echo "$out" | grep -q 'Failed:     0, Passed:   509' && ok "$out" || bad "$out"
fi

# Ordos campaign wins (controllers/ctl.py + ordos-<map>.py, verified by controllers/verify.sh): native --simworld --lua vs the
# C# WorldHarness, each order file played to the tick after the win (compare_world: every tick identical; the C# trace holds
# "W Ordos Won" from the win tick on). The last tick count is the win tick plus a margin.
step "45 Ordos campaign wins identical to OpenRA, C# says Won"
if [ -f "$D2K_OUT/ordos-02a/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""
	for run45 in ordos-02a:9280 ordos-03a:14000 ordos-04:33480 ordos-05:40040 ordos-06a:35680 ordos-06b:330 ordos-07:330 ordos-08:330 ordos-09a:330 ordos-09b:330; do
		m45=${run45%%:*}; n45=${run45##*:}
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/$m45 \
			native/tests/world/orders-$m45-win.txt $n45 $T/m45-cs.trace >$T/m45-cs.log 2>&1 )
		( cd build/linux && timeout 3600 ./openra_native --simworld --lua --pack "$D2K_OUT/$m45/mission.pack" \
			--orders ../../tests/world/orders-$m45-win.txt --ticks $n45 --trace $T/m45-n.trace >$T/m45-n.log 2>&1 )
		c=$(python3 tests/world/compare_world.py $T/m45-cs.trace $T/m45-n.trace 2>&1) && grep -q "^W Ordos Won" $T/m45-cs.trace \
			&& r="$r$m45: ok; " || { r="$r$m45: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m45-cs.trace $T/m45-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no ordos-02a/mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi

# DeveloperMode (engine/devmode.cpp; PORTING-WARPOS.md section 10): the campaign rules enable OpenRA's developer mode, its orders
# (DevGiveCash, DevFastBuild, DevEnableTech, DevBuildAnywhere, DevUnlimitedPower, DevFastCharge, DevGiveExploration /
# DevResetExploration, DevKill / DevDispose / DevHeal) are played in the C# harness and the native world: every tick identical.
# native/tests/world/devmode.sh = csref.sh + the native run + compare_world for one order file.
step "46 DeveloperMode orders identical to OpenRA"
if [ -f "$D2K_OUT/02a/mission.pack" ] && [ -f "$D2K_OUT/harkonnen-08-nuke/mission.pack" ] && [ -f "$D2K_OUT/atreides-08-port/mission.pack" ] && [ -f "$D2K_OUT/09b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""; c=ok
	for run46 in atreides-02a:02a:dev-cash:600 atreides-02a:02a:dev-build:800 atreides-02a:02a:dev-power:2200 atreides-02a:02a:dev-kill:900 \
		atreides-02a:02a:dev-explore:900 harkonnen-08-nuke:harkonnen-08-nuke:dev-charge:700 atreides-08-port:atreides-08-port:dev-charge-fremen:400 \
		atreides-09b:09b:dev-kill-carried:420; do
		IFS=: read -r map46 pk46 o46 n46 <<EOF46
$run46
EOF46
		c=$(D2K_DATA="$D2K_DATA" tests/world/devmode.sh $map46 "$D2K_OUT/$pk46/mission.pack" native/tests/world/orders-$o46.txt $n46 2>&1) \
			&& r="$r$o46: ok; " || { r="$r$o46: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 02a / harkonnen-08-nuke / atreides-08-port mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi
# ---- simgaps (gate 47): the PowerDown order (ToggleConditionOnOrder: power, vision, the turret's paused attack), unit stances
# (AutoTarget SetUnitStance, the cancelling of non-forced targets by a more restrictive stance), force fire on terrain
# (AttackBase "ForceAttack" on Target.FromCell) and an Attack order on an air actor no weapon fits, all WITH Lua, each against
# the C# WorldHarness (csref.sh). <map>:<pack dir>:<orders>:<ticks>; the pack of atreides-N is $D2K_OUT/N/mission.pack.
step "47 power down / stances / force-fire ground / air attack identical to OpenRA"
if [ -f "$D2K_OUT/harkonnen-06b/mission.pack" ] && [ -f "$D2K_OUT/07/mission.pack" ] && [ -f "$D2K_OUT/harkonnen-04/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""; c=ok
	for run47 in harkonnen-06b:harkonnen-06b:orders-simgaps-powerdown:2000 harkonnen-06b:harkonnen-06b:orders-simgaps-stance:1800 \
		harkonnen-06b:harkonnen-06b:orders-simgaps-stance-cancel:1200 harkonnen-06b:harkonnen-06b:orders-simgaps-stance-turret:1200 \
		atreides-07:07:orders-simgaps-ground:1500 harkonnen-04:harkonnen-04:orders-simgaps-attackair:400; do
		IFS=: read m47 p47 o47 n47 <<EOF47
$run47
EOF47
		( cd .. && native/tests/world/csref.sh "$D2K_DATA/d2k-support" mods/d2k/maps/$m47 \
			native/tests/world/$o47.txt $n47 $T/m47-cs.trace >$T/m47-cs.log 2>&1 )
		( cd build/linux && timeout 600 ./openra_native --simworld --lua --pack "$D2K_OUT/$p47/mission.pack" \
			--orders ../../tests/world/$o47.txt --ticks $n47 --trace $T/m47-n.trace >$T/m47-n.log 2>&1 )
		c47=$(python3 tests/world/compare_world.py $T/m47-cs.trace $T/m47-n.trace 2>&1) \
			&& r="$r$o47: ok; " || { r="$r$o47: $(echo "$c47" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	rm -f $T/m47-cs.trace $T/m47-n.trace
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no harkonnen-06b / 07 / harkonnen-04 mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi
# ---- end simgaps

# ---- gaps-sim (gate 48): DevVisibility / DevAll (Shroud.Disabled), DevLevelUp / DevPlayerExperience / DevGrowResources, atreides-02b's
# outpostnopower (PowerDown only), frozen actors as order targets (attack, capture), CreateEffectWarhead.IsValidImpact for the impact
# sounds / explosions ("impf." pack entries; the "I" trace lines), each against the C# WorldHarness (csref.sh) with Lua. The packs must
# be built with this PackBuilder (impf., the outpostnopower power byte). <map>:<pack dir>:<orders>:<ticks>
step "48 remaining sim gaps identical to OpenRA"
if [ -f "$D2K_OUT/02a/mission.pack" ] && [ -f "$D2K_OUT/02b/mission.pack" ] && [ -f "$D2K_OUT/05/mission.pack" ] && [ -f "$D2K_OUT/harkonnen-06b/mission.pack" ] && [ -d "$D2K_DATA/d2k-support" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && command -v dotnet >/dev/null; then
	r=""; c=ok
	for run48 in atreides-02a:02a:orders-gaps-visibility:800 atreides-02a:02a:orders-gaps-exp:900 atreides-02b:02b:orders-gaps-nopower:600 \
		atreides-02a:02a:orders-gaps-frozen:1000 atreides-05:05:orders-gaps-frozen-capture:4000 atreides-02a:02a:orders-gaps-impact-02a:900 \
		harkonnen-06b:harkonnen-06b:orders-gaps-impact-edge:600; do
		IFS=: read -r map48 pk48 o48 n48 <<EOF48
$run48
EOF48
		c=$(D2K_DATA="$D2K_DATA" tests/world/devmode.sh $map48 "$D2K_OUT/$pk48/mission.pack" native/tests/world/$o48.txt $n48 2>&1) \
			&& r="$r$o48: ok; " || { r="$r$o48: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no 02a / 02b / 05 / harkonnen-06b mission.pack in $D2K_OUT, support dir or WorldHarness)"
fi
# ---- end gaps-sim

# ---- skirmish (gate 49): a skirmish world, from the lobby's SkirmishSetup (engine/skirmish.h; the "skirmish ..." order file lines),
# played in the C# WorldHarness (HeadlessWorld.CreateSkirmish: OpenRA's own lobby start -- player random, factions, spawn points,
# teams, SpawnStartingUnits classes, crates, worms, explored / fog, tech level, cash, ConquestVictoryConditions) and in the native
# world (SimWorld::SkirmishStart over a PackBuilder d2kskirmish pack), every tick identical; the conquest fixtures end with
# "W Multi0 Won" in the C# trace. Packs: $D2K_SKIRMISH_OUT (default $D2K_DATA/d2k-out-skirmish), built here when missing.
# <orders>:<ticks> (native/tests/world/orders-skirmish-<orders>.txt)
step "49 skirmish world identical to OpenRA"
SK_OUT="${D2K_SKIRMISH_OUT:-$D2K_DATA/d2k-out-skirmish}"
if [ -d "$D2K_DATA/d2k-support" ] && [ -d "$D2K_DATA/d2k-content/base" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && [ -f ../bin/OpenRA.PackBuilder.dll ] && command -v dotnet >/dev/null; then
	mkdir -p "$SK_OUT"
	for mp49 in pasty-mesa mount-idaho the-duell worm-graveyard; do
		if [ ! -f "$SK_OUT/$mp49.pack" ]; then
			mpath=mods/d2k/maps/$mp49; [ -d "../$mpath" ] || mpath=$mpath.oramap
			( cd .. && dotnet bin/OpenRA.PackBuilder.dll d2kskirmish $mpath "$D2K_DATA/d2k-content/base" "$SK_OUT/$mp49.pack" "$D2K_DATA/d2k-support" >/dev/null 2>&1 )
		fi
	done
	r=""; c=ok
	for run49 in 2p-eco:2400 random-1:600 random-2:600 random-3:600 light-atreides-ordos:1500 heavy-atreides-harkonnen:1500 \
		carryall-harkonnen-ordos:1500 light-harkonnen-random:1500 explored-nofog:1500 nofog:1500 explored:1500 tech-low-2500:1500 \
		tech-medium-20000:1500 tech-nopowers-5000:1500 worms-off:1500 worms:11000 mount-idaho:1500 the-duell:1500 worm-graveyard-2p:1500 \
		worm-graveyard-3p:1500 worm-graveyard-4p-teams:1500 worm-graveyard-4p-orders:1500 crates-collect:5000 crates-5:7000 crates-8:7000 win-short:400 \
		win-conquest:500 war:4000; do
		IFS=: read -r o49 n49 <<EOF49
$run49
EOF49
		c=$(D2K_DATA="$D2K_DATA" D2K_SKIRMISH_OUT="$SK_OUT" tests/world/skirmish.sh native/tests/world/orders-skirmish-$o49.txt $n49 2>&1) \
			&& r="$r$o49: ok; " || { r="$r$o49: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
		# the conquest fixtures end in a win in the C# trace (skirmish.sh prints its W lines)
		case $o49 in win-*) echo "$c" | grep -q "W Multi0 Won" || { r="$r$o49: C# did not say Multi0 Won"; c=FAIL; break; } ;; esac
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no d2k-support / d2k-content, WorldHarness or PackBuilder)"
fi
# ---- end skirmish

# ---- ai-economy (gate 50): the skirmish AIs' economy (ModularBot + BaseBuilder / UnitBuilder / McvManager / ResourceMap / Harvester modules,
# bot3@P entries, SimWorld::SkirmishBots) in real skirmish setups against the C# WorldHarness (csref.sh): Omnius / Vidious / Gladius against an
# idle human, AI against AI, worms on, the larger maps, a four-AI game. SquadManager / SupportPower / BuildingRepair are removed from the
# bots (the order files' botoff option: packages B / C), every tick of every actor, resource, cash / power / queue and shroud is compared.
# The skirmish pack of each map is built here (PackBuilder d2kskirmish, ~3 s). <orders suffix>:<ticks>
step "50 skirmish AI economy identical to OpenRA"
if [ -d "$D2K_DATA/d2k-support" ] && [ -d "$D2K_DATA/d2k-content/base" ] && [ -f ../bin/OpenRA.WorldHarness.dll ] && [ -f ../bin/OpenRA.PackBuilder.dll ] && command -v dotnet >/dev/null; then
	r=""; c=ok
	for run50 in omnius-idle:30000 vidious-idle:30000 gladius-idle:30000 omnius-vidious:30000 omnius-worms:30000 the-duell:12000 mount-idaho:12000 worm-graveyard-4p:12000; do
		o50=${run50%%:*}; n50=${run50##*:}
		c=$(SKIRMISH_AI_PACKS=$T/skirmish-ai-packs D2K_DATA="$D2K_DATA" tests/world/skirmish_ai_runner.sh native/tests/world/orders-skirmish-ai-$o50.txt $n50 2>&1) \
			&& r="$r$o50: ok; " || { r="$r$o50: $(echo "$c" | head -3 | tr '\n' ' ')"; c=FAIL; break; }
	done
	[ "$c" != FAIL ] && ok "$r" || bad "$r"
else
	echo "NOT RUN (no support dir / content / PackBuilder / WorldHarness)"
fi
# ---- end ai-economy

# ---- skirmish game (gate 51): the playable skirmish on Linux: art / colours / conquest result / save + load round trip
# (native/tests/skirmish_game/run.sh). Needs the game packs of PackBuilder d2kskirmish with skirmish.palette beside them
# ($D2K_SKIRMISH_GAME_OUT, default $D2K_DATA/d2k-out-skirmish-game: pasty-mesa, worm-graveyard, ui.pack, music.pack).
step "51 skirmish game (art, colours, result, save / load)"
SKG="${D2K_SKIRMISH_GAME_OUT:-$D2K_DATA/d2k-out-skirmish-game}"
if [ -f "$SKG/pasty-mesa.pack" ] && [ -f "$SKG/worm-graveyard.pack" ] && [ -f "$SKG/ui.pack" ] && [ -f build/linux/openra_native ]; then
	c=$(D2K_DATA="$D2K_DATA" D2K_SKIRMISH_GAME_OUT="$SKG" D2K_OUT="${D2K_OUT:-$D2K_DATA/d2k-out}" tests/skirmish_game/run.sh 2>&1) && ok "$(echo "$c" | tail -1)" || bad "$(echo "$c" | grep FAIL | tr '\n' ' ')"
else
	echo "NOT RUN (no skirmish game packs in $SKG)"
fi
# ---- end skirmish game

echo "build stamp: $(git -C .. describe --always --dirty)"
exit $fail
