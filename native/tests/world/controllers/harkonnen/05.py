#!/usr/bin/env python3
"""harkonnen-05 win: destroy the Ordos (main + small base) and the Corrino (harkonnen05.lua)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ictl import *

c = ICtl('05', difficulty='easy', enemies=['Ordos Main Base', 'Ordos Small Base', 'Corrino'])
c.attack_range = 6
c.base_mode = True


def targets(st):
    # the small base in the south first (nearest, weakest), then the main base and the Corrino
    a = [f for f in c.foes(st) if f.owner == 'Ordos Small Base' and f.type != 'wall']
    return a or [f for f in c.foes(st) if f.type != 'wall'] or c.foes(st)


main(c, ['wind_trap', 'refinery', 'wind_trap', 'barracks', 'upgrade.barracks', 'refinery', 'light_factory', 'wind_trap', 'heavy_factory', 'wind_trap'],
     {'trooper': 12, 'combat_tank_h': 6, 'light_inf': 6}, attack_from=14000, tmax=40000, stage=(14, 50), min_army=60,
     targets_fn=targets, power_margin=100)
