#!/usr/bin/env python3
"""summ.py MAP ORDERS TICKS: runs the native world and prints a summary of the last tick."""
import sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl, subprocess
m, f, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
tr = '/tmp/opencode/ordos-ctl/summ.trace'
subprocess.run([ctl.BIN, '--simworld', '--lua', '--pack', os.path.join(ctl.D2K_OUT, m, 'mission.pack'), '--orders', f,
                '--ticks', str(n), '--trace-from', str(n - 1), '--trace', tr], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
st = ctl.parse(tr)
by = collections.defaultdict(collections.Counter)
for a in st.actors.values():
    if a['owner'] not in ctl.NOT_ENEMY:
        by[a['owner']][a['type']] += 1
for o, c in by.items():
    print(o, dict(c))
print(st.players)
print(st.won)
print([q for q in st.queues if q['owner'] == 'Ordos'][:6])
