"""status.py <map> <orders file> <ticks> : run the native world and print per-owner actor counts by type at the last tick."""
import collections
import sys
import lib

m, o, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
tr = lib.run(m, o, n, tag='status-' + m, trace_from=n - 2)
s = lib.parse_last(tr)
print('tick', s.tick, 'win', s.win)
for pl, v in s.players.items():
    if pl not in ('Neutral', 'Creeps', 'Everyone'):
        print(pl, 'cash/res/cap/power', v)
by = collections.defaultdict(collections.Counter)
for i, a in s.actors.items():
    by[a[1]][a[0]] += 1
for ow, c in by.items():
    if ow in ('Neutral', 'Creeps', 'Everyone'):
        continue
    print(ow, dict(c))
