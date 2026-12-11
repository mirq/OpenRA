#!/usr/bin/env python3
"""nearby.py <map> <type> [radius] -- the enemy actors around the first actor of that type at tick 2."""
import sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *
c = Ctl(sys.argv[1], enemies=[])
st, _ = c.now(2)
r = int(sys.argv[3]) if len(sys.argv) > 3 else 10
tg = [a for a in st.actors.values() if a.type == sys.argv[2]]
print('targets', [(a.id, a.owner, a.cx, a.cy, a.hp) for a in tg])
t = tg[0]
near = [a for a in st.actors.values() if max(abs(a.cx - t.cx), abs(a.cy - t.cy)) <= r and a.owner not in ('Neutral', 'Creeps')]
print(collections.Counter((a.owner, a.type) for a in near))
me = [a for a in st.actors.values() if a.owner == 'Harkonnen']
print('me', [(a.type, a.cx, a.cy) for a in me][:6])
