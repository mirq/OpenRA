#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
B = ['wind_trap', 'refinery', 'barracks', 'wind_trap', 'light_factory', 'refinery', 'wind_trap', 'outpost', 'heavy_factory', 'wind_trap']
U = ['light_inf', 'trooper', 'raider', 'quad', 'combat_tank_o', 'siege_tank']
ctl.run_mission('ordos-03a', B, U, sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-03a.txt', maxtick=24000,
                header='# Ordos 03a win (controllers/ctl.py)\n', wave=16)
