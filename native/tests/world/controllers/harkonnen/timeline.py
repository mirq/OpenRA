#!/usr/bin/env python3
"""timeline.py <map> <enemy,...> <from> <to> <step> -- army vs. nearby enemies over time (orders: /tmp/opencode/harkonnen-ctl/<map><TAG>.orders)."""
import sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *
m = sys.argv[1]; en = sys.argv[2].split(',')
c = Ctl(m, enemies=en)
c.army_types = set(['light_inf', 'trooper', 'trike', 'quad', 'combat_tank_h', 'siege_tank', 'missile_tank', 'devastator', 'sardaukar'])
for l in open(os.path.join(TMP, m + c.tag + '.orders')).read().splitlines():
    if l.startswith('lobby') or l.startswith('#'):
        continue
    t, s = l.split(' ', 1); c.lines.append((int(t), s))
a, b, step = int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
sts, _ = c.run(b + 1, trace_from=a)
for st in sts:
    if (st.tick - a) % step: continue
    arm = c.army(st)
    if not arm: print(st.tick, 'no army'); continue
    xs = sorted(x.x for x in arm); ys = sorted(x.y for x in arm)
    mx, my = xs[len(xs)//2], ys[len(ys)//2]
    near = [f for f in c.foes(st) if (f.x-mx)**2+(f.y-my)**2 < (12*1024)**2 and f.type != 'wall']
    print(st.tick, 'army', len(arm), collections.Counter(x.type for x in arm).most_common(4), 'hp', sum(x.hp for x in arm)//len(arm),
          'at', (mx//1024, my//1024), 'near foes', len(near), collections.Counter(f.type for f in near).most_common(6))
