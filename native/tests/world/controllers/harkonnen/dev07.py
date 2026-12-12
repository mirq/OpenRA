#!/usr/bin/env python3
"""harkonnen-07 win with DeveloperMode: the engineer captures AConYard2 (Atreides small base), everything else the three
enemy players own is DevKilled (every 25 ticks until the Lua declares the win). Never kills the yard."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ictl import *

c = ICtl('07', difficulty='easy', enemies=['Atreides Main Base', 'Atreides Small Base', 'Corrino'])
st = c.run_to(2)
yard = [a for a in st.actors.values() if a.type == 'construction_yard' and a.owner == 'Atreides Small Base'][0]
eng = list(c.mine(st, ('engineer',)))[0]
c.add(3, '#%d Move %d %d' % (eng.id, yard.cx, yard.cy - 2))
sent = False
t = 3
won = None
while t < 6000:
    st = c.run_to(t + 1)
    if st.wins.get('Harkonnen') == 'Won':
        won = st.tick; break
    for f in st.actors.values():
        if f.owner in c.enemies and f.id != yard.id and f.type not in ('waypoint', 'crate'):
            c.add(t + 1, '@Harkonnen DevKill #%d' % f.id)
    e = st.actors.get(eng.id)
    if e and not sent and abs(e.cy - (yard.cy - 2)) <= 1:
        c.add(t + 1, '#%d CaptureActor #%d' % (eng.id, yard.id)); sent = True; print('capture sent at', t)
    if t % 500 < 25: print(t, e and (e.cx, e.cy, e.hp), st.actors[yard.id].owner, st.actors[yard.id].hp)
    t += 25
print('WON at', won, 'yard owner', st.actors[yard.id].owner)
st = c.run_to((won or t) + 100)
c.write(sys.argv[1])
c.close()
