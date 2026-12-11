#!/usr/bin/env python3
"""harkonnen-07 win: primary objectives: capture the Atreides small base's construction yard (AConYard2, by the starting
engineer), destroy the Atreides (main + small base) and the Corrino (harkonnen07.lua). Start: no base, a small army and an
engineer. The army attack-moves onto the yard, the engineer captures it, then the patient plan of 04.py/05.py from there."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ictl import *

c = ICtl('07', difficulty='easy', enemies=['Atreides Main Base', 'Atreides Small Base', 'Corrino'])
c.attack_range = 6
c.base_mode = True
c.defend_on = True
c.army_types = set(['light_inf', 'trooper', 'trike', 'quad', 'combat_tank_h', 'siege_tank', 'missile_tank', 'devastator'])
cfg = eval(os.environ.get('CFG', '{}'))

st = c.run_to(500)
yard = [a for a in st.actors.values() if a.type == 'construction_yard' and a.owner == 'Atreides Small Base'][0]
eng = [a for a in c.mine(st, ('engineer',))][0]
for a in c.mine(st, c.army_types):
    c.add(500, '#%d AttackMove %d %d' % (a.id, yard.cx, yard.cy - 2))
t = 600
while True:
    st = c.run_to(t)
    left = [f for f in st.actors.values() if f.owner == 'Atreides Small Base' and f.type in ('light_inf', 'trooper', 'quad', 'trike', 'combat_tank_a')
            and max(abs(f.cx - yard.cx), abs(f.cy - yard.cy)) <= 10]
    if not left or t > 6000:
        break
    t += 100
c.add(t, '#%d CaptureActor #%d' % (eng.id, yard.id))
while t < 9000:
    t += 50
    st = c.run_to(t)
    if st.actors[yard.id].owner == 'Harkonnen':
        break
print('  yard captured: owner', st.actors[yard.id].owner, 'at', t)


def targets(st):
    a = [f for f in c.foes(st) if f.owner == 'Atreides Small Base' and f.type != 'wall']
    if a:
        return a
    m = [f for f in c.foes(st) if f.owner == 'Atreides Main Base' and f.type != 'wall']
    return m or [f for f in c.foes(st) if f.type != 'wall'] or c.foes(st)


w = main(c, ['wind_trap', 'refinery', 'heavy_factory', 'wind_trap', 'barracks', 'upgrade.barracks', 'refinery', 'wind_trap', 'wind_trap'],
         {'trooper': 16, 'combat_tank_h': 8}, attack_from=28000, tmax=70000, stage=(50, 36), stage_timeout=8000, min_army=120,
         targets_fn=targets)
c.close()
