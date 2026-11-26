#!/bin/sh
# native/tools/emu/wos_parity.sh -- the M1 RNG parity gate on the emulated
# WarpOS PPC, unattended: build -> deploy -> run in Amiberry -> compare with
# the pinned C# expected trace -> PASS/FAIL report.
#
#   native/tools/emu/wos_parity.sh [--no-build] [--keep-emu]
#
# Starts the rig (emu.sh start) if it is not up. The run itself is an
# AmigaDOS script written on the host into Dev:OpenRA and started with
# `execute` from an AmigaShell; it writes done.flag when finished, which this
# script polls for through the Dev: bind (no stdout scraping: newlib stdout on
# WarpOS is not reliably on the console).
#
# Result wording follows PORTING-TESTS.md: an emulated pass is evidence,
# NOT a board sign-off.

set -u
DIR=$(cd "$(dirname "$0")" && pwd)
NATIVE=$(cd "$DIR/../.." && pwd)
DEV_DIR=${DEV_DIR:-/home/mirek/Amiberry/share/Dev/OpenRA}
EXPECTED=$NATIVE/tests/traces/expected/mt_seed42_1000.bin
TIMEOUT=${WOS_TIMEOUT:-120}
BUILD=1
for a in "$@"; do [ "$a" = "--no-build" ] && BUILD=0; done

if [ $BUILD -eq 1 ]; then
	make -C "$NATIVE" -f Makefile.wos >/tmp/openra-emu-build.log 2>&1 || { echo "FAIL: WarpOS build (see /tmp/openra-emu-build.log)"; exit 1; }
fi
EXE=$NATIVE/build/wos/openra_native
[ -f "$EXE" ] || { echo "FAIL: $EXE missing"; exit 1; }

"$DIR/emu.sh" start || exit 1

mkdir -p "$DEV_DIR"
rm -f "$DEV_DIR/t_wos.bin" "$DEV_DIR/done.flag" "$DEV_DIR/openra.log"
cp "$EXE" "$DEV_DIR/openra_native"
# CR-free AmigaDOS script. `echo >file text` is AmigaDOS redirection syntax.
cat >"$DEV_DIR/run_parity.scr" <<'EOF'
cd Dev:OpenRA
openra_native --sim 1000 --seed 42 --trace t_wos.bin
echo >done.flag finished
EOF

"$DIR/emu.sh" shell
"$DIR/emu.sh" type "execute Dev:OpenRA/run_parity.scr"

i=0
while [ ! -f "$DEV_DIR/done.flag" ] && [ $i -lt "$TIMEOUT" ]; do sleep 1; i=$((i+1)); done
"$DIR/emu.sh" shot /tmp/openra-emu/parity.png >/dev/null

STAMP=$(git -C "$NATIVE/.." describe --always --dirty 2>/dev/null)
echo "fixture:      mt_seed42_1000 (sha256: $(sha256sum "$EXPECTED" | cut -c1-16)...)"
echo "build stamp:  wos $STAMP"
if [ ! -f "$DEV_DIR/done.flag" ]; then
	echo "results:      wos-emulated FAIL (no done.flag after ${TIMEOUT}s; screenshot /tmp/openra-emu/parity.png)"
	exit 1
fi
if cmp -s "$DEV_DIR/t_wos.bin" "$EXPECTED"; then
	echo "results:      wos-emulated PASS (byte-identical to C# expected) · board NOT RUN"
	echo "log:"; sed 's/^/  /' "$DEV_DIR/openra.log"
	exit 0
fi
echo "results:      wos-emulated FAIL"
python3 "$NATIVE/tests/traces/compare_traces.py" "$EXPECTED" "$DEV_DIR/t_wos.bin"
exit 1
