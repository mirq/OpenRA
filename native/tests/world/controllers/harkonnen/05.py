#!/usr/bin/env python3
"""harkonnen-05 win: destroy the Ordos (main + small base) and the Corrino (harkonnen05.lua). Same patient plan as 04.py (the base is
cramped: the heavy factory goes second, no light factory), staged at (14,58) in front of the small base, then the main base and the Corrino."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ictl import *

c = ICtl('05', difficulty='easy', enemies=['Ordos Main Base', 'Ordos Small Base', 'Corrino'])
c.attack_range = 6
c.base_mode = True
c.defend_on = True


def targets(st):
    # the small base in the south first (nearest, weakest), then the main base and the Corrino
    a = [f for f in c.foes(st) if f.owner == 'Ordos Small Base' and f.type != 'wall']
    return a or [f for f in c.foes(st) if f.type != 'wall'] or c.foes(st)


w = main(c, ['wind_trap', 'refinery', 'heavy_factory', 'wind_trap', 'barracks', 'upgrade.barracks', 'refinery', 'wind_trap', 'wind_trap'],
         {'trooper': 16, 'combat_tank_h': 8}, attack_from=28000, tmax=60000, stage=(14, 58), stage_timeout=8000, min_army=120,
         targets_fn=targets)
c.close()
