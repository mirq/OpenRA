#!/bin/sh
# native/tools/emu/emu.sh -- the OpenRA port's emulated WarpOS test rig.
#
# Amiberry (Flatpak) with a CyberStorm PPC board, inside a nested Xephyr X
# server (:7 by default), driven by XTEST (xin.py). Keys and clicks reach only
# the emulator, never the user's desktop. Full description and the reasons
# behind every setting: docs/porting-test-environment.md.
#
#   emu.sh start          Xephyr (if not up) + Amiberry with openra-wos.uae; waits for Workbench
#   emu.sh stop           kill ONLY this rig's Amiberry (+ its Xephyr); never the amiga-mcp one on :0
#   emu.sh restart
#   emu.sh status         what is running
#   emu.sh shot OUT.png   screenshot of the emulated screen (look at it before acting)
#   emu.sh shell          open an AmigaShell (RAmiga+E -> newshell) and cd Dev:OpenRA
#   emu.sh type TEXT      type TEXT + Return into the focused window
#   emu.sh deploy FILE..  copy files into Dev:OpenRA (= $DEV_DIR on the host)
#
# Env: EMU_DISPLAY (:7), EMU_CFG (this dir's openra-wos.uae), DEV_DIR
# (/home/mirek/Amiberry/share/Dev/OpenRA), EMU_BOOT_WAIT (35 s).

DIR=$(cd "$(dirname "$0")" && pwd)
DISP=${EMU_DISPLAY:-:7}
CFG=${EMU_CFG:-$DIR/openra-wos.uae}
DEV_DIR=${DEV_DIR:-/home/mirek/Amiberry/share/Dev/OpenRA}
AMIBERRY=/var/lib/flatpak/exports/bin/com.blitterstudio.amiberry
LOGDIR=${EMU_LOGDIR:-/tmp/openra-emu}
XIN="python3 $DIR/xin.py"
export EMU_DISPLAY="$DISP"
mkdir -p "$LOGDIR"

# PIDs of Amiberry instances started from THIS rig's config (or the older
# civctp2 Xephyr config, which shares the display). The amiga-mcp instance
# (Best_warpos_a4000.uae on :0) is never matched.
rig_pids() {
	for p in $(pgrep -x amiberry); do
		tr '\0' ' ' </proc/$p/cmdline 2>/dev/null | grep -q -e openra-wos.uae -e amiberry-xephyr && echo $p
	done
}

xephyr_up() { DISPLAY=$DISP xdpyinfo >/dev/null 2>&1; }

case "${1:-status}" in
start)
	if [ -n "$(rig_pids)" ]; then echo "emu: already running (pid $(rig_pids | tr '\n' ' '))"; exit 0; fi
	if ! xephyr_up; then
		Xephyr "$DISP" -screen 1100x860 -ac -nolisten tcp >"$LOGDIR/xephyr.log" 2>&1 &
		i=0; while [ $i -lt 20 ] && ! xephyr_up; do sleep 0.5; i=$((i+1)); done
		xephyr_up || { echo "emu: Xephyr $DISP did not come up"; exit 1; }
	fi
	DISPLAY=$DISP nohup "$AMIBERRY" -G --config "$CFG" >"$LOGDIR/amiberry.log" 2>&1 &
	echo "emu: Amiberry starting on $DISP with $CFG; waiting ${EMU_BOOT_WAIT:-35}s for Workbench"
	sleep "${EMU_BOOT_WAIT:-35}"
	[ -n "$(rig_pids)" ] && echo "emu: up (pid $(rig_pids | tr '\n' ' '))" || { echo "emu: Amiberry died, see $LOGDIR/amiberry.log"; exit 1; } ;;
stop)
	for p in $(rig_pids); do kill $p; done
	sleep 2
	pkill -f "^Xephyr $DISP " 2>/dev/null
	echo "emu: stopped" ;;
restart)
	"$0" stop; sleep 2; "$0" start ;;
status)
	xephyr_up && echo "Xephyr $DISP: up" || echo "Xephyr $DISP: down"
	for p in $(pgrep -x amiberry); do printf 'amiberry pid %s: ' $p; tr '\0' ' ' </proc/$p/cmdline | sed 's/.*--config //'; echo; done ;;
shot)
	DISPLAY=$DISP import -window root "${2:-$LOGDIR/shot.png}" && echo "${2:-$LOGDIR/shot.png}" ;;
shell)
	# Click the Workbench backdrop so RAmiga+E goes to Workbench, then open a Shell.
	$XIN move -1500 -1500 sleep 0.3 move 300 600 click; sleep 1
	python3 - <<'PY'
import os, time
from Xlib import X, XK, display
from Xlib.ext import xtest
d = display.Display(os.environ.get('EMU_DISPLAY', ':7'))
m = d.keysym_to_keycode(XK.string_to_keysym('Super_R')); e = d.keysym_to_keycode(XK.string_to_keysym('e'))
for k, t in ((m, 1), (e, 1), (e, 0), (m, 0)):
    xtest.fake_input(d, X.KeyPress if t else X.KeyRelease, k); d.sync(); time.sleep(0.1)
PY
	sleep 2; $XIN type newshell key Return; sleep 3
	$XIN type "cd Dev:OpenRA" key Return; sleep 1 ;;
type)
	shift; $XIN type "$*" key Return ;;
deploy)
	shift; mkdir -p "$DEV_DIR"; cp "$@" "$DEV_DIR"/ && echo "emu: deployed $* -> $DEV_DIR" ;;
*)
	sed -n '2,22p' "$0"; exit 1 ;;
esac
