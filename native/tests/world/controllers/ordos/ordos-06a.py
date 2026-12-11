#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
# Ordos 06a: a given base (construction yard, barracks, outpost, starport) beside two big AI bases (Atreides, Harkonnen); the
# Ixian frigates deliver free armies (first at 10 min, then every 4 min); the starport must survive; kill both AIs.
W = [('wind_trap', 3), ('refinery', 1), ('refinery', 2), ('light_factory', 1), ('wind_trap', 4), ('heavy_factory', 1), ('refinery', 3),
     ('wind_trap', 5), ('silo', 2)]
U = [('harvester', 1, 6), ('light_inf', 2, None), ('trooper', 1, None), ('quad', 1, None), ('combat_tank_o', 1, None), ('siege_tank', 1, None)]
UP = [('barracks', 'upgrade.barracks'), ('light_factory', 'upgrade.light'), ('heavy_factory', 'upgrade.heavy')]
ctl.run_mission('ordos-06a', sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-06a.txt', W, U, maxtick=60000,
                header='# Ordos 06a win (controllers/ctl.py): Atreides and Harkonnen destroyed, the starport guarded\n',
                wave=int(os.environ.get('WAVE', '45')), reinforce=int(os.environ.get('REINF', '20')), unit_gate={'refinery': 1}, upgrades=UP,
                late_step=200, status_every=2000, rear_items=('silo',))
