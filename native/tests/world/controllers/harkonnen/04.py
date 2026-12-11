#!/usr/bin/env python3
"""harkonnen-04 win: destroy the Atreides and the Fremen (harkonnen04.lua: Atreides / Fremen HasNoRequiredUnits)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *

c = Ctl('04', difficulty='easy', enemies=['Atreides', 'Fremen'])
c.attack_range = 6
def targets(st):
    # the Atreides base first (the Fremen sietch area is the stronger place), then the Fremen
    a = [f for f in c.foes(st) if f.owner == 'Atreides' and f.type != 'wall']
    return a or [f for f in c.foes(st) if f.owner == 'Fremen' and f.type != 'wall'] or c.foes(st)


main(c, ['wind_trap', 'refinery', 'barracks', 'wind_trap', 'refinery'],
     {'light_inf': 20, 'trooper': 10}, attack_from=5000, tmax=24000, stage=(50, 52), min_army=60, targets_fn=targets)
