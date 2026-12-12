#!/usr/bin/env python3
"""devkill.py <map> <out> <enemy;enemy;..> [protect-id,..]: DeveloperMode win -- every 25 ticks DevKill every actor of the
named enemy players (except the protected ids) until the mission Lua declares the win. For missions whose primary objective is
"destroy <player>" and nothing must survive / be captured (08)."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ictl import *

m, out, enemies = sys.argv[1], sys.argv[2], sys.argv[3].split(';')
prot = set(int(x) for x in sys.argv[4].split(',')) if len(sys.argv) > 4 and sys.argv[4] else set()
c = ICtl(m, difficulty='easy', enemies=enemies)
t, won = 2, None
while t < 4000:
    st = c.run_to(t + 1)
    if st.wins.get('Harkonnen') == 'Won':
        won = st.tick; break
    for f in st.actors.values():
        if f.owner in c.enemies and f.id not in prot and f.type not in ('waypoint', 'crate'):
            c.add(t + 1, '@Harkonnen DevKill #%d' % f.id)
    t += 25
print('WON at', won)
c.run_to((won or t) + 100)
c.write(out)
c.close()
