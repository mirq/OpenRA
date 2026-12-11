#!/usr/bin/env python3
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
B = ['wind_trap', 'refinery', 'barracks', 'wind_trap', 'light_factory', 'refinery', 'wind_trap']
U = ['light_inf', 'trooper', 'raider', 'quad']
ctl.run_mission('ordos-02a', B, U, sys.argv[1] if len(sys.argv) > 1 else '/tmp/opencode/ordos-02a.txt', maxtick=16000,
                header='# Ordos 02a win (controllers/ctl.py)\n', wave=10)
