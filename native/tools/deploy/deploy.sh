#!/bin/sh
# deploy/deploy.sh -- board deploy per porting manual §Testing:
#   Break the running copy, copy the new binary over the network, check the
#   copy with a CRC, set environment switches with SetEnv, delete the old
#   log, start the program with Run.
#
# ⛔ Requires the board's network path, which does not exist yet (plan §9
# open question: board details). Set WOS_BOARD_HOST (ssh-reachable host) and
# WOS_BOARD_PATH (AmigaDOS drawer, e.g. Work:OpenRA) before use; the script
# refuses to guess. WOS_BOARD_SHELL (optional) names the remote shell command
# if ssh alone is not the transport.

set -e

EXE="${1:?usage: deploy.sh <warpos-binary>}"
: "${WOS_BOARD_HOST:?Set WOS_BOARD_HOST to the board's network address}"
: "${WOS_BOARD_PATH:?Set WOS_BOARD_PATH to the target drawer (AmigaDOS path)}"

REMOTE_EXE="$WOS_BOARD_PATH/openra_native"
CRC_LOCAL=$(cksum "$EXE" | cut -d' ' -f1)

echo "deploy: stop any running copy"
ssh "$WOS_BOARD_HOST" "break >NIL: TASKNAME openra_native" 2>/dev/null || true

echo "deploy: copy $EXE -> $WOS_BOARD_HOST:$REMOTE_EXE"
scp "$EXE" "$WOS_BOARD_HOST:$REMOTE_EXE"

echo "deploy: CRC check"
CRC_REMOTE=$(ssh "$WOS_BOARD_HOST" "crc $REMOTE_EXE" | awk '{print $1}')
if [ "$CRC_LOCAL" != "$CRC_REMOTE" ]; then
    echo "deploy: FAILED -- CRC mismatch (local $CRC_LOCAL, remote $CRC_REMOTE)"
    exit 1
fi
echo "deploy: CRC ok ($CRC_LOCAL)"

echo "deploy: clear old log, set switches, run"
# Manual: logs live beside the program; OPENRA_AUTO=<n> runs unattended
# (exit after n frames) so measurements need nobody at the keyboard.
ssh "$WOS_BOARD_HOST" "
    delete >NIL: $WOS_BOARD_PATH/openra.log force
    if \"\$openraframes\" ne \"\" ; SetEnv openra_frames \$openraframes ; endif
    Run >NIL: $WOS_BOARD_PATH/openra_native
"
echo "deploy: started; read the log later with:"
echo "  ssh $WOS_BOARD_HOST type $WOS_BOARD_PATH/openra.log"
