#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
W = [('wind_trap', 1), ('refinery', 1), ('barracks', 1), ('wind_trap', 2), ('light_factory', 1), ('refinery', 2), ('wind_trap', 3),
     ('outpost', 1), ('heavy_factory', 1), ('wind_trap', 4)]
U = [('light_inf', 2, None), ('trooper', 2, None), ('raider', 2, None), ('quad', 2, None), ('combat_tank_o', 2, None), ('siege_tank', 2, None)]
UP = [('barracks', 'upgrade.barracks'), ('light_factory', 'upgrade.light'), ('heavy_factory', 'upgrade.heavy')]
ctl.run_mission('ordos-03a', sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-03a.txt', W, U, maxtick=24000,
                header='# Ordos 03a win (controllers/ctl.py)\n', wave=int(os.environ.get('WAVE', '16')), reinforce=16,
                unit_gate={'refinery': 2, 'light_factory': 1}, upgrades=UP, status_every=2000)
