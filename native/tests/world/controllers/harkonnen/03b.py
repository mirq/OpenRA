#!/usr/bin/env python3
"""harkonnen-03b win: kill all Atreides units (harkonnen03b.lua: Atreides.HasNoRequiredUnits)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *

c = Ctl('03b', difficulty='easy', enemies=['Atreides'])
c.attack_range = 6
main(c, ['wind_trap', 'refinery', 'barracks', 'wind_trap', 'refinery'],
     {'light_inf': 20, 'trooper': 10}, attack_from=5000, tmax=16000, stage=(36, 22), min_army=40)
