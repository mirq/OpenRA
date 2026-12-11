#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
W = [('wind_trap', 1), ('refinery', 1), ('barracks', 1), ('wind_trap', 2), ('light_factory', 1), ('refinery', 2), ('wind_trap', 3)]
U = [('light_inf', 2, None), ('trooper', 2, None), ('raider', 2, None), ('quad', 2, None)]
ctl.run_mission('ordos-02a', sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-02a.txt', W, U, maxtick=16000,
                header='# Ordos 02a win (controllers/ctl.py)\n', wave=10, reinforce=10, unit_gate={'refinery': 2, 'light_factory': 1})
