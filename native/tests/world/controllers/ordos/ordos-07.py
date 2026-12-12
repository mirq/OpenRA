#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
# Ordos 07 (also the template of 08 / 09): one construction yard, a small start group; build an economy and a big combined-arms
# army at home, then roll over the AI bases one after the other (the nearest enemy actor to the army's centre first).
MAP = os.environ.get('MAP', 'ordos-07')
W = [('wind_trap', 1), ('refinery', 1), ('barracks', 1), ('wind_trap', 2), ('refinery', 2), ('light_factory', 1), ('wind_trap', 3),
     ('outpost', 1), ('heavy_factory', 1), ('refinery', 3), ('wind_trap', 4), ('wind_trap', 5), ('silo', 2), ('wind_trap', 6)]
U = [('harvester', 1, int(os.environ.get('HARV', '6'))), ('light_inf', 2, None), ('trooper', 2, None), ('quad', 1, None),
     ('combat_tank_o', 1, None), ('siege_tank', 1, None)]
UP = [('barracks', 'upgrade.barracks'), ('light_factory', 'upgrade.light'), ('heavy_factory', 'upgrade.heavy')]
ctl.run_mission(MAP, sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/%s.txt' % MAP, W, U, maxtick=int(os.environ.get('MAXT', '60000')),
                header='# %s win (controllers/ctl.py)\n' % MAP.replace('ordos-', 'Ordos '),
                wave=int(os.environ.get('WAVE', '60')), reinforce=int(os.environ.get('REINF', '25')), unit_gate={'barracks': 1}, upgrades=UP,
                late_step=200, status_every=3000, rear_items=('silo',), lat_step=int(os.environ.get('LAT', '3')), lat_only=os.environ.get('LATONLY', '0') == '1', defend_radius=int(os.environ.get('DEF', '0')))
