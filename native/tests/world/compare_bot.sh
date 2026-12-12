#!/bin/bash
# compare_bot.sh CS.trace NATIVE.trace : compare_world.py without the lines no bot package owns yet -- the skirmish world's
# own state: shroud "S" / frozen actors "F" (starting explored area, fog options) and the objectives "W" / "O" (conquest
# victory) -- the skirmish-world agent's phase 1. Every actor, resource, cash / power / queue and random line stays compared.
d=$(mktemp -d "${TMPDIR:-/tmp}/cmpbot.XXXXXX")
grep -a -v '^[SFWO] ' "$1" > $d/a.trace; grep -a -v '^[SFWO] ' "$2" > $d/b.trace
python3 "$(dirname "$0")/compare_world.py" $d/a.trace $d/b.trace
rc=$?
rm -rf $d
exit $rc
