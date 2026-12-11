#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
# Ordos 05: no base. The start group kills the Atreides small base 3 (starport) and the engineers capture the starport; the
# frigate then delivers an mcv; the base is built and 12500 spice (easy) stored: refineries + silos, no spending.
V = os.environ.get('VAR', 'inf')
if V == 'inf':   # infantry defence only
    W = [('wind_trap', 1), ('refinery', 1), ('barracks', 1), ('wind_trap', 2), ('refinery', 2), ('wind_trap', 3), ('refinery', 3),
         ('wind_trap', 4), ('refinery', int(os.environ.get('REFS', '3'))), ('silo', 2), ('silo', 4), ('silo', 6), ('wind_trap', 5), ('silo', 8)]
    U = [('harvester', 1, int(os.environ.get('HARV', '6'))), ('trooper', 2, int(os.environ.get('TROOP', '45'))), ('light_inf', 2, 10)]
    UP = [('barracks', 'upgrade.barracks')]
ctl.run_mission('ordos-05', sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-05.txt', W, U, maxtick=60000,
                header='# Ordos 05 win (controllers/ctl.py): starport captured, 12500 spice stored\n', wave=6, reinforce=100, unit_gate={'refinery': 2},
                prefer=('AtreidesSmallBase3',), spare=(('AtreidesSmallBase3', 'starport'),), capture=('AtreidesSmallBase3', 'starport'),
                hold_when=lambda cnt, st: any(a['owner'] == 'Ordos' and a['type'] == 'starport' for a in st.actors.values()),
                upgrades=UP, rear_items=('silo', 'refinery'), stop_units_res=int(os.environ.get('STOPRES', '10000')), clear_radius=10, status_every=2000)
