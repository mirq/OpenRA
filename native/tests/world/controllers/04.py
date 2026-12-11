#!/usr/bin/env python3
"""harkonnen-04 win: destroy the Atreides and the Fremen (harkonnen04.lua: Atreides / Fremen HasNoRequiredUnits)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *

c = Ctl('04', difficulty='easy', enemies=['Atreides', 'Fremen'])
c.attack_range = 6
main(c, ['wind_trap', 'refinery', 'barracks', 'wind_trap', 'refinery'],
     {'light_inf': 20, 'trooper': 10}, attack_from=5000, tmax=24000, stage=(50, 52), min_army=60)
