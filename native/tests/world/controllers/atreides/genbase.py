"""Generic win-order generator for the Atreides missions (native simworld as the oracle; the result is then
verified against the real OpenRA with WorldHarness, native/tests/world/controllers/verify.sh).

A mission config (controllers/<map>.py) defines CFG:
  map      pack dir name below D2K_OUT ("01b")
  tag      output name: native/tests/world/orders-<tag>-win.txt
  player   our player ("Atreides");  enemies: players to attack
  difficulty  lobby line
  builds   [(building type, count-of-attempt-radius)] placed in order around the construction yard
  units    [(unit type, count, tick)] StartProduction orders issued at the tick
  attack_from, attack_every, max_ticks  army control
Run: python3 genbase.py <cfg module> [--ticks N]
"""
import importlib
import os
import sys

import lib

OUT = os.path.join(lib.NATIVE, 'tests', 'world')


def spiral(cx, cy, r):
    cells = []
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            cells.append((dx * dx + dy * dy, cx + dx, cy + dy))
    cells.sort()
    return [(x, y) for _, x, y in cells]


class Gen:
    def __init__(self, cfg):
        self.c = cfg
        self.player = cfg['player']
        self.lines = []   # (tick, text)
        self.header = list(cfg.get('header', []))
        self.n = 0

    def orders_file(self, extra=()):
        path = os.path.join(lib.TMP, self.c['tag'] + '.orders')
        os.makedirs(lib.TMP, exist_ok=True)
        allv = sorted(self.lines + list(extra), key=lambda t: t[0])  # stable
        with open(path, 'w') as f:
            for h in self.header:
                f.write('# ' + h + '\n')
            f.write('lobby difficulty %s\n' % self.c.get('difficulty', 'easy'))
            for t, l in allv:
                f.write('%d %s\n' % (t, l))
        if not extra and self.final and self.lines:
            import shutil
            shutil.copyfile(path, self.final)  # progress is never lost
        return path

    def run(self, ticks, extra=(), tfrom=None):
        self.n += 1
        tr = lib.run(self.c['map'], self.orders_file(extra), ticks, tag=self.c['tag'], lua=True, trace_from=(ticks - 2 if tfrom is None else tfrom))
        return lib.parse_last(tr), tr

    def build_all(self):
        c = self.c
        p = self.player
        t = c.get('build_start', 10)
        for ln in c.get('pre', []):
            self.lines.append(ln)
        for (tick, utype, cnt) in c.get('units', []):
            self.lines.append((tick, '@%s StartProduction %s %d' % (p, utype, cnt)))
        # the construction yard cell
        s, _ = self.run(c.get('cy_wait', 2) + 2)
        cy = [a for a in s.of(p, ('construction_yard',)).values()][0]
        cell = (cy[2] // 1024, cy[3] // 1024)
        placed = []
        if c.get('park'):
            for i, a in s.of(p).items():
                if a[0] in self.UNITS and a[0] not in ('mcv',):
                    self.lines.append((5, '#%d Move %d %d' % (i, c['park'][0], c['park'][1])))
        for ent in c['builds']:
            btype, hint = (ent, []) if isinstance(ent, str) else (ent[0], list(ent[1:]))
            self.lines.append((t, '@%s StartProduction %s 1' % (p, btype)))
            # find the tick the item is done: run until the queue shows it done
            done = None
            horizon = t + 400
            while done is None:
                horizon += 400
                s, tr = self.run(horizon, tfrom=t)
                done = self.done_tick(tr, btype, t)
                if horizon > t + 6000:
                    raise SystemExit('build %s never done' % btype)
            ok = False
            s0, _ = self.run(done + 1)
            base_n = len(s0.of(p, (btype,)))
            for (x, y) in hint + spiral(cell[0] + 1, cell[1] + 1, c.get('radius', 14)):
                trial = [(done + 1, '@%s PlaceBuilding %s %d %d' % (p, btype, x, y))]
                s, tr = self.run(done + 14, extra=trial, tfrom=done)
                ids = {i for i, a in s.of(p, (btype,)).items()}
                if btype.startswith('concrete'):
                    good = self.count_c(tr) > 0
                else:
                    good = len(ids) > base_n
                if good:
                    self.lines.append(trial[0])
                    placed.append(btype)
                    self.last_place = done + 1
                    print('placed %s at %d %d tick %d' % (btype, x, y, done))
                    ok = True
                    break
            if not ok:
                print('no cell for %s: the base stops growing here' % btype)
                return
            t = done + 10

    cbase = 0
    cyc = {}
    resume = 0
    final = None
    last_place = 0

    def count_c(self, trace):
        n = 0
        with open(trace, 'r', errors='replace') as f:
            for line in f:
                if line.startswith('C '):
                    n += 1
        return n

    def done_tick(self, trace, btype, t0):
        """First tick >= t0 at which the player's Building queue shows btype done."""
        cur = None
        with open(trace, 'r', errors='replace') as f:
            for line in f:
                if line.startswith('T '):
                    cur = int(line.split()[1])
                elif cur is not None and cur >= t0 and line.startswith('Q %s ' % self.player):
                    q = line.split()
                    if q[3] == btype and q[8] == '1':
                        return cur
        return None

    def army(self):
        c = self.c
        p = self.player
        t = max(c['attack_from'], self.last_place + 5, self.sim.tick if hasattr(self, 'sim') else 0)
        every = c.get('attack_every', 200)
        enemies = set(c['enemies'])
        skip = set(c.get('skip_types', ()))
        combat_skip = set(c.get('non_combat', ('harvester', 'mcv', 'carryall', 'construction_yard')))
        won = None
        while t <= c['max_ticks']:
            s, tr = self.run(t)
            if s.win.get(p) == 'Won':
                won = s.tick
                break
            foes = [(a[2] // 1024, a[3] // 1024) for i, a in s.actors.items()
                    if a[1] in enemies and a[0] not in skip and a[0] not in c.get('ignore_targets', ())]
            if not foes:
                t += every
                continue
            for i, a in s.of(p).items():
                if a[0] in combat_skip or a[0] in c.get('buildings_skip', ()) or not self.is_unit(a[0]):
                    continue
                mx, my = a[2] // 1024, a[3] // 1024
                f = min(foes, key=lambda q: (q[0] - mx) ** 2 + (q[1] - my) ** 2)
                self.lines.append((t, '#%d AttackMove %d %d' % (i, f[0], f[1])))
            t += every
        return won

    def topup_step(self, s, t):
        """Keep `keep` items of each configured queue (topup specs) so production never idles."""
        p = self.player
        for spec in self.c.get('topup', []):
            if t < spec.get('start', 0):
                continue
            n_q = sum(1 for q in s.queue if q[0] == p and q[1] == spec['queue'])
            for _ in range(spec['keep'] - n_q):
                k = self.cyc.get(spec['queue'], 0)
                self.cyc[spec['queue']] = k + 1
                ty = spec['cycle'][k % len(spec['cycle'])]
                if t < spec.get('from_tick', {}).get(ty, 0):
                    ty = spec['cycle'][-1]
                self.lines.append((t, '@%s StartProduction %s 1' % (p, ty)))

    def policy(self):
        pass_ = 0
        """Defend / stage / attack: units within `defend_radius` of the construction yard's cell go for threats, otherwise
        gather at `stage` until `attack_size` combat units (or tick `attack_from`) exist, then everything attack-moves on the
        enemy nearest to the army's centre every `attack_every` ticks."""
        c = self.c
        p = self.player
        enemies = set(c['enemies'])
        every = c.get('attack_every', 200)
        t = max(c['attack_from_min'] if 'attack_from_min' in c else 0, self.last_place + 5, self.sim.tick if hasattr(self, 'sim') else 0)
        won = None
        attacking = False
        sent = set()
        if self.resume:
            t = self.resume
            attacking = True
        combat_skip = set(c.get('non_combat', ('harvester', 'mcv', 'carryall', 'construction_yard')))
        while t <= c['max_ticks']:
            if hasattr(self, 'sim'):
                t = max(t, self.sim.tick)
            s, tr = self.run(t)
            if s.win.get(p) == 'Won':
                won = s.tick
                break
            mine = {i: a for i, a in s.of(p).items() if a[0] in self.UNITS and a[0] not in combat_skip}
            self.topup_step(s, t)
            if not mine:
                print('army dead at', t)
                break
            hq = [s.cell(a) for a in s.of(p).values() if a[0] in ('construction_yard',)]
            hq = hq[0] if hq else c['stage']
            stage = (hq[0] + c['stage_off'][0], hq[1] + c['stage_off'][1]) if c.get('stage_off') else c['stage']
            foes = [(i, s.cell(a)) for i, a in s.actors.items()
                    if a[1] in enemies and a[0] not in c.get('ignore_targets', ('wall',))]
            if not foes:
                t += every
                continue
            threats = [q for _, q in foes if (q[0] - hq[0]) ** 2 + (q[1] - hq[1]) ** 2 <= c.get('defend_radius', 16) ** 2]
            if not attacking and (len(mine) >= c.get('attack_size', 99) or t >= c.get('attack_from', 10 ** 9)):
                attacking = True
                print('attack starts at', t, 'units', len(mine))
            cells = [s.cell(a) for a in mine.values()]
            cx = sum(q[0] for q in cells) // len(cells)
            cy = sum(q[1] for q in cells) // len(cells)
            wave = c.get('wave')
            staged = [i for i in mine if i not in sent]
            launch = bool(wave) and attacking and not threats and len(staged) >= wave
            if (t // every) % 10 == 0:
                print('t', t, 'units', len(mine), 'staged', len(staged), 'threats', len(threats), 'attacking', attacking, 'sent', len(sent))
            if launch:
                print('launch wave at', t, len(staged))
                sent.update(staged)
                scells = [s.cell(mine[i]) for i in staged]
                sx = sum(q[0] for q in scells) // len(scells)
                sy = sum(q[1] for q in scells) // len(scells)
            for i, a in mine.items():
                m = s.cell(a)
                if wave and attacking and not threats and i not in sent:
                    if (m[0] - stage[0]) ** 2 + (m[1] - stage[1]) ** 2 > 36 and not a[6]:
                        self.lines.append((t, '#%d Move %d %d' % (i, stage[0], stage[1])))
                    continue
                if wave and attacking and not threats and i in sent and a[6] and i not in staged:
                    continue  # busy: leave it
                if threats:
                    tgt = min(threats, key=lambda q: (q[0] - m[0]) ** 2 + (q[1] - m[1]) ** 2)
                    self.lines.append((t, '#%d AttackMove %d %d' % (i, tgt[0], tgt[1])))
                elif attacking:
                    tid, tgt = min(foes, key=lambda q: (q[1][0] - (sx if launch and i in staged else cx)) ** 2 + (q[1][1] - (sy if launch and i in staged else cy)) ** 2)
                    if c.get('direct') and (tgt[0] - m[0]) ** 2 + (tgt[1] - m[1]) ** 2 <= c['direct'] ** 2:
                        self.lines.append((t, '#%d Attack #%d' % (i, tid)))
                    else:
                        self.lines.append((t, '#%d AttackMove %d %d' % (i, tgt[0], tgt[1])))
                elif (m[0] - stage[0]) ** 2 + (m[1] - stage[1]) ** 2 > 36 and not a[6]:
                    self.lines.append((t, '#%d Move %d %d' % (i, stage[0], stage[1])))
            t += c.get('idle_every', every) if (not attacking and not threats) else every
        return won

    UNITS = ('light_inf', 'trooper', 'engineer', 'fremen', 'sardaukar', 'trike', 'quad', 'combat_tank_a',
             'siege_tank', 'missile_tank', 'sonic_tank', 'saboteur', 'raider', 'combat_tank_h', 'combat_tank_o',
             'devastator', 'deviator', 'ornithopter', 'grenadier', 'thumper', 'mcv', 'harvester', 'carryall',
             'flame_tank')

    def is_unit(self, t):
        return t in self.UNITS


def main():
    cfgname = sys.argv[1]
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    cfg = importlib.import_module(cfgname).CFG
    g = Gen(cfg)
    final = os.path.join(OUT, 'orders-%s-win.txt' % cfg['tag'])
    g.final = final
    if '--resume' in sys.argv:
        g.resume = int(sys.argv[sys.argv.index('--resume') + 1])
        for ln in open(sys.argv[sys.argv.index('--from') + 1] if '--from' in sys.argv else final):
            if ln[0].isdigit() and int(ln.split()[0]) < g.resume:
                tk, rest = ln.rstrip('\n').split(' ', 1)
                g.lines.append((int(tk), rest))
        cfg['max_ticks'] = int(sys.argv[sys.argv.index('--max') + 1]) if '--max' in sys.argv else cfg['max_ticks']
    else:
        g.build_all()
    won = None
    try:
        won = g.policy() if cfg.get('policy') else g.army() if cfg['attack_from'] < 99999 else None
    finally:
        pass
    with open(final, 'w') as f:
        for h in g.header:
            f.write('# ' + h + '\n')
        f.write('lobby difficulty %s\n' % cfg.get('difficulty', 'easy'))
        for t, l in sorted(g.lines, key=lambda x: x[0]):
            f.write('%d %s\n' % (t, l))
    print('won at', won, 'runs', g.n, '->', final)


if __name__ == '__main__':
    main()
