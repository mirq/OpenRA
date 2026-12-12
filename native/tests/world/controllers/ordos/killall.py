#!/usr/bin/env python3
"""killall.py MAP OUT [first-tick] [phase;phase;...]  (a phase = comma-separated players; one phase per 10 ticks): DeveloperMode win for 'destroy every enemy' missions.
At first-tick (default 200) every actor of the enemy players is killed with DevKill #id (all in one tick), and the check
repeats every 5 ticks (units finished in the meantime, reinforcements) until the trace says 'W Ordos Won'.
Only the native world is consulted for ids; C# (verify.sh) decides whether it is a win."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl
mapname, out = sys.argv[1], sys.argv[2]
first = int(sys.argv[3]) if len(sys.argv) > 3 else 200
phases = [p.split(',') for p in sys.argv[4].split(';')] if len(sys.argv) > 4 else None
enemy = None
c = ctl.Ctl(mapname, 'Ordos', 'easy')
t = first
new = []
st, _ = c.settle(t, new)
won_at = None
dead = set()
nphase = 0
while t < first + 3000:
    if enemy is None:
        enemy = phases[0] if phases else sorted(set(a['owner'] for a in st.actors.values()) - set(ctl.NOT_ENEMY) - {'Ordos', 'Mercenaries'})
        print('enemy players', enemy)
    if phases and nphase + 1 < len(phases) and t >= first + 10 * (nphase + 1):
        nphase += 1
        enemy = enemy + phases[nphase]
    tg = [a for a in st.actors.values() if a['owner'] in enemy and a['type'] != 'wall' and a['id'] not in dead]
    new = [(t, '@Ordos DevKill #%d' % a['id']) for a in tg]
    print('t=%d kill %d: %s' % (t, len(tg), sorted(set((a['owner'], a['type']) for a in tg))[:12]))
    # one tick: the orders are applied at tick t (issued after settle at t -> processed next tick)
    t += 5
    c.write(new); open(out + '.partial', 'w').write(open(c.file).read())
    st, _ = c.settle(t, new)
    if any(v == 'Won' for v in st.won.values()):
        print('WON', st.won, 'at', t)
        break
    if st.won.get('Ordos') == 'Lost':
        print('LOST'); break
t2 = t + 100
st, _ = c.settle(t2, [])
c.close()
c.write()
open(out, 'w').write(open(c.file).read())
print('done', mapname, st.won, t2)
