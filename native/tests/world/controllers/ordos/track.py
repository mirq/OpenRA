#!/usr/bin/env python3
"""track.py MAP ORDERS T1 T2 ... : own units/buildings summary at the given ticks (positions of army, engineers)."""
import sys, os, subprocess, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
m, f = sys.argv[1], sys.argv[2]
me = os.environ.get('ME', 'Ordos')
for n in map(int, sys.argv[3:]):
    subprocess.run([ctl.BIN, '--simworld', '--lua', '--pack', os.path.join(ctl.D2K_OUT, m, 'mission.pack'), '--orders', f, '--ticks', str(n),
                    '--trace-from', str(n - 1), '--trace', '/tmp/opencode/ordos-ctl/tr.trace'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    s = ctl.parse('/tmp/opencode/ordos-ctl/tr.trace')
    own = collections.Counter(a['type'] for a in s.actors.values() if a['owner'] == me)
    print(n, dict(own), 'cash', s.players[me]['cash'], 'pw', s.players[me]['pp'], s.players[me]['pd'])
    mob = [a for a in s.actors.values() if a['owner'] == me and a['type'] not in ('construction_yard',)]
    cl = collections.Counter((a['x'] // 1024 // 6 * 6, a['y'] // 1024 // 6 * 6) for a in mob if a['type'] in ('light_inf', 'trooper', 'raider', 'quad', 'combat_tank_o', 'siege_tank', 'engineer', 'combat_tank_h', 'combat_tank_a', 'missile_tank', 'trike'))
    print('   army cells', sorted(cl.items()))
    en = collections.Counter((a['owner'], a['type']) for a in s.actors.values() if a['owner'] not in ctl.NOT_ENEMY and a['owner'] != me)
    print('   enemies', dict(en) if len(en) < 14 else sum(en.values()))
