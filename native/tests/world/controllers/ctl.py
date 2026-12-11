#!/usr/bin/env python3
"""Order-file controller for campaign win orders (Ordos missions).

It steps the native world (openra_native --simworld --lua), looks at the trace of the last tick, and extends an order
file: a base is built by trial (candidate cells for every PlaceBuilding at the tick the item is done, the refused
ones are stripped again), units are produced in waves and sent with AttackMove at the nearest enemy actor, until the
trace says "W <player> Won".  Orders refused by the world are removed, so the final file has none.

Library module: the per-mission scripts (ordos-02a.py ...) call run_mission().  Needs OPENRA_BIN / D2K_OUT in env or
the defaults below.
"""
import os, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..', '..'))
BIN = os.environ.get('OPENRA_BIN', os.path.join(ROOT, 'native', 'build', 'linux', 'openra_native'))
D2K_OUT = os.environ.get('D2K_OUT', os.path.expanduser('~/d2k-out-ordos'))
TMP = os.environ.get('CTL_TMP', '/tmp/opencode/ordos-ctl')
os.makedirs(TMP, exist_ok=True)

NOT_ENEMY = ('Neutral', 'Creeps', 'Everyone')
IGNORE_TYPES = ('wall', 'barb', 'cyard', 'waypoint', 'spicebloom', 'wormspawner', 'crate', 'husk', 'mpspawn', 'smudge')
NOT_ARMY = ('harvester', 'mcv', 'carryall', 'frigate', 'upgrade', 'sandworm')


class State(object):
    pass


def parse(path):
    s = State()
    s.actors = {}
    s.players = {}
    s.queues = []
    s.won = {}
    s.tick = -1
    for line in open(path):
        t = line.split()
        if not t:
            continue
        k = t[0]
        if k == 'T':
            s.tick = int(t[1])
        elif k == 'A':
            # A id type owner x y z facing  hp  (hp may be preceded by an empty field)
            s.actors[int(t[1])] = dict(id=int(t[1]), type=t[2], owner=t[3], x=int(t[4]), y=int(t[5]), hp=int(t[-1]))
        elif k == 'P':
            s.players[t[1]] = dict(cash=int(t[2]), res=int(t[3]), cap=int(t[4]), pp=int(t[5]), pd=int(t[6]))
        elif k == 'Q':
            s.queues.append(dict(owner=t[1], qtype=t[2], item=t[3], total=int(t[4]), remaining=int(t[5]),
                                 cost=int(t[6]), remcost=int(t[7]), done=int(t[8])))
        elif k == 'W':
            s.won[t[1]] = t[2]
    return s


class Ctl(object):
    def __init__(self, mapname, player='Ordos', difficulty='easy', header=''):
        self.map = mapname
        self.player = player
        self.pack = os.path.join(D2K_OUT, mapname, 'mission.pack')
        self.header = header
        self.difficulty = difficulty
        self.orders = []  # (tick, text)
        self.file = os.path.join(TMP, mapname + '.txt')
        self.trace = os.path.join(TMP, mapname + '.trace')
        self.nruns = 0

    def write(self, extra=()):
        with open(self.file, 'w') as f:
            f.write(self.header)
            f.write('lobby difficulty %s\n' % self.difficulty)
            for t, txt in sorted(self.orders + list(extra), key=lambda o: o[0]):  # stable: file order within a tick
                f.write('%d %s\n' % (t, txt))

    def run(self, ticks, extra=()):
        """Runs `ticks` ticks; returns (state after the last tick, refusal lines)."""
        self.write(extra)
        self.nruns += 1
        cmd = [BIN, '--simworld', '--lua', '--pack', self.pack, '--orders', self.file, '--ticks', str(ticks),
               '--trace-from', str(ticks - 1), '--trace', self.trace]
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True, cwd=TMP)
        ref = [l for l in p.stderr.splitlines() if l.startswith('orders:')]
        return parse(self.trace), ref, p.stderr

    def add(self, tick, text, cand=False):
        self.orders.append((tick, text))

    def settle(self, ticks, new):
        """Appends the orders `new` [(tick, text)] given at the last decision, runs, strips the refused ones.
        Returns the state after `ticks` ticks and the accepted orders."""
        st, ref, err = self.run(ticks, new)
        # refusals come in file order within a tick; match them to the new orders
        refd = list(ref)
        keep = []
        for t, txt in sorted(new, key=lambda o: o[0]):
            parts = txt.split()
            if parts[0].startswith('@'):
                pat = 'orders: %s %s %s refused' % (parts[0], parts[1], parts[2])
            else:
                pat = 'orders: no map actor %s for its order' % parts[0]
            if refd and refd[0] == pat:
                refd.pop(0)
            else:
                keep.append((t, txt))
        if refd:
            sys.stderr.write('warning: unmatched refusals %s\n' % refd[:3])
        self.orders += keep
        if len(keep) != len(new):
            self.write()
        return st, keep

    def save(self, path, ticks):
        self.write()
        with open(path, 'w') as f:
            f.write(open(self.file).read())


def place(c, st, t, me, item, cands, pending):
    """Finds the first candidate cell the world accepts for `item` at tick t. PlaceBuilding is checked at the frame end
    without a log line, so: all candidates at once, look at the building that appears, then confirm single candidates."""
    ids = set(st.actors)
    allc = [(t, '@%s PlaceBuilding %s %d %d' % (me, item, x, y)) for x, y in cands]
    s1, _, _ = c.run(t + 12, list(pending) + allc)
    nb = [a for a in s1.actors.values() if a['owner'] == me and a['id'] not in ids and a['type'] == item]
    if not nb:
        return None
    b = nb[0]
    bx, by = b['x'] // 1024, b['y'] // 1024
    for x, y in cands:
        if 0 <= bx - x <= 3 and 0 <= by - y <= 3:
            o = (t, '@%s PlaceBuilding %s %d %d' % (me, item, x, y))
            s2, _, _ = c.run(t + 12, list(pending) + [o])
            nb2 = [a for a in s2.actors.values() if a['owner'] == me and a['id'] not in ids and a['type'] == item]
            if nb2 and (nb2[0]['x'], nb2[0]['y']) == (b['x'], b['y']):
                return o
    return None


def cell(a):
    return a['x'] // 1024, a['y'] // 1024


def enemies(st, me):
    out = []
    for a in st.actors.values():
        if a['owner'] in NOT_ENEMY or a['owner'] == me:
            continue
        if any(a['type'].startswith(i) or i in a['type'] for i in IGNORE_TYPES):
            continue
        out.append(a)
    return out


def candidates(cx, cy, radius=16):
    """Cells around (cx, cy): lattice (spacing 3) first, nearest first, then all other cells."""
    lat, rest = [], []
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            d = dx * dx + dy * dy
            (lat if (dx % 3 == 0 and dy % 3 == 0) else rest).append((d, cx + dx, cy + dy))
    lat.sort()
    rest.sort()
    return [(x, y) for d, x, y in lat + rest if x >= 1 and y >= 1]


def run_mission(mapname, buildings, units, out, maxtick=30000, step=40, player='Ordos', difficulty='easy',
                unit_start=0, unit_every=200, wave=12, attack_every=200, unit_count=2, header='', verbose=True,
                extra_hook=None, ncand=420, stop_after_win=60, army_filter=None, attack_start=0, attack_verb='Attack', near=7):
    c = Ctl(mapname, player, difficulty, header)
    me = player
    pending = None       # building item waiting to be placed
    bi = 0               # next index in buildings
    t = step
    new = []
    last_unit = -10 ** 9
    last_att = -10 ** 9
    won_at = None
    rejected = {}
    while t <= maxtick:
        st, kept = c.settle(t, new)
        new = []
        if any(v in ('Won', 'Lost') for v in st.won.values()):
            if won_at is None:
                won_at = t
                if verbose:
                    print('t=%d W %s' % (t, st.won))
            if t >= won_at + stop_after_win:
                break
        if st.won.get(me) == 'Lost':
            print('LOST at', t)
            break
        mine = [a for a in st.actors.values() if a['owner'] == me]
        cy = [a for a in mine if a['type'] == 'construction_yard']
        # --- base building
        bq = [q for q in st.queues if q['owner'] == me and q['qtype'] in ('Building', 'Defense')]
        if cy and bq and bq[0]['done']:
            item = bq[0]['item'].split('.')[0]
            ccx, ccy = cell(cy[0])
            # prefer to build around a random existing own building? the construction yard is the centre
            cands = candidates(ccx, ccy)[:ncand]
            o = place(c, st, t, me, bq[0]['item'], cands, new)
            if o:
                new.append(o)
                if verbose:
                    print('t=%d place %s %s' % (t, bq[0]['item'], o))
            elif verbose:
                print('t=%d place %s: no cell' % (t, bq[0]['item']))
        elif cy and not bq and bi < len(buildings):
            nb = buildings[bi]
            new.append((t, '@%s StartProduction %s 1' % (me, nb)))
            bi += 1
            if verbose:
                print('t=%d start %s cash=%d' % (t, nb, st.players[me]['cash']))
        # --- unit production
        if t >= unit_start and t - last_unit >= unit_every and bi >= len(buildings) - 0:
            last_unit = t
            for u in units:
                new.append((t, '@%s StartProduction %s %d' % (me, u, unit_count)))
        # --- attack
        army = [a for a in mine if a['hp'] > 0 and a['type'] not in NOT_ARMY and a['type'] in army_types(units, st, me)]
        if t >= attack_start and t - last_att >= attack_every and len(army) >= wave:
            last_att = t
            en = enemies(st, me)
            if en:
                for a in army:
                    ax, ay = a['x'], a['y']
                    tgt = min(en, key=lambda e: (e['x'] - ax) ** 2 + (e['y'] - ay) ** 2)
                    if attack_verb == 'Attack' and (tgt['x'] - ax) ** 2 + (tgt['y'] - ay) ** 2 < (near * 1024) ** 2:
                        new.append((t + 1, '#%d Attack #%d' % (a['id'], tgt['id'])))
                    else:
                        tx, ty = cell(tgt)
                        new.append((t + 1, '#%d AttackMove %d %d' % (a['id'], tx, ty)))
        if extra_hook:
            new += extra_hook(c, st, t) or []
        t += step
    st, _ = c.settle(t, new)
    c.write()
    with open(out, 'w') as f:
        f.write(open(c.file).read())
    print('done: %s ticks=%d won=%s runs=%d' % (mapname, t, st.won, c.nruns))
    return c, st, won_at


_army_cache = {}


def army_types(units, st, me):
    key = tuple(units)
    s = set(u for u in units)
    # starting units: every mobile own non-support type seen
    for a in st.actors.values():
        if a['owner'] == me and a['type'] not in NOT_ARMY and a['x'] >= 0 and (a['type'] in ('light_inf', 'trooper', 'engineer') or
                                                                  a['type'] in ('raider', 'trike', 'quad', 'combat_tank_o', 'siege_tank', 'missile_tank', 'deviator', 'ornithopter', 'devastator', 'sardaukar', 'fremen')):
            s.add(a['type'])
    return s
