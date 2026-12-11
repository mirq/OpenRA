#!/usr/bin/env python3
"""Shared library of the win-order controllers (native/tests/world/controllers/harkonnen/<map>.py).

A controller steps the native world (openra_native --simworld --lua ... --orders F --ticks N --trace T
--trace-from M), reads the state of the last traced tick, and extends the order file: a base by trial
(StartProduction, then PlaceBuilding candidate cells at one tick -- the first valid one wins and the refusal
messages tell which), an army, and attack orders every few hundred ticks. Every step re-runs the world from
tick 0 (the sim is deterministic and takes seconds), so a controller needs no save states.
The generated file is verified against OpenRA by gate "Harkonnen campaign wins" (run_host_tests.sh).
"""
import math
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
NATIVE = os.path.normpath(os.path.join(HERE, '..', '..', '..', '..'))  # native/
EXE = os.path.join(NATIVE, 'build', 'linux', 'openra_native')
D2K_OUT = os.environ.get('D2K_OUT', '/home/mirek/OpenRA/gamedata/d2k-out-harkonnen')
TMP = '/tmp/opencode/harkonnen-ctl'
os.makedirs(TMP, exist_ok=True)

NON_ARMY = {'harvester', 'mcv', 'carryall', 'carryall.reinforce', 'frigate', 'wormspawner', 'crate', 'waypoint',
            'vision_provider', 'engineer', 'crate_script', 'sandworm'}


A_RE = re.compile(r'^A (\d+) (\S+) (.+?) (-?\d+) (-?\d+) -?\d+ -?\d+ (\S*) (-?\d+)$')


class Actor:
    __slots__ = ('id', 'type', 'owner', 'x', 'y', 'cx', 'cy', 'act', 'hp')

    def __init__(self, m):
        self.id = int(m.group(1)); self.type = m.group(2); self.owner = m.group(3)
        self.x = int(m.group(4)); self.y = int(m.group(5))
        self.cx = self.x // 1024; self.cy = self.y // 1024
        self.act = m.group(6)
        self.hp = int(m.group(7))


class State:
    def __init__(self):
        self.tick = -1
        self.actors = {}
        self.cash = {}
        self.queues = []     # (player, queue, item, total, remaining, cost, remcost, done)
        self.wins = {}
        self.objectives = []
        self.power = {}


class Ctl:
    def __init__(self, mapname, difficulty='easy', player='Harkonnen', enemies=(), packdir=None, lobby=()):
        self.map = mapname
        self.tag = os.environ.get('TAG', '')
        self.player = player
        self.enemies = set(enemies)
        self.pack = os.path.join(packdir or D2K_OUT, 'harkonnen-' + mapname, 'mission.pack') \
            if not mapname.startswith('harkonnen-') else os.path.join(packdir or D2K_OUT, mapname, 'mission.pack')
        self.head = ['lobby difficulty %s' % difficulty] + ['lobby %s' % l for l in lobby]
        self.lines = []      # (tick, text)
        self.comments = []
        self.n = 0

    # ---- orders ----------------------------------------------------------------------------------------------
    def add(self, tick, text):
        self.lines.append((tick, text))

    def text(self):
        out = list(self.head) + ['# ' + c for c in self.comments]
        for t, s in sorted(self.lines, key=lambda x: x[0]):   # stable: file order within a tick
            out.append('%d %s' % (t, s))
        return '\n'.join(out) + '\n'

    def write(self, path):
        with open(path, 'w') as f:
            f.write(self.text())

    # ---- running ---------------------------------------------------------------------------------------------
    def run(self, ticks, trace_from=None, extra=None, keep=None):
        """Run the native world; returns (state of the last tick, stderr, state list when trace_from)."""
        self.n += 1
        of = os.path.join(TMP, '%s%s.orders' % (self.map, self.tag))
        tf = os.path.join(TMP, '%s%s.trace' % (self.map, self.tag))
        with open(of, 'w') as f:
            f.write(self.text() + ''.join('%d %s\n' % (t, s) for t, s in (extra or [])))
        cmd = [EXE, '--simworld', '--lua', '--pack', self.pack, '--orders', of, '--ticks', str(ticks),
               '--trace', tf, '--trace-from', str(max(0, ticks - 1 if trace_from is None else trace_from))]
        r = subprocess.run(cmd, capture_output=True, text=True)
        return parse_trace(tf, keep), r.stderr + r.stdout

    def now(self, ticks, extra=None):
        st, err = self.run(ticks, extra=extra)
        return st[-1], err

    # ---- queries ---------------------------------------------------------------------------------------------
    def mine(self, st, types=None):
        return [a for a in st.actors.values() if a.owner == self.player and (types is None or a.type in types)]

    def army(self, st):
        return [a for a in st.actors.values() if a.owner == self.player and a.type in self.army_types]

    army_types = set()
    attack_range = 12

    def foes(self, st):
        # no aircraft: an Attack order on an air actor ground units cannot hit cancels the activity in OpenRA
        # (AttackBase.ResolveOrder) but is ignored natively (TargetValidFor) -- a known edge divergence
        return [a for a in st.actors.values() if a.owner in self.enemies and a.type not in ('waypoint', 'crate')
                and 'carryall' not in a.type and a.type not in ('frigate', 'ornithopter', 'wormspawner')]

    # ---- building by trial -----------------------------------------------------------------------------------
    def conyard(self, st):
        cy = self.mine(st, ('construction_yard',))
        return cy[0] if cy else None

    BUILDINGS = {'wind_trap', 'refinery', 'barracks', 'light_factory', 'heavy_factory', 'silo', 'outpost', 'construction_yard',
                 'starport', 'high_tech_factory', 'research_centre', 'repair_pad', 'palace', 'medium_gun_turret',
                 'large_gun_turret'}

    def candidates(self, st, around=None, mindist=2, maxr=14):
        """Cells around the conyard (maxr) and next to any own building (within 7), nearest to the conyard first."""
        c = around or self.conyard(st)
        seen = {}
        srcs = [c] if around else [c] + [b for b in self.mine(st, self.BUILDINGS) if b is not c]
        for i, b in enumerate(srcs):
            r = maxr if i == 0 else 7
            for dx in range(-r, r + 1):
                for dy in range(-r, r + 1):
                    x, y = b.cx + dx, b.cy + dy
                    d = max(abs(x - c.cx), abs(y - c.cy))
                    if d < mindist or (x, y) in seen:
                        continue
                    seen[(x, y)] = d * 100 + abs(x - c.cx) + abs(y - c.cy)
        return [k for k, _ in sorted(seen.items(), key=lambda kv: kv[1])]

    def done_tick(self, item, t0, limit=3000, owner=None):
        """First tick >= t0 at which the player's queue item is done (None: not within limit)."""
        sts, _ = self.run(t0 + limit, trace_from=t0, keep='Q')
        for s in sts:
            for q in s.queues:
                if q[0] == self.player and q[2] == item and q[7] == 1:
                    return s.tick
        return None

    def build(self, t, item, mindist=2, maxcand=400, around=None, maxr=14, wait=3000):
        """Start `item` at tick t, place it at the first valid cell once done; returns the tick after placing
        (None if it failed). Records the line."""
        self.add(t, '@%s StartProduction %s 1' % (self.player, item))
        d = self.done_tick(item, t, limit=wait)
        if d is None:
            self.lines.pop()
            print('  build %s: not done within %d ticks of %d' % (item, wait, t))
            return None
        st, _ = self.now(d + 1)
        cands = self.candidates(st, around=around, mindist=mindist, maxr=maxr)[:maxcand]
        # PlaceBuilding is queued without a validity check: the first valid candidate of one tick places the
        # building, the others find no finished item. Bisect the candidate list on "a new building appeared".
        def placed(cs):
            extra = [(d + 3, '@%s PlaceBuilding %s %d %d' % (self.player, item, x, y)) for x, y in cs]
            s2, _ = self.run(d + 12, extra=extra)
            return sum(1 for a in s2[-1].actors.values() if a.owner == self.player and a.type == item) > \
                sum(1 for a in st.actors.values() if a.owner == self.player and a.type == item)
        if not placed(cands):
            self.lines.pop()
            print('  build %s: no valid cell' % item)
            return None
        lo, hi = 0, len(cands)       # the winner is in cands[lo:hi]; its prefix cands[:k+1] places, cands[:k] does not
        while hi - lo > 1:
            mid = (lo + hi) // 2
            if placed(cands[:mid]):
                hi = mid
            else:
                lo = mid
        x, y = cands[lo] if placed(cands[:lo + 1]) and not placed(cands[:lo]) else cands[hi - 1]
        self.add(d + 3, '@%s PlaceBuilding %s %d %d' % (self.player, item, x, y))
        print('  built %s at %d,%d tick %d' % (item, x, y, d + 3))
        return d + 4

    # ---- army ------------------------------------------------------------------------------------------------
    def attack_all(self, t, st, types=None, targets=None, only=None):
        """Every army unit goes (AttackMove) to the enemy actor nearest to it."""
        foes = targets if targets is not None else [f for f in self.foes(st) if f.type != 'wall'] or self.foes(st)
        n = 0
        for a in (self.mine(st, types) if types else self.army(st)):
            if only is not None and a.id not in only:
                continue
            best = None
            for f in foes:
                d = (f.x - a.x) ** 2 + (f.y - a.y) ** 2
                if best is None or d < best[0]:
                    best = (d, f)
            if best:
                f = best[1]
                if best[0] > (self.attack_range * 1024) ** 2 or f.type in ('harvester',):
                    self.add(t, '#%d AttackMove %d %d' % (a.id, f.cx, f.cy))
                else:
                    self.add(t, '#%d Attack #%d' % (a.id, f.id))
                n += 1
        return n

    focus = False

    def attack_focus(self, t, st, targets=None):
        """The whole army goes for ONE target: the foe nearest to the army's median position (defenders -- units and
        turrets -- first when any is within 12 cells of it). Units within attack_range of it attack it, the others
        attack-move to its cell."""
        army = self.army(st)
        foes = targets if targets is not None else [f for f in self.foes(st) if f.type != 'wall'] or self.foes(st)
        if not army or not foes:
            return 0
        xs = sorted(a.x for a in army); ys = sorted(a.y for a in army)
        mx, my = xs[len(xs) // 2], ys[len(ys) // 2]
        def d2(f): return (f.x - mx) ** 2 + (f.y - my) ** 2
        near = sorted(foes, key=d2)
        defenders = [f for f in near if (f.type in self.defender_types or f.type in self.army_types or f.type in ('fremen', 'nsfremen', 'sardaukar'))
                     and d2(f) < (12 * 1024) ** 2]
        tgt = defenders[0] if defenders else near[0]
        n = 0
        for a in army:
            if (tgt.x - a.x) ** 2 + (tgt.y - a.y) ** 2 <= (self.attack_range * 1024) ** 2 and tgt.type != 'harvester':
                self.add(t, '#%d Attack #%d' % (a.id, tgt.id))
            else:
                self.add(t, '#%d AttackMove %d %d' % (a.id, tgt.cx, tgt.cy))
            n += 1
        return n

    base_mode = False
    defend_on = False
    defend_harv = True
    defend_radius = 14
    defend_reach = 45

    def defend(self, t, st):
        """Home defence (waiting phase): enemy mobile units within 14 cells of any own building / harvester -> every army
        unit within 45 cells of the nearest such enemy attack-moves onto it."""
        assets = self.mine(st, self.BUILDINGS | ({'harvester'} if self.defend_harv else set()))
        if not assets:
            return 0
        mobile = [f for f in self.foes(st) if f.type not in ('wall',) and f.type not in self.BUILDINGS and f.type != 'harvester'
                  and f.type not in ('sietch', 'upgrade')]
        n = 0
        thr = None
        cy = self.conyard(st) or assets[0]
        for f in mobile:
            if any(max(abs(f.cx - a.cx), abs(f.cy - a.cy)) <= self.defend_radius for a in assets):
                d = (f.cx - cy.cx) ** 2 + (f.cy - cy.cy) ** 2
                if thr is None or d < thr[0]:
                    thr = (d, f)
        if thr is None:
            return 0
        f = thr[1]
        for a in self.army(st):
            if max(abs(a.cx - f.cx), abs(a.cy - f.cy)) <= self.defend_reach:
                self.add(t, '#%d AttackMove %d %d' % (a.id, f.cx, f.cy))
                n += 1
        return n
    turret_first = False
    final_type = None
    prio_types = ('construction_yard', 'heavy_factory', 'light_factory', 'barracks', 'high_tech_factory', 'starport', 'palace')

    def attack_base(self, t, st, targets=None):
        """Per unit: enemy units within 8 cells -> attack-move onto the nearest one (fight what shoots at us); otherwise the
        army's common building target (defensive structures within 12 cells of the army's median first, then production
        buildings, then the nearest building): Attack when in range, else attack-move to its cell."""
        army = self.army(st)
        foes = targets if targets is not None else [f for f in self.foes(st) if f.type != 'wall'] or self.foes(st)
        if not army or not foes:
            return 0
        mobile_types = self.army_types | {'fremen', 'nsfremen', 'sardaukar', 'mpsardaukar', 'harvester', 'raider', 'engineer', 'saboteur'}
        mobile = [f for f in foes if f.type in mobile_types and f.type != 'harvester']
        bld = [f for f in foes if f.type not in mobile_types]
        if not bld and not mobile:                     # only harvesters left: hunt them
            mobile = [f for f in foes if f.type == 'harvester']
        xs = sorted(a.x for a in army); ys = sorted(a.y for a in army)
        mx, my = xs[len(xs) // 2], ys[len(ys) // 2]
        def d2(f): return (f.x - mx) ** 2 + (f.y - my) ** 2
        tgt = None
        if bld:
            near = sorted(bld, key=d2)
            turrets = [f for f in near if f.type in self.defender_types and d2(f) < (12 * 1024) ** 2]
            prios = [f for f in near if f.type in self.prio_types]
            tgt = turrets[0] if turrets else (prios[0] if prios and d2(prios[0]) < (30 * 1024) ** 2 else near[0])
            if self.final_type and not turrets:
                fin = [f for f in near if f.type == self.final_type]
                if fin:
                    tgt = fin[0]
        n = 0
        tur = [f for f in bld if f.type in self.defender_types]
        for a in army:
            if self.turret_first:
                bt = None
                for f in tur:
                    d = (f.x - a.x) ** 2 + (f.y - a.y) ** 2
                    if d < (9 * 1024) ** 2 and (bt is None or d < bt[0]):
                        bt = (d, f)
                if bt:
                    if bt[0] <= (self.attack_range * 1024) ** 2:
                        self.add(t, '#%d Attack #%d' % (a.id, bt[1].id))
                    else:
                        self.add(t, '#%d AttackMove %d %d' % (a.id, bt[1].cx, bt[1].cy))
                    n += 1
                    continue
            best = None
            for f in mobile:
                d = (f.x - a.x) ** 2 + (f.y - a.y) ** 2
                if d < (8 * 1024) ** 2 and (best is None or d < best[0]):
                    best = (d, f)
            if best:
                self.add(t, '#%d AttackMove %d %d' % (a.id, best[1].cx, best[1].cy)); n += 1
            elif tgt is not None:
                if (tgt.x - a.x) ** 2 + (tgt.y - a.y) ** 2 <= (self.attack_range * 1024) ** 2:
                    self.add(t, '#%d Attack #%d' % (a.id, tgt.id))
                else:
                    self.add(t, '#%d AttackMove %d %d' % (a.id, tgt.cx, tgt.cy))
                n += 1
            elif mobile:
                f = min(mobile, key=d2)
                self.add(t, '#%d AttackMove %d %d' % (a.id, f.cx, f.cy)); n += 1
        return n

    defender_types = {'medium_gun_turret', 'large_gun_turret', 'gun_turret', 'rocket_turret'}

    def won(self, err_or_state):
        return False


def parse_trace(path, keep=None):
    """List of State, one per traced tick. keep: only parse these line kinds ('Q'...) besides T."""
    sts = []
    cur = None
    kinds = set(keep) if keep else None
    with open(path) as f:
        for line in f:
            k = line[0]
            if k == 'T':
                p = line.split()
                cur = State(); cur.tick = int(p[1]); sts.append(cur)
                continue
            if cur is None:
                continue
            if kinds is not None and k not in kinds:
                continue
            if k == 'A':
                m = A_RE.match(line)
                if m:
                    cur.actors[int(m.group(1))] = Actor(m)
            elif k == 'P':
                p = line.split()
                # names with spaces: the last five fields are numbers
                cur.cash[' '.join(p[1:-5])] = tuple(int(v) for v in p[-5:])
            elif k == 'Q':
                p = line.split()
                cur.queues.append((' '.join(p[1:-7]), p[-7], p[-6], int(p[-5]), int(p[-4]), int(p[-3]), int(p[-2]), int(p[-1])))
            elif k == 'W':
                p = line.split()
                cur.wins[' '.join(p[1:-1])] = p[-1]
            elif k == 'O':
                cur.objectives.append(line.strip())
    return sts


def _drive(self, t, tmax, produce, step=200, attack_from=0, attack_types=None, targets_fn=None, quiet=False,
           stage=None, stage_radius=8, stage_frac=0.8, stage_timeout=2500, min_army=0):
    """Main loop: at every `step` ticks read the state, add production (produce(t, st) -> list of "item count")
    and attack orders. With `stage` (cell x, y) the army first gathers there (until stage_frac of it is within
    stage_radius cells, or stage_timeout ticks passed, and it has min_army units), then attacks as a blob.
    Returns the tick the player won at, or None."""
    phase = 'wait'
    t_stage = None
    while t < tmax:
        st, err = self.now(t + 1)
        if st.wins.get(self.player) == 'Won':
            return st.tick
        if st.wins.get(self.player) == 'Lost':
            print('  LOST at', st.tick)
            return None
        for item in produce(t, st):
            self.add(t, '@%s StartProduction %s' % (self.player, item))
        n = 0
        army = self.army(st)
        if t >= attack_from and phase == 'wait':
            phase = 'stage' if stage else 'assault'
            t_stage = t
        if phase == 'stage':
            near = sum(1 for a in army if max(abs(a.cx - stage[0]), abs(a.cy - stage[1])) <= stage_radius)
            if (army and near >= stage_frac * len(army) and len(army) >= min_army) or t - t_stage > stage_timeout:
                phase = 'assault'
                print('  assault at', t, 'army', len(army), 'at stage', near)
            else:
                for a in army:
                    self.add(t, '#%d AttackMove %d %d' % (a.id, stage[0], stage[1]))
                    n += 1
        if phase == 'assault':
            n = (self.attack_base(t, st, targets=targets_fn(st) if targets_fn else None) if self.base_mode else
                 self.attack_focus(t, st, targets=targets_fn(st) if targets_fn else None) if self.focus else
                 self.attack_all(t, st, types=attack_types, targets=targets_fn(st) if targets_fn else None))
        if not quiet:
            print('  t=%d %s cash=%s army=%d foes=%d orders=%d' % (t, phase, st.cash.get(self.player, ('?',))[0], len(army),
                                                                  len(self.foes(st)), n))
        t += step
    st, _ = self.now(tmax)
    return st.tick if st.wins.get(self.player) == 'Won' else None


Ctl.drive = _drive


def main(c, builds, units, attack_from, tmax, step=200, prod_from=None, prod_until=None, attack_types=None,
         out=None, targets_fn=None, gap=10, power_margin=None, **drive_kw):
    """Typical controller: base by trial, `units` ({item: count} queued every `step` ticks from prod_from),
    attack orders from attack_from. Writes native/tests/world/orders-harkonnen-<map>-win.txt on a win."""
    cfg = eval(os.environ.get('CFG', '{}'))      # experiments: CFG="{'units': {...}, 'min_army': 80}"
    builds = cfg.pop('builds', builds); units = cfg.pop('units', units); attack_from = cfg.pop('attack_from', attack_from)
    tmax = cfg.pop('tmax', tmax); step = cfg.pop('step', step); prod_from = cfg.pop('prod_from', prod_from)
    c.focus = cfg.pop('focus', c.focus); c.base_mode = cfg.pop('base_mode', c.base_mode); c.defend_on = cfg.pop('defend', c.defend_on); c.defend_harv = cfg.pop('defend_harv', c.defend_harv); c.defend_radius = cfg.pop('defend_radius', c.defend_radius); c.defend_reach = cfg.pop('defend_reach', c.defend_reach); c.turret_first = cfg.pop('turret_first', c.turret_first); c.final_type = cfg.pop('final_type', c.final_type); c.attack_range = cfg.pop('attack_range', c.attack_range)
    power_margin = cfg.pop('power_margin', power_margin)
    drive_kw.update(cfg)
    c.army_types = set(attack_types or ['light_inf', 'trooper', 'trike', 'quad', 'combat_tank_h', 'siege_tank',
                                         'missile_tank', 'devastator', 'sardaukar', 'mpsardaukar', 'fremen'])
    t = 10
    st0, _ = c.now(2)
    if c.conyard(st0) is None:                    # an MCV start: deploy it (Transforms), wait for the construction yard
        mcv = c.mine(st0, ('mcv',))
        if not mcv:
            print('FAIL: no construction yard and no mcv')
            return None
        m0 = mcv[0]
        found = None
        # deploying where the mcv stands aborts natively when units block the footprint (ClearBlockersOrders is not
        # ported): move it to a free cell first (trial over the cells around, on a plain re-running Ctl), then deploy
        probe = c if not hasattr(c, 'cmd') else Ctl(c.map, difficulty=c.head[0].split()[-1], player=c.player)
        offs = [(dx, dy) for r in (0, 3, 4, 5, 6) for dx in range(-r, r + 1) for dy in range(-r, r + 1) if max(abs(dx), abs(dy)) == r]
        for dx, dy in offs:
            probe.lines = []
            if (dx, dy) != (0, 0):
                probe.add(10, '#%d Move %d %d' % (m0.id, m0.cx + dx, m0.cy + dy))
            td = 10 if (dx, dy) == (0, 0) else 10 + 40 + 40 * max(abs(dx), abs(dy))
            probe.add(td, '#%d DeployTransform' % m0.id)
            try:
                for tt in range(td + 40, td + 1500, 20):
                    stx, _ = probe.now(tt)
                    if probe.conyard(stx) is not None:
                        found = tt + 10
                        break
            except IndexError:
                found = None          # aborted
            if found:
                break
        if not found:
            print('FAIL: the mcv did not deploy')
            return None
        if probe is not c:
            for tt, ss in list(probe.lines):
                c.add(tt, ss)
        t = found
        if hasattr(c, 'cmd'):
            c.run_to(t)
        print('  mcv deployed, conyard at tick', t)
    for b in builds:
        if isinstance(b, str) and b.startswith('upgrade.'):     # an Upgrade-queue item: no placement
            c.add(t, '@%s StartProduction %s 1' % (c.player, b))
            continue
        if power_margin is not None and (b if isinstance(b, str) else b[0]) != 'wind_trap':
            st0, _ = c.now(t + 1)
            pv = st0.cash.get(c.player, (0, 0, 0, 0, 0))
            if pv[3] < pv[4] + power_margin:          # not enough power for the next building: a wind trap first
                nt0 = c.build(t, 'wind_trap')
                if nt0 is not None:
                    t = nt0 + gap
        if isinstance(b, tuple):
            nt = c.build(t, b[0], **b[1])
            b = b[0]
        else:
            nt = c.build(t, b)
        if nt is None:
            print('FAIL: base', b)
            return None
        t = nt + gap
    prod_from = prod_from if prod_from is not None else t

    def produce(tt, st):
        if tt < prod_from or (prod_until is not None and tt > prod_until):
            return []
        out = []
        for k, v in units.items():          # top up: at most 2 batches' worth of the item queued
            queued = sum(1 for q in st.queues if q[0] == c.player and q[2] == k)
            if queued < v:
                out.append('%s %d' % (k, v))
        return out
    w = c.drive(t, tmax, produce, step=step, attack_from=attack_from, attack_types=None, targets_fn=targets_fn, **drive_kw)
    print('WIN at', w)
    if w is None:
        try:
            stf, _ = c.now(c.tick if hasattr(c, 'cmd') else tmax)
            import collections
            print('  left: ' + str(dict(collections.Counter((f.owner, f.type) for f in c.foes(stf) if f.type != 'wall'))))
        except Exception as e:
            print('  (no final state: %s)' % e)
    if w is not None:
        out = out or os.path.join(NATIVE, 'tests', 'world', 'orders-harkonnen-%s-win%s.txt' % (c.map, ('-' + c.tag) if c.tag else ''))
        c.lines = [(tt, s) for tt, s in c.lines if tt <= w + 1]
        c.comments = ['Harkonnen win (controllers/harkonnen/%s.py): base by trial (%s); units %s queued every %d ticks; from %d every %d ticks '
                      'all units attack-move to the enemy actor nearest to them.' %
                      (c.map, ','.join(b[0] if isinstance(b, tuple) else b for b in builds),
                       ','.join('%s:%d' % kv for kv in units.items()), step, attack_from, step)]
        c.write(out)
        print('wrote', out, 'win tick', w)
    return w
