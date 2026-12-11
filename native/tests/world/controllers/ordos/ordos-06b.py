#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
# Ordos 06b: as 06a (a small given base, the Ixian frigates deliver armies from minute 10 / 15000 ticks, every 4 minutes); the
# first Harkonnen / Atreides wave (minute 5:15) arrives before them, so the army comes first, the economy small.
if os.environ.get('ECO', '0') == '1':      # economy first (06a's order), the starport tanks when cash allows
    W = [('wind_trap', 3), ('refinery', 1), ('refinery', 2), ('barracks', 1), ('light_factory', 1), ('wind_trap', 4), ('heavy_factory', 1),
         ('refinery', 3), ('wind_trap', 5), ('silo', 2)]
else:
    W = [('wind_trap', 3), ('barracks', 1), ('refinery', 1), ('wind_trap', 4), ('light_factory', 1), ('refinery', 2), ('heavy_factory', 1),
         ('wind_trap', 5), ('refinery', 3), ('silo', 2)]
U = [('harvester', 1, int(os.environ.get('HARV', '4'))), ('trooper', 2, None), ('light_inf', 2, None), ('quad', 1, None),
     ('combat_tank_o', 1, None), ('siege_tank', 1, None)]
UP = [('barracks', 'upgrade.barracks'), ('light_factory', 'upgrade.light'), ('heavy_factory', 'upgrade.heavy')]
ctl.run_mission('ordos-06b', sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-06b.txt', W, U, maxtick=60000,
                header='# Ordos 06b win (controllers/ctl.py): Atreides and Harkonnen destroyed, the starport guarded\n',
                wave=int(os.environ.get('WAVE', '45')), reinforce=int(os.environ.get('REINF', '20')), unit_gate={'barracks': 1}, upgrades=UP,
                late_step=200, starport=('combat_tank_o.starport', 3, 100), guard=('starport',), defend_radius=int(os.environ.get('DEF', '30')), status_every=2000, rear_items=('silo',))
