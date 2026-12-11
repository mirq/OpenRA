#!/usr/bin/env python3
"""harkonnen-06b win: the only Harkonnen primary objective is "capture-destroy-ordos-starport" (harkonnen06b.lua: OStarport.IsDead
or Owner == Harkonnen). Army: a base, then everything attacks the Ordos starport."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ctl import *

c = Ctl('06b', difficulty='easy', enemies=['Ordos Main Base', 'Ordos Small Base'])
c.attack_range = 6


def targets(st):
    return [a for a in st.actors.values() if a.type == 'starport' and a.owner.startswith('Ordos')]


# found by trials (an early strike before the Ordos waves grow): base, 14 troopers + 10 light infantry + 2 trikes, all go for the
# starport from tick 6000 once 30 units exist
main(c, ['wind_trap', 'refinery', 'barracks', 'upgrade.barracks', 'wind_trap', 'light_factory'],
     {'trooper': 14, 'light_inf': 10, 'trike': 2}, attack_from=6000, tmax=30000, stage=None, min_army=30,
     targets_fn=targets, power_margin=100)
