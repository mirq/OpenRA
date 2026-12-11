#!/usr/bin/env python3
"""harkonnen-06a win: the only Harkonnen primary objective is "capture-destroy-ordos-starport" (harkonnen06a.lua:
OStarport.IsDead or Owner == Harkonnen). Start: an MCV (moved to a free cell, then deployed); base; 16 troopers +
10 combat tanks (queued every 300 ticks); the army gathers north-west of the Ordos main base at (38,28) -- away from the four
gate turrets at (47..48, 36..42) -- and then every unit attacks the starport at (53,32). Found by trials (06a[o-q])."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *

c = Ctl('06a', difficulty='easy', enemies=['Ordos Main Base', 'Ordos Small Base'])
c.attack_range = 6


def targets(st):
    return [a for a in st.actors.values() if a.type == 'starport' and a.owner.startswith('Ordos')]


main(c, ['wind_trap', 'refinery', 'barracks', 'upgrade.barracks', 'wind_trap', 'refinery', 'light_factory', 'wind_trap',
         'heavy_factory', 'wind_trap'],
     {'trooper': 16, 'combat_tank_h': 10}, attack_from=12000, tmax=34000, step=300, stage=(38, 28), stage_radius=5,
     stage_frac=0.85, min_army=70, targets_fn=targets, power_margin=100)
