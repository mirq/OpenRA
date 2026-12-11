#!/bin/sh
# native/tests/saveload/run.sh -- save / load round trip on Linux (see README.md). PASS / FAIL per check.
D2K_DATA="${D2K_DATA:-$(cd "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)/.." && pwd)/gamedata}"
HERE=$(cd "$(dirname "$0")" && pwd)
BIN="${BIN:-$HERE/../../build/linux/openra_native}"
OUT="${D2K_OUT:-$D2K_DATA/d2k-out}"
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
W=$(mktemp -d /tmp/opencode/saveload.XXXXXX 2>/dev/null || mktemp -d) || exit 1
trap 'rm -rf "$W"' EXIT
fail=0
ok() { echo "PASS  $1"; }
bad() { echo "FAIL  $1"; fail=1; }

# flat data dir: ui.pack and <map>.pack for the maps the test uses
mkdir "$W/data"
ln -s "$OUT/ui.pack" "$W/data/ui.pack"
for m in harkonnen-01a; do ln -s "$OUT/$m/mission.pack" "$W/data/$m.pack"; done
cd "$W" || exit 1
run() { "$BIN" --data data/ "$@" >/dev/null 2>&1; }
same() { # the shorter trace $1 is a byte-identical prefix of $2 (a paced run ends at a slightly different tick each time)
    n=$(wc -c < "$1")
    [ "$n" -gt 100000 ] && cmp -s -n "$n" "$1" "$2"
}

OPENRA_GAMETRACE=A.trace run --mission harkonnen-01a --ticks 250 --input "$HERE/save1.in"
[ -f saves/harkonnen-01a-01.orsave ] && ok "1 save written" || bad "1 save written"
OPENRA_GAMETRACE=B.trace run --load harkonnen-01a-01 --ticks 100
grep -q "hash ok" openra.log && ok "2 load: hash ok" || bad "2 load: hash ok"
same A.trace B.trace && ok "3 loaded trace == live trace (A is a prefix of B)" || bad "3 loaded trace == live trace"
OPENRA_GAMETRACE=C.trace run --load harkonnen-01a-01 --ticks 160 --input "$HERE/save2.in"
[ -f saves/harkonnen-01a-02.orsave ] && ok "4 second save (after a load) written" || bad "4 second save"
OPENRA_GAMETRACE=D.trace run --load harkonnen-01a-02 --ticks 150
grep -q "hash ok" openra.log && ok "5 second load: hash ok" || bad "5 second load: hash ok"
same C.trace D.trace && ok "6 round trip: trace identical" || bad "6 round trip: trace identical"

cd saves || exit 1
S=harkonnen-01a-02.orsave
sed 's/openra-save 1/openra-save 7/' $S > v7.orsave
sed 's/#! mission harkonnen-01a/#! mission atreides-09b/' $S > nomission.orsave
head -n -1 $S > trunc.orsave
sed 's/^#! hash .*/#! hash deadbeef 12345678/' $S > badhash.orsave
cd ..
for c in "v7:Unsupported save format" "nomission:not found" "trunc:damaged"; do
    n=${c%%:*}; msg=${c#*:}
    run --load saves/$n.orsave --ticks 20
    grep -q "cannot load.*$msg" openra.log && ok "7 $n refused cleanly" || bad "7 $n refused cleanly"
done
run --load saves/badhash.orsave --ticks 20
grep -q "WARNING.*continuing" openra.log && ok "8 hash mismatch warns and continues" || bad "8 hash mismatch"
[ $fail = 0 ] && echo "saveload: all PASS" || echo "saveload: FAILED"
exit $fail
