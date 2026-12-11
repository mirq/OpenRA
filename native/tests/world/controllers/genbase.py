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
        return path

    def run(self, ticks, extra=()):
        self.n += 1
        tr = lib.run(self.c['map'], self.orders_file(extra), ticks, tag=self.c['tag'], lua=True)
        return lib.parse_last(tr), tr

    def build_all(self):
        c = self.c
        p = self.player
        t = c.get('build_start', 10)
        # the construction yard cell
        s, _ = self.run(2)
        cy = [a for a in s.of(p, ('construction_yard',)).values()][0]
        cell = (cy[2] // 1024, cy[3] // 1024)
        placed = []
        for ent in c['builds']:
            btype, hint = (ent, []) if isinstance(ent, str) else (ent[0], list(ent[1:]))
            self.lines.append((t, '@%s StartProduction %s 1' % (p, btype)))
            # find the tick the item is done: run until the queue shows it done
            done = None
            horizon = t + 400
            while done is None:
                horizon += 400
                s, tr = self.run(horizon)
                done = self.done_tick(tr, btype, t)
                if horizon > t + 6000:
                    raise SystemExit('build %s never done' % btype)
            ok = False
            for (x, y) in hint + spiral(cell[0] + 1, cell[1] + 1, c.get('radius', 9)):
                trial = [(done + 1, '@%s PlaceBuilding %s %d %d' % (p, btype, x, y))]
                s, tr = self.run(done + 14, extra=trial)
                ids = {i for i, a in s.of(p, (btype,)).items()}
                if btype.startswith('concrete'):
                    good = self.count_c(tr) > self.cbase
                    if good:
                        self.cbase = self.count_c(tr)
                else:
                    good = len(ids) > sum(1 for q in placed if q == btype)
                if good:
                    self.lines.append(trial[0])
                    placed.append(btype)
                    self.last_place = done + 1
                    print('placed %s at %d %d tick %d' % (btype, x, y, done))
                    ok = True
                    break
            if not ok:
                raise SystemExit('no cell for %s' % btype)
            t = done + 10

    cbase = 0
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
        for (utype, cnt, tick) in c.get('units', []):
            self.lines.append((tick, '@%s StartProduction %s %d' % (p, utype, cnt)))
        t = max(c['attack_from'], self.last_place + 5)
        every = c.get('attack_every', 200)
        enemies = set(c['enemies'])
        skip = set(c.get('skip_types', ()))
        combat_skip = set(c.get('non_combat', ('harvester', 'mcv', 'carryall', 'construction_yard')))
        won = None
        while t <= c['max_ticks']:
            s, tr = self.run(t)
            if s.win.get(p) == 'Won':
                won = lib.first_win(tr, p)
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
    g.build_all()
    won = g.army()
    final = os.path.join(OUT, 'orders-%s-win.txt' % cfg['tag'])
    with open(final, 'w') as f:
        for h in g.header:
            f.write('# ' + h + '\n')
        f.write('lobby difficulty %s\n' % cfg.get('difficulty', 'easy'))
        for t, l in sorted(g.lines, key=lambda x: x[0]):
            f.write('%d %s\n' % (t, l))
    print('won at', won, 'runs', g.n, '->', final)


if __name__ == '__main__':
    main()
