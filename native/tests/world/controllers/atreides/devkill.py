"""devkill.py <map> <killtick> <ticks> <owner,owner,...> [--extra FILE] [--keep id,id,...] [--pre TICK:type,type] : a win by DeveloperMode DevKill.

Runs the native world to <killtick>, lists every actor of the given owners (except --keep ids) and writes
native/tests/world/orders-atreides-<map>-win.txt: lobby difficulty easy, the optional extra order lines (a file of order lines),
then one `<killtick> @Atreides DevKill #<id>` per actor. Runs the result for <ticks> ticks and prints the win ticks.
verify.sh does the C# comparison. Env D2K_OUT=/home/mirek/OpenRA/gamedata/d2k-out (shared packs)."""
import os
import sys
import lib

m, kt, n, owners = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4].split(',')
extra = []
keep = set()
pre_t, pre_types = None, []
a = sys.argv[5:]
while a:
    if a[0] == '--extra':
        extra = [l.rstrip('\n') for l in open(a[1]) if l.strip()]
        a = a[2:]
    elif a[0] == '--pre':
        pre_t, pre_types = int(a[1].split(':')[0]), a[1].split(':')[1].split(',')
        a = a[2:]
    elif a[0] == '--keep':
        keep = set(int(x) for x in a[1].split(','))
        a = a[2:]
    else:
        raise SystemExit('bad arg ' + a[0])
out = os.path.join(lib.NATIVE, 'tests', 'world', 'orders-atreides-%s-win.txt' % m)
pre = ['lobby difficulty easy'] + extra
lib.write_orders(out, ['Atreides %s won with DeveloperMode (devkill.py): DevKill of every %s actor at tick %d' % (m, '/'.join(owners), kt)], pre)
tr = lib.run(m, out, kt + 1, tag='dk-' + m, trace_from=kt - 1)
s = lib.parse_last(tr)
ids = sorted(i for i, v in s.actors.items() if v[1] in owners and i not in keep)
if pre_t is not None:  # actors of these types die earlier (their cargo / crash effects must not mix with the mass kill)
    early = [i for i in ids if s.actors[i][0] in pre_types]
    with open(out, 'a') as f:
        for i in early:
            f.write('%d @Atreides DevKill #%d\n' % (pre_t, i))
    ids = [i for i in ids if i not in early]
    print('early kill', len(early))
print('killing', len(ids), 'actors of', owners)
with open(out, 'a') as f:
    for i in ids:
        f.write('%d @Atreides DevKill #%d\n' % (kt, i))
tr = lib.run(m, out, n, tag='dk-' + m, trace_from=n - 2)
print('win tick', lib.first_win(lib.run(m, out, n, tag='dkfull-' + m), 'Atreides'))
s = lib.parse_last(tr)
print(s.win)
