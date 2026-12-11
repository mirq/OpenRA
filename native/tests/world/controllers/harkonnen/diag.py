#!/usr/bin/env python3
"""diag.py <map> <enemy,...> <tick>... -- army clusters / enemy actors at those ticks of the last controller run
(/tmp/opencode/harkonnen-ctl/<map>.orders)."""
import sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *
m = sys.argv[1]; en = sys.argv[2].split(',')
c = Ctl(m, enemies=en)
c.army_types = set(['light_inf', 'trooper', 'trike', 'quad', 'combat_tank_h', 'siege_tank', 'missile_tank', 'devastator', 'sardaukar'])
c.lines = []
for l in open(os.path.join(TMP, m + os.environ.get('TAG','') + '.orders')).read().splitlines():
    if l.startswith('lobby') or l.startswith('#'):
        continue
    t, s = l.split(' ', 1); c.lines.append((int(t), s))
for T in map(int, sys.argv[3:]):
    st, _ = c.now(T)
    arm = c.army(st)
    print(T, 'army', len(arm), collections.Counter((a.cx // 6 * 6, a.cy // 6 * 6) for a in arm).most_common(5),
          'avg hp', sum(a.hp for a in arm) // max(1, len(arm)))
    f = [a for a in c.foes(st) if a.type != 'wall']
    print('  foes', collections.Counter(a.type for a in f).most_common(12))
    print('  foe clusters', collections.Counter((a.cx // 6 * 6, a.cy // 6 * 6) for a in f).most_common(6))
    print('  cash', st.cash.get(c.player), 'wins', st.wins)
if os.environ.get('ACT'):
    print(collections.Counter(a.act for a in c.army(st)).most_common(6))
    for a in c.army(st)[:6]: print(a.id, a.type, a.cx, a.cy, a.act)
    ao = [l for l in open(os.path.join(TMP, m + os.environ.get('TAG','') + '.orders')).read().splitlines() if l.startswith(str(T // 200 * 200 - 14 if False else ''))][:0]
