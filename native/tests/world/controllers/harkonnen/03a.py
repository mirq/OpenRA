#!/usr/bin/env python3
"""harkonnen-03a win: kill all Atreides units (harkonnen03a.lua: Atreides.HasNoRequiredUnits)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *

c = Ctl('03a', difficulty='easy', enemies=['Atreides'])
main(c, ['wind_trap', 'refinery', 'barracks', 'wind_trap', 'light_factory'],
     {'light_inf': 10, 'trike': 6, 'quad': 4}, attack_from=5000, tmax=16000, stage=(36, 42), min_army=40)
