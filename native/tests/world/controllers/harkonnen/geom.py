#!/usr/bin/env python3
"""geom.py <map> <enemy player,...> -- where the player's and the enemies' actors are at tick 0 (helps picking a staging cell)."""
import sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *
m = sys.argv[1]; en = sys.argv[2].split(',')
c = Ctl(m, enemies=en)
st, _ = c.now(2)
me = c.mine(st)
def cen(l): return (sum(a.cx for a in l) // max(1, len(l)), sum(a.cy for a in l) // max(1, len(l)))
print('me', cen(me), collections.Counter(a.type for a in me))
for e in en:
    l = [a for a in st.actors.values() if a.owner == e and a.type not in ('wall', 'waypoint')]
    xs = [a.cx for a in l]; ys = [a.cy for a in l]
    print(e, cen(l), 'bbox', (min(xs), min(ys), max(xs), max(ys)) if l else None, len(l))
