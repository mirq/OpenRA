#!/usr/bin/env python3
"""harkonnen-06a win: the only Harkonnen primary objective is "capture-destroy-ordos-starport" (harkonnen06a.lua:
OStarport.IsDead or Owner == Harkonnen). Start: an MCV (deployed first), units; then everything goes for the starport."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *

c = Ctl('06a', difficulty='easy', enemies=['Ordos Main Base', 'Ordos Small Base'])
c.attack_range = 6
c.base_mode = True
c.final_type = 'starport'   # defensive structures near the army first, then the starport


def targets(st):
    if os.environ.get('ONLY'):      # only the starport (units fight what they meet on the way by themselves)
        return [a for a in st.actors.values() if a.type == 'starport' and a.owner.startswith('Ordos')]
    return [f for f in c.foes(st) if f.type != 'wall']


main(c, ['wind_trap', 'refinery', 'barracks', 'upgrade.barracks', 'wind_trap', 'light_factory'],
     {'trooper': 14, 'light_inf': 10, 'trike': 2}, attack_from=6000, tmax=30000, stage=None, min_army=30,
     targets_fn=targets, power_margin=100)
