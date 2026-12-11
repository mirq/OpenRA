#!/usr/bin/env python3
"""grid.py MAP ORDERS TICK x0 y0 x1 y1 : ASCII picture of the actors (B = building letters, digits = unit counts)."""
import sys, os, subprocess, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
m, f, n, x0, y0, x1, y1 = sys.argv[1], sys.argv[2], int(sys.argv[3]), *map(int, sys.argv[4:8])
subprocess.run([ctl.BIN, '--simworld', '--lua', '--pack', os.path.join(ctl.D2K_OUT, m, 'mission.pack'), '--orders', f, '--ticks', str(n),
                '--trace-from', str(n - 1), '--trace', '/tmp/opencode/ordos-ctl/gr.trace'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
s = ctl.parse('/tmp/opencode/ordos-ctl/gr.trace')
g = {}
for a in s.actors.values():
    c = (a['x'] // 1024, a['y'] // 1024)
    mob = a['type'] in ctl.ARMY_TYPES or a['type'] in ('engineer', 'harvester', 'mcv')
    if a['owner'] in ('Neutral', 'Creeps', 'Everyone') and a['type'] != 'wall':
        continue
    if mob:
        k = g.get(c)
        g[c] = (min(9, (int(k) + 1)) if k and k.isdigit() else 1) if True else 1
        g[c] = str(g[c]) if not isinstance(g[c], str) else g[c]
    else:
        g[c] = '#' if a['type'] == 'wall' else a['type'][0].upper() if a['owner'] == 'Ordos' else a['type'][0].lower()
for y in range(y0, y1 + 1):
    print('%3d ' % y + ''.join(g.get((x, y), '.') for x in range(x0, x1 + 1)))
print('    ' + ''.join(str(x % 10) for x in range(x0, x1 + 1)))
