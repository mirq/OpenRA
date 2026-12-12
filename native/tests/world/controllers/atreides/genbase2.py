"""genbase2.py -- genbase.py on ONE simulation pass (openra_native --simworld --interactive).

Same configs (a<map>.py) and the same policy() as genbase.py, but the sim is not restarted from tick 0 for every trial:
orders are sent to the running process ("order <line>", "run N", "canplace <player> <type> <x> <y>", see main.cpp
RunSimWorldInteractive) and the state of the last tick is read from its trace. Building cells are chosen with `canplace`
(terrain, footprint, base distance), the placement is checked after a few ticks (a unit standing on the cells refuses
it silently; the finished item stays in the queue, so the next candidate is tried). Every order sent is also written to
native/tests/world/orders-<tag>-win.txt, the file that verify.sh replays natively and in C#.

  python3 genbase2.py a07 [--max N]
"""
import importlib
import os
import subprocess
import sys

import genbase
import lib


class Sink(list):
    """The order list of genbase.Gen: appending an order sends it to the simulation as well."""

    def __init__(self, sim):
        super().__init__()
        self.sim = sim

    def append(self, item):
        super().append(item)
        self.sim.order(item[0], item[1])


class Sim:
    def __init__(self, mapname, tag):
        self.trace = os.path.join(lib.TMP, tag + '.i.n')
        os.makedirs(lib.TMP, exist_ok=True)
        cmd = [lib.EXE, '--simworld', '--interactive', '--lua', '--pack', os.path.join(lib.D2K_OUT, mapname, 'mission.pack'),
               '--trace', self.trace]
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                                  cwd=os.path.join(lib.NATIVE, 'build', 'linux'))
        self.tick = 0

    def cmd(self, line):
        self.p.stdin.write(line + '\n')
        self.p.stdin.flush()
        out = []
        while True:
            r = self.p.stdout.readline()
            if not r:
                raise SystemExit('simulation process died')
            r = r.strip()
            if r == 'ok':
                return out
            out.append(r)

    def order(self, tick, text):
        assert tick >= self.tick, 'order in the past: %d < %d (%s)' % (tick, self.tick, text)
        self.cmd('order %d %s' % (tick, text))

    def run(self, ticks):
        if ticks > self.tick:
            self.cmd('run %d' % ticks)
            self.tick = ticks
        return lib.parse_last(self.trace)

    def canplace(self, player, btype, x, y):
        return self.cmd('canplace %s %s %d %d' % (player, btype, x, y))[0] == '1'

    def close(self):
        try:
            self.p.stdin.write('quit\n')
            self.p.stdin.flush()
            self.p.wait(timeout=20)
        except Exception:
            self.p.kill()


class Gen2(genbase.Gen):
    def __init__(self, cfg):
        super().__init__(cfg)
        self.sim = Sim(cfg['map'], cfg['tag'])
        self.lines = Sink(self.sim)

    def run(self, ticks, extra=(), tfrom=None):
        return self.sim.run(ticks), self.sim.trace

    def build_all(self):
        c = self.c
        p = self.player
        sim = self.sim
        for ln in c.get('pre', []):
            self.lines.append(ln)
        for (tick, utype, cnt) in c.get('units', []):
            self.lines.append((tick, '@%s StartProduction %s %d' % (p, utype, cnt)))
        s, _ = self.run(c.get('cy_wait', 2) + 2)
        cy = list(s.of(p, ('construction_yard',)).values())[0]
        cell = (cy[2] // 1024, cy[3] // 1024)
        if c.get('park'):
            for i, a in s.of(p).items():
                if a[0] in self.UNITS and a[0] not in ('mcv',):
                    self.lines.append((sim.tick, '#%d Move %d %d' % (i, c['park'][0], c['park'][1])))
        t = max(c.get('build_start', 10), sim.tick)
        for ent in c['builds']:
            btype, hint = (ent, []) if isinstance(ent, str) else (ent[0], list(ent[1:]))
            if t > sim.tick:
                self.run(t)
            cands = [(x, y) for (x, y) in hint + genbase.spiral(cell[0] + 1, cell[1] + 1, c.get('radius', 26))
                     if sim.canplace(p, btype, x, y)]
            if not cands:
                print('no valid cell for %s now: skipped' % btype)
                continue
            self.lines.append((max(t, sim.tick), '@%s StartProduction %s 1' % (p, btype)))
            # step until the Building queue shows btype done
            done = False
            for _ in range(400):
                s, _ = self.run(sim.tick + 50)
                self.topup_step(s, sim.tick)
                if any(q[0] == p and q[1] == 'Building' and q[2] == btype and q[5] for q in s.queue):
                    done = True
                    break
            if not done:
                print('build %s never done: the base stops growing here' % btype)
                return
            base_n = len(s.of(p, (btype,)))
            placed = False
            tried = 0
            for (x, y) in cands:
                if not sim.canplace(p, btype, x, y):
                    continue
                tried += 1
                self.lines.append((sim.tick, '@%s PlaceBuilding %s %d %d' % (p, btype, x, y)))
                s, _ = self.run(sim.tick + 14)
                self.topup_step(s, sim.tick)
                if btype.startswith('concrete'):
                    good = True
                else:
                    good = len(s.of(p, (btype,))) > base_n
                if good:
                    print('placed %s at %d %d tick %d' % (btype, x, y, sim.tick))
                    placed = True
                    break
                if tried > 60:
                    break
            if not placed:
                print('no cell for %s: the base stops growing here' % btype)
                return
            self.last_place = sim.tick
            t = sim.tick + 10


def main():
    cfgname = sys.argv[1]
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    cfg = importlib.import_module(cfgname).CFG
    if '--tag' in sys.argv:
        cfg['tag'] = sys.argv[sys.argv.index('--tag') + 1]
    if '--max' in sys.argv:
        cfg['max_ticks'] = int(sys.argv[sys.argv.index('--max') + 1])
    g = Gen2(cfg)
    final = os.path.join(genbase.OUT, 'orders-%s-win.txt' % cfg['tag'])
    try:
        g.build_all()
        won = g.policy() if cfg.get('policy') else g.army()
    finally:
        with open(final, 'w') as f:
            for h in g.header:
                f.write('# ' + h + '\n')
            f.write('lobby difficulty %s\n' % cfg.get('difficulty', 'easy'))
            for t, l in sorted(g.lines, key=lambda x: x[0]):
                f.write('%d %s\n' % (t, l))
        g.sim.close()
    print('won at', won, '->', final)


if __name__ == '__main__':
    main()
