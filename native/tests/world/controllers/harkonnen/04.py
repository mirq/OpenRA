#!/usr/bin/env python3
"""harkonnen-04 win: destroy the Atreides and the Fremen (harkonnen04.lua: Atreides / Fremen HasNoRequiredUnits).
Interactive controller (ictl.py). A patient plan: 2 refineries, barracks + barracks upgrade (troopers), light and heavy
factory; 16 troopers + 8 combat tanks queued every 200 ticks; home defence (the army attack-moves onto enemies near the
base / harvesters) until 120 units exist, then a staged assault at (50,52): the Atreides base first, then the Fremen."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ictl import *

c = ICtl('04', difficulty='easy', enemies=['Atreides', 'Fremen'])
c.attack_range = 6
c.base_mode = True
c.defend_on = True


def targets(st):
    # the Atreides base first (the Fremen sietch area is the stronger place), then the Fremen
    a = [f for f in c.foes(st) if f.owner == 'Atreides' and f.type != 'wall']
    return a or [f for f in c.foes(st) if f.owner == 'Fremen' and f.type != 'wall'] or c.foes(st)


w = main(c, ['wind_trap', 'refinery', 'wind_trap', 'barracks', 'upgrade.barracks', 'refinery', 'light_factory', 'wind_trap',
             'heavy_factory', 'wind_trap', 'wind_trap'],
         {'trooper': 16, 'combat_tank_h': 8}, attack_from=28000, tmax=50000, stage=(50, 52), stage_timeout=8000, min_army=120,
         targets_fn=targets)
c.close()
