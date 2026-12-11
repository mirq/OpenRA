#!/usr/bin/env python3
"""harkonnen-08 win: the only primary objective is destroy-ordos (harkonnen08.lua: Ordos.HasNoRequiredUnits); the Atreides and
the mercenaries are secondary. MCV start (moved to a free cell, deployed), the patient plan of 04.py/05.py, staged south of the
Ordos base at (66,62)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ictl import *

c = ICtl('08', difficulty='easy', enemies=['Ordos', 'Ordos Aligned Atreides', 'Ordos Aligned Mercenaries'])
c.attack_range = 6
c.base_mode = True
c.defend_on = True


def targets(st):
    return [f for f in c.foes(st) if f.owner == 'Ordos' and f.type != 'wall'] or [f for f in c.foes(st) if f.owner == 'Ordos']


w = main(c, ['wind_trap', 'refinery', 'heavy_factory', 'wind_trap', 'barracks', 'upgrade.barracks', 'refinery', 'wind_trap', 'wind_trap'],
         {'trooper': 16, 'combat_tank_h': 8}, attack_from=28000, tmax=60000, stage=(66, 62), stage_timeout=8000, min_army=120,
         targets_fn=targets)
c.close()
