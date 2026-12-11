#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
V = os.environ.get('VAR', 'a')
W = [('wind_trap', 1), ('refinery', 1), ('barracks', 1), ('wind_trap', 2), ('refinery', 2), ('wind_trap', 3),
     ('light_factory', 1), ('outpost', 1), ('heavy_factory', 1), ('wind_trap', 4), ('refinery', 3)]
U = [('light_inf', 2, None), ('trooper', 1, None), ('quad', 1, None), ('raider', 1, None), ('harvester', 1, 4), ('combat_tank_o', 1, None), ('siege_tank', 1, None), ('engineer', 1, 3)]
UP = [('barracks', 'upgrade.barracks'), ('light_factory', 'upgrade.light'), ('heavy_factory', 'upgrade.heavy')]
# win = capture the Smugglers' outpost (primary objective); the army must not destroy it
ctl.run_mission('ordos-04', sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-04.txt', W, U, maxtick=40000,
                header='# Ordos 04 win (controllers/ctl.py): the Smugglers outpost captured by engineers\n', wave=int(os.environ.get('WAVE', '60')),
                reinforce=int(os.environ.get('REINF', '16')), unit_gate={'barracks': 1}, late_units=('engineer',), upgrades=UP, late_step=200,
                spare=(('Smugglers', 'outpost'),), prefer=('Smugglers',), capture=('Smugglers', 'outpost'), status_every=2000)
