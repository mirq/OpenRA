#!/bin/sh
# native/tests/run_all_tests.sh [BUNDLE.tar.gz] -- set up a fresh Linux PC and run every gate.
#
#   1. checks the tools (dotnet SDK 10, g++, make, pkg-config + SDL2, python3)
#   2. unpacks the test data bundle into $D2K_DATA (default: the main checkout's gamedata/) (made by make_test_bundle.sh on the dev PC);
#      files that already exist are left alone
#   3. builds OpenRA (make all), the WorldHarness and the PackBuilder
#   4. rebuilds the mission packs of atreides-01a .. 09b and ui.pack into $D2K_OUT (default $D2K_DATA/d2k-out)
#   5. runs native/tests/run_host_tests.sh --csharp and writes the log to ~/openra-gates.log
#
# Gate 3 (WarpOS build) needs the Amiga cross toolchain; without it the gate reports NOT RUN.
# Reports C# baseline / Linux parity separately; WarpOS parity needs the real board (not run here).
# Game data (never in git; /gamedata/ is in .git/info/exclude): the main checkout's gamedata/, shared by worktrees.
D2K_DATA="${D2K_DATA:-$(cd "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}"
export D2K_DATA
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
D2K_OUT="${D2K_OUT:-$D2K_DATA/d2k-out}"
export D2K_OUT
MAPS="01a 01b 02a 02b 03a 03b 04 05 06a 06b 07 08 09a 09b"
die() { echo "run_all_tests: $*" >&2; exit 1; }

# 1. tools
command -v dotnet >/dev/null || die "dotnet SDK 10 missing (https://dotnet.microsoft.com/download)"
dotnet --list-sdks | grep -q '^10\.' || die "dotnet SDK 10.x missing (found: $(dotnet --list-sdks | tr '\n' ' '))"
for t in g++ make pkg-config python3 gzip tar git; do
	command -v $t >/dev/null || die "$t missing"
done
pkg-config --exists sdl2 || die "SDL2 development files missing (Debian/Ubuntu: apt install libsdl2-dev)"

# 2. data
if [ $# -ge 1 ]; then
	[ -f "$1" ] || die "no bundle $1"
	BUNDLE=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
	# files already there are kept; new ones (a newer mission's palette) are added
	( mkdir -p "$D2K_DATA" && cd "$D2K_DATA" && tar xzf "$BUNDLE" --skip-old-files ) || die "cannot unpack $BUNDLE"
fi
for d in "$D2K_DATA/d2k-content/base" "$D2K_DATA/d2k-support/Content" "$D2K_OUT/mission.palette"; do
	[ -e "$d" ] || die "missing $d (unpack the bundle from make_test_bundle.sh)"
done

# 3. builds (Release C# like the dev PC; logs beside the gate log)
cd "$ROOT" || die "no repo"
echo "building OpenRA ..."
make all > "$D2K_DATA/openra-build.log" 2>&1 || die "make all failed, see $D2K_DATA/openra-build.log"
for p in native/tests/world/csharp/WorldHarness.csproj PackBuilder/PackBuilder.csproj; do
	echo "building $p ..."
	dotnet build -c Release "$p" >> "$D2K_DATA/openra-build.log" 2>&1 || die "$p failed, see $D2K_DATA/openra-build.log"
done

# 4. packs
for m in $MAPS; do
	d="$D2K_OUT/$m"
	[ "$m" = 01a ] && d="$D2K_OUT"
	# every mission so far uses the 01a palette: a map without its own palette gets a copy of it
	if [ ! -f "$d/mission.palette" ]; then
		mkdir -p "$d" && cp "$D2K_OUT/mission.palette" "$D2K_OUT/mission.palette.map" "$d/" || die "missing $d/mission.palette"
	fi
	echo "pack atreides-$m ..."
	dotnet bin/OpenRA.PackBuilder.dll d2kmap "mods/d2k/maps/atreides-$m" "$D2K_DATA/d2k-content/base" \
		"$d/mission.pack" "$d/mission.render" mission "$D2K_DATA/d2k-support" > "$d/pack.log" 2>&1 \
		|| die "pack atreides-$m failed, see $d/pack.log"
done
# the Ordos and Harkonnen campaigns: packs under their full map names (the 01a palette, as every mission's)
for m in ordos-01a ordos-01b ordos-02a ordos-02b ordos-03a ordos-03b ordos-04 ordos-05 ordos-06a ordos-06b \
	ordos-07 ordos-08 ordos-09a ordos-09b harkonnen-01a harkonnen-01b harkonnen-02a harkonnen-02b harkonnen-03a harkonnen-03b \
	harkonnen-04 harkonnen-05 harkonnen-06a harkonnen-06b harkonnen-07 harkonnen-08 harkonnen-09a harkonnen-09b; do
	d="$D2K_OUT/$m"
	mkdir -p "$d" && cp "$D2K_OUT/mission.palette" "$D2K_OUT/mission.palette.map" "$d/" || die "missing $D2K_OUT/mission.palette"
	echo "pack $m ..."
	dotnet bin/OpenRA.PackBuilder.dll d2kmap "mods/d2k/maps/$m" "$D2K_DATA/d2k-content/base" \
		"$d/mission.pack" "$d/mission.render" mission "$D2K_DATA/d2k-support" > "$d/pack.log" 2>&1 \
		|| die "pack $m failed, see $d/pack.log"
done
# parity fixture maps (native/tests/world/maps: campaign maps with a test-only change), packs under their names
for f in native/tests/world/maps/*/; do
	m=$(basename "$f"); d="$D2K_OUT/$m"
	mkdir -p "$d" && cp "$D2K_OUT/mission.palette" "$D2K_OUT/mission.palette.map" "$d/" || die "missing $D2K_OUT/mission.palette"
	echo "pack fixture $m ..."
	dotnet bin/OpenRA.PackBuilder.dll d2kmap "$f" "$D2K_DATA/d2k-content/base" \
		"$d/mission.pack" "$d/mission.render" mission "$D2K_DATA/d2k-support" > "$d/pack.log" 2>&1 \
		|| die "pack $m failed, see $d/pack.log"
done
dotnet bin/OpenRA.PackBuilder.dll d2kui "$D2K_OUT/mission.palette" "$D2K_OUT/ui.pack" > "$D2K_OUT/ui.log" 2>&1 \
	|| die "ui.pack failed, see $D2K_OUT/ui.log"

# 5. gates
echo "running the gates (the long world runs take a while) ..."
native/tests/run_host_tests.sh --csharp 2>&1 | tee "$D2K_DATA/openra-gates.log"
echo
echo "summary: $(grep -c PASS "$D2K_DATA/openra-gates.log") PASS, $(grep -c FAIL "$D2K_DATA/openra-gates.log") FAIL, $(grep -c 'NOT RUN' "$D2K_DATA/openra-gates.log") NOT RUN; log $D2K_DATA/openra-gates.log"
! grep -q FAIL "$D2K_DATA/openra-gates.log"
