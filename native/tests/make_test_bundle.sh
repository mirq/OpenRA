#!/bin/sh
# native/tests/make_test_bundle.sh [OUT.tar.gz] -- pack the local test data another PC needs.
#
# The real Dune 2000 content is never in the repository. This bundles, from $D2K_DATA (the main checkout's gamedata/):
#   d2k-content/   the original game files (PackBuilder input)
#   d2k-support/   OpenRA's support directory with the installed d2k content (WorldHarness input)
#   d2k-out/       only what cannot be rebuilt from the two above: the per-map palettes
#                  (mission.palette, mission.palette.map), ui.pack and the fixed old-gate packs with their
#                  C# renders (a01a, spr, scene). Mission packs are rebuilt by run_all_tests.sh.
# The result contains copyrighted game data: copy it privately (scp / USB), never commit or publish it.
# Game data (never in git; /gamedata/ is in .git/info/exclude): the main checkout's gamedata/, shared by worktrees.
D2K_DATA="${D2K_DATA:-$(cd "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}"
export D2K_DATA
set -eu
OUT="${1:-$D2K_DATA/openra-amiga-testdata.tar.gz}"
mkdir -p "$D2K_DATA" && cd "$D2K_DATA"
for d in d2k-content d2k-support d2k-out; do
	[ -d "$d" ] || { echo "missing $D2K_DATA/$d" >&2; exit 1; }
done
LIST=$(mktemp)
trap 'rm -f "$LIST"' EXIT
echo d2k-content >> "$LIST"
echo d2k-support >> "$LIST"
find d2k-out -name 'mission.palette' -o -name 'mission.palette.map' >> "$LIST"
for f in ui.pack a01a.pack a01a.render spr.pack spr.render scene.pack scene.render \
	scene.palette scene.palette.map; do
	[ -f "d2k-out/$f" ] && echo "d2k-out/$f" >> "$LIST"
done
tar czf "$OUT" -T "$LIST"
echo "wrote $OUT ($(du -h "$OUT" | cut -f1)); copy it to the other PC and run:"
echo "  native/tests/run_all_tests.sh $(basename "$OUT")"
