#!/usr/bin/env python3
"""Order-file controller for campaign win orders (Ordos missions).

It steps the native world (openra_native --simworld --lua), looks at the trace of the last tick, and extends an order
file: a base is built by trial (candidate cells for every PlaceBuilding at the tick the item is done, the refused
ones are stripped again), units are produced in waves and sent with AttackMove at the nearest enemy actor, until the
trace says "W <player> Won".  Orders refused by the world are removed, so the final file has none.

Library module: the per-mission scripts (ordos-02a.py ...) call run_mission().  Needs OPENRA_BIN / D2K_OUT in env or
the defaults below.
"""
import collections, os, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', '..'))
BIN = os.environ.get('OPENRA_BIN', os.path.join(ROOT, 'native', 'build', 'linux', 'openra_native'))
D2K_OUT = os.environ.get('D2K_OUT', os.path.expanduser(os.environ.get('D2K_DATA', '/home/mirek/OpenRA/gamedata') + '/d2k-out-ordos'))
TMP = os.environ.get('CTL_TMP', '/tmp/opencode/ordos-ctl')
os.makedirs(TMP, exist_ok=True)

NOT_ENEMY = ('Neutral', 'Creeps', 'Everyone')
IGNORE_TYPES = ('carryall', 'frigate', 'ornithopter', 'wall', 'barb', 'cyard', 'waypoint', 'spicebloom', 'wormspawner', 'crate', 'husk', 'mpspawn', 'smudge')
NOT_ARMY = ('harvester', 'mcv', 'carryall', 'frigate', 'upgrade', 'sandworm', 'carryall.reinforce')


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
    """One native process (--simworld --interactive): orders go in as they are decided, the state comes back as a trace of
    the last tick.  self.orders is the order file being built (refused orders are not kept)."""

    def __init__(self, mapname, player='Ordos', difficulty='easy', header=''):
        self.map = mapname
        self.player = player
        self.pack = os.path.join(D2K_OUT, mapname, 'mission.pack')
        self.header = header
        self.difficulty = difficulty
        self.orders = []  # (tick, text)
        tag = os.environ.get('CTL_TAG', '')
        self.file = os.path.join(TMP, mapname + tag + '.txt')
        self.trace = os.path.join(TMP, mapname + tag + '.trace')
        self.errpath = os.path.join(TMP, mapname + tag + '.err')
        self.lobby = os.path.join(TMP, mapname + tag + '.lobby')
        with open(self.lobby, 'w') as f:
            f.write('lobby difficulty %s\n' % difficulty)
        self.err = open(self.errpath, 'w')
        self.errpos = 0
        self.proc = subprocess.Popen([BIN, '--simworld', '--interactive', '--lua', '--pack', self.pack, '--orders', self.lobby,
                                      '--trace', self.trace], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.err,
                                     universal_newlines=True, cwd=TMP)
        self.nruns = 0
        self.tick = 0

    def cmd(self, line):
        self.proc.stdin.write(line + '\n')
        self.proc.stdin.flush()
        out = []
        while True:
            l = self.proc.stdout.readline()
            if l == '':
                raise RuntimeError('native process ended (see %s)' % self.errpath)
            if l.strip() == 'ok':
                return out
            out.append(l.strip())

    def can_place(self, item, x, y):
        return self.cmd('canplace %s %s %d %d' % (self.player, item, x, y))[0] == '1'

    def write(self, extra=()):
        with open(self.file, 'w') as f:
            f.write(self.header)
            f.write('lobby difficulty %s\n' % self.difficulty)
            for t, txt in sorted(self.orders + list(extra), key=lambda o: o[0]):  # stable: file order within a tick
                f.write('%d %s\n' % (t, txt))

    def settle(self, ticks, new):
        """Gives the orders `new` [(tick, text)] to the world, runs to `ticks`, strips the refused ones.
        Returns the state after `ticks` ticks and the accepted orders."""
        new = sorted(new, key=lambda o: o[0])
        for t, txt in new:
            assert t >= self.tick, (t, self.tick, txt)
            self.cmd('order %d %s' % (t, txt))
        self.cmd('run %d' % ticks)
        self.tick = ticks
        self.nruns += 1
        self.err.flush()
        with open(self.errpath) as f:
            f.seek(self.errpos)
            ref = [l.rstrip('\n') for l in f.readlines() if l.startswith('orders:')]
            self.errpos = f.tell()
        keep = []
        refd = list(ref)
        for t, txt in new:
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
        return parse(self.trace), keep

    def close(self):
        try:
            self.proc.stdin.write('quit\n')
            self.proc.stdin.flush()
            self.proc.wait(timeout=10)
        except Exception:
            self.proc.kill()
        self.err.close()


def place(c, st, t, me, item, cands):
    """First candidate cell the world accepts for `item` (CanPlaceBuilding), as a PlaceBuilding order at tick t."""
    for x, y in cands:
        if c.can_place(item, x, y):
            return (t, '@%s PlaceBuilding %s %d %d' % (me, item, x, y))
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


def candidates(cx, cy, radius=28, step=3, only=False):
    """Cells around (cx, cy): lattice (spacing `step`) first, nearest first, then all other cells (unless `only`)."""
    lat, rest = [], []
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            d = dx * dx + dy * dy
            (lat if (dx % step == 0 and dy % step == 0) else rest).append((d, cx + dx, cy + dy))
    lat.sort()
    rest.sort()
    return [(x, y) for d, x, y in lat + ([] if only else rest) if x >= 1 and y >= 1]


def run_mission(mapname, out, wanted, units, maxtick=40000, step=40, late_step=100, player='Ordos', difficulty='easy',
                unit_every=200, wave=16, reinforce=6, attack_every=200, unit_gate={'barracks': 1}, header='',
                verbose=True, stop_after_win=60, attack_start=0, near=7, cap_near=9, upgrades=(), spare=(), capture=None,
                capture_types=('engineer',), capture_clear=True, ncand=4000, power_margin=40, home_radius=24,
                extra_hook=None, army_extra=(), defense_dist=7, late_units=(), status_every=1000, backlog=3, rear_items=(), rear_dist=10, lat_step=3, lat_only=False, starport=None, guard=(), rally_dx=-3, rally_dy=2, defend_radius=0, defend_min=3, breach=True, prefer=(), clear_radius=1000, hold_when=None, stop_units_res=None):
    """wanted: [(building type, count)] in priority order; units: [(type, per batch, cap)]; upgrades: [(building, item)]."""
    c = Ctl(mapname, player, difficulty, header)
    me = player
    t = step
    new = []
    last_unit = last_att = last_cap = last_mcv = last_port = -10 ** 9
    mcv_target = None
    port_wait = port_seen = False
    rallied = set()
    up_seen, up_last = set(), {}
    started = None        # (item, owned count before, tick) of the last StartProduction on the building queue
    cooldown = {}
    sent = set()
    won_at = None
    status_last = -10 ** 9
    army_names = set(u[0] for u in units) | set(army_extra) | ARMY_TYPES
    army_names -= set(capture_types) | set(NOT_ARMY)
    while t <= maxtick:
        try:
            st, kept = c.settle(t, new)
        except RuntimeError:
            c.write()
            print('native process died after tick %d; orders so far in %s' % (c.tick, c.file))
            raise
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
        pl = st.players[me]
        mine = [a for a in st.actors.values() if a['owner'] == me]
        cnt = collections.Counter(a['type'] for a in mine)
        cy = [a for a in mine if a['type'] == 'construction_yard']
        gb = [a for a in mine if a['type'] in guard]
        if verbose and t - status_last >= status_every:
            status_last = t
            print('  [%d] cash=%d res=%d/%d pw=%s/%s own=%s' % (t, pl['cash'], pl['res'], pl['cap'], pl['pp'], pl['pd'],
                  dict(sorted((k, v) for k, v in cnt.items() if k not in ('wall',)))))
        # --- an mcv drives to the nearest cell where its construction yard fits (Transforms Offset -1,-1), then deploys
        mcvs = [a for a in mine if a['type'] == 'mcv']
        if not cy and mcvs and t - last_mcv >= 100:
            a = mcvs[0]
            ax_, ay_ = cell(a)
            if mcv_target is None:
                spots = sorted((((x - ax_) ** 2 + (y - ay_) ** 2), x, y) for x in range(ax_ - 14, ax_ + 15) for y in range(ay_ - 14, ay_ + 15))
                for d, x, y in spots:
                    if x >= 2 and y >= 2 and c.can_place('construction_yard', x - 1, y - 1):
                        mcv_target = (x, y)
                        break
            if mcv_target is not None:
                last_mcv = t
                if (ax_, ay_) == mcv_target:
                    new.append((t, '#%d DeployTransform' % a['id']))
                else:
                    new.append((t, '#%d Move %d %d' % (a['id'], mcv_target[0], mcv_target[1])))
        # --- base building
        bq = [q for q in st.queues if q['owner'] == me and q['qtype'] in ('Building', 'Defense')]
        if started and not bq and cnt[started[0]] <= started[1] and t - started[2] > 5:
            cooldown[started[0]] = t + 600          # refused (prerequisites): try again later
            if verbose:
                print('t=%d %s refused' % (t, started[0]))
            started = None
        if bq:
            started = None
        if cy and bq and bq[0]['done']:
            ccx, ccy = cell(cy[0])
            if bq[0]['item'] in DEFENSE:
                # turrets go towards the nearest enemy building
                eb = [e for e in enemies(st, me) if e['type'] not in ARMY_TYPES and e['type'] != 'harvester']
                if eb:
                    e0 = min(eb, key=lambda e: (e['x'] - cy[0]['x']) ** 2 + (e['y'] - cy[0]['y']) ** 2)
                    dx, dy = e0['x'] - cy[0]['x'], e0['y'] - cy[0]['y']
                    dd = max(1.0, (dx * dx + dy * dy) ** 0.5)
                    ccx, ccy = int(ccx + defense_dist * dx / dd), int(ccy + defense_dist * dy / dd)
            if bq[0]['item'] in rear_items:
                # silos etc. go behind the base: away from the nearest enemy building
                eb = [e for e in enemies(st, me) if e['type'] not in ARMY_TYPES and e['type'] != 'harvester']
                if eb:
                    e0 = min(eb, key=lambda e: (e['x'] - cy[0]['x']) ** 2 + (e['y'] - cy[0]['y']) ** 2)
                    dx, dy = e0['x'] - cy[0]['x'], e0['y'] - cy[0]['y']
                    dd = max(1.0, (dx * dx + dy * dy) ** 0.5)
                    ccx, ccy = int(ccx - rear_dist * dx / dd), int(ccy - rear_dist * dy / dd)
            o = place(c, st, t, me, bq[0]['item'], candidates(ccx, ccy, step=lat_step, only=lat_only)[:ncand])
            if o:
                new.append(o)
                if verbose:
                    print('t=%d place %s' % (t, o[1]))
            elif verbose:
                print('t=%d place %s: no cell' % (t, bq[0]['item']))
        elif cy and not bq:
            pick = None
            lowpower = pl['pp'] >= 0 and pl['pp'] - pl['pd'] < power_margin and cnt['barracks'] > 0
            if lowpower and cooldown.get('wind_trap', 0) <= t:
                pick = 'wind_trap'
            else:
                for b, n in wanted:
                    if cnt[b] < n and cooldown.get(b, 0) <= t:
                        pick = b
                        break
            if pick:
                new.append((t, '@%s StartProduction %s 1' % (me, pick)))
                started = (pick, cnt[pick], t)
                if verbose:
                    print('t=%d start %s cash=%d power=%s/%s' % (t, pick, pl['cash'], pl['pp'], pl['pd']))
        # --- upgrades
        uq = [q['item'] for q in st.queues if q['owner'] == me and q['qtype'] == 'Upgrade']
        for req, item in upgrades:
            if item in uq:
                up_seen.add(item)
            elif item not in up_seen and cnt[req] > 0 and t - up_last.get(item, -10 ** 9) >= 80:
                up_last[item] = t
                new.append((t, '@%s StartProduction %s 1' % (me, item)))
        # --- starport: units bought and delivered by frigate (queue Starport, items <type>.starport)
        if starport:
            item, n, every = starport
            sq = [q for q in st.queues if q['owner'] == me and q['qtype'] == 'Starport']
            frig = any(a['type'] == 'frigate' and a['owner'] == me for a in mine)
            if frig:
                port_seen = True
            if port_wait and (port_seen and not frig or t - last_port > 4000):
                port_wait = False
                port_seen = False
            if cnt['starport'] > 0 and not sq and not frig and not port_wait and t - last_port >= every:
                cost = 875 if 'combat_tank_o' in item else 1250
                if pl['cash'] + pl['res'] >= cost * n and (stop_units_res is None or pl['res'] < stop_units_res):
                    last_port = t
                    for _ in range(n):
                        new.append((t, '@%s StartProduction %s 1' % (me, item)))
                    new.append((t + 10, '@%s PurchaseOrder Starport' % me))
                    port_wait = True
                    port_seen = False
        # --- rally points of the production buildings: the guarded place
        if guard and gb:
            gcx, gcy = cell(gb[0])
            for a in mine:
                if a['type'] in ('barracks', 'light_factory', 'heavy_factory') and a['id'] not in rallied:
                    rallied.add(a['id'])
                    new.append((t, '#%d SetRallyPoint %d %d' % (a['id'], gcx + rally_dx, gcy + rally_dy)))
        # --- unit production
        if t - last_unit >= unit_every and all(cnt[b] >= n for b, n in unit_gate.items()) and not (stop_units_res is not None and pl['res'] >= stop_units_res):
            last_unit = t
            qcount = collections.Counter(q['item'] for q in st.queues if q['owner'] == me)
            for u, n, cap in units:
                if cap is not None and cnt[u] + qcount[u] >= cap:
                    continue
                if qcount[u] >= backlog:
                    continue
                if u in late_units and not sent:
                    continue
                new.append((t, '@%s StartProduction %s %d' % (me, u, n)))
        # --- attack: units at home gather; the group goes when `wave` are ready, later arrivals follow in groups of `reinforce`
        army = [a for a in mine if a['type'] in army_names or (a['type'].endswith('.starport') and a['type'][:-9] in ARMY_TYPES)]
        bld = [a for a in mine if a['type'] not in ARMY_TYPES and a['type'] not in NOT_ARMY and a['type'] not in capture_types]
        gb = [a for a in mine if a['type'] in guard]
        if gb:
            hx, hy = gb[0]['x'], gb[0]['y']
            bld = gb
        elif bld:
            hx, hy = sum(a['x'] for a in bld) // len(bld), sum(a['y'] for a in bld) // len(bld)
        elif cy:
            hx, hy = cy[0]['x'], cy[0]['y']
        else:
            hx, hy = (army[0]['x'], army[0]['y']) if army else (0, 0)
        sent &= set(a['id'] for a in army)
        home = [a for a in army if a['id'] not in sent and (a['x'] - hx) ** 2 + (a['y'] - hy) ** 2 < (home_radius * 1024) ** 2]
        launch = (len(sent) == 0 and len(home) >= wave) or (len(sent) > 0 and len(home) >= reinforce)
        if t >= attack_start and launch:
            sent |= set(a['id'] for a in home)
        go = [a for a in army if a['id'] in sent]
        if hold_when and hold_when(cnt, st):
            go = []
        threat = []
        if defend_radius and bld:
            centres = [(hx, hy)] + ([] if gb else [(a['x'], a['y']) for a in cy])
            threat = [e for e in enemies(st, me) if e['type'] in ARMY_TYPES and
                      any((e['x'] - cx_) ** 2 + (e['y'] - cy_) ** 2 < (defend_radius * 1024) ** 2 for cx_, cy_ in centres)]
            if threat and len(threat) >= defend_min:
                go = list(army)      # the whole army defends
        if go and t - last_att >= attack_every:
            last_att = t
            en = [e for e in enemies(st, me) if (e['owner'], e['type']) not in spare]
            if prefer:
                en = [e for e in en if e['owner'] in prefer] or en
            if threat and len(threat) >= defend_min:
                en = threat
            if capture:
                tgs = [a for a in st.actors.values() if (a['owner'], a['type']) == capture]
                others = [e for e in en if e['owner'] == capture[0] and tgs and
                          (e['x'] - tgs[0]['x']) ** 2 + (e['y'] - tgs[0]['y']) ** 2 < (clear_radius * 1024) ** 2]
                if tgs and not others and breach:
                    # only the capture target is left: walls within 4 cells of it are shot down so the engineers can enter
                    en = [a for a in st.actors.values() if a['owner'] == capture[0] and a['type'] == 'wall' and
                          abs(a['x'] - tgs[0]['x']) < 4096 and abs(a['y'] - tgs[0]['y']) < 4096] or en
            if en:
                # focus fire: the whole group goes for the enemy nearest to its centre
                gx = sum(a['x'] for a in go) // len(go)
                gy = sum(a['y'] for a in go) // len(go)
                tgt = min(en, key=lambda e: (e['x'] - gx) ** 2 + (e['y'] - gy) ** 2)
                for a in go:
                    ax, ay = a['x'], a['y']
                    if (tgt['x'] - ax) ** 2 + (tgt['y'] - ay) ** 2 < (near * 1024) ** 2:
                        new.append((t + 1, '#%d Attack #%d' % (a['id'], tgt['id'])))
                    else:
                        tx, ty = cell(tgt)
                        new.append((t + 1, '#%d AttackMove %d %d' % (a['id'], tx, ty)))
        if capture and go:
            tg = [a for a in st.actors.values() if (a['owner'], a['type']) == capture]
            others = [e for e in enemies(st, me) if e['owner'] == capture[0] and (e['owner'], e['type']) != capture and
                      (not tg or (e['x'] - tg[0]['x']) ** 2 + (e['y'] - tg[0]['y']) ** 2 < (clear_radius * 1024) ** 2)]
            eng = [a for a in mine if a['type'] in capture_types]
            if tg and eng and (not capture_clear or not others) and t - last_cap >= 100:
                last_cap = t
                tx, ty = tg[0]['x'], tg[0]['y']
                lead = min(go, key=lambda a: (a['x'] - tx) ** 2 + (a['y'] - ty) ** 2)
                ld = ((lead['x'] - tx) ** 2 + (lead['y'] - ty) ** 2) ** 0.5 / 1024
                for a in eng:
                    if ld < cap_near:
                        new.append((t + 1, '#%d CaptureActor #%d' % (a['id'], tg[0]['id'])))
                    else:
                        new.append((t + 1, '#%d Move %d %d' % (a['id'], lead['x'] // 1024, lead['y'] // 1024)))
        if extra_hook:
            new += extra_hook(c, st, t) or []
        busy = bq or any(cnt[b] < n and cooldown.get(b, 0) <= t for b, n in wanted)
        t += step if busy else late_step
    st, _ = c.settle(t, new)
    c.close()
    c.write()
    with open(out, 'w') as f:
        f.write(open(c.file).read())
    print('done: %s ticks=%d won=%s runs=%d' % (mapname, t, st.won, c.nruns))
    return c, st, won_at


DEFENSE = ('medium_gun_turret', 'large_gun_turret', 'gun_turret', 'rocket_turret')
ARMY_TYPES = set(['light_inf', 'trooper', 'raider', 'trike', 'quad', 'combat_tank_o', 'siege_tank', 'missile_tank',
                  'deviator', 'ornithopter', 'devastator', 'sardaukar', 'fremen', 'combat_tank_h', 'combat_tank_a'])
