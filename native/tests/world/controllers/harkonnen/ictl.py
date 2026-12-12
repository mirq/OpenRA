#!/usr/bin/env python3
"""Interactive variant of ctl.py: ONE native process (openra_native --simworld --interactive --lua), orders are sent as they
are decided and the world only ever runs forward (ctl.py re-simulates from tick 0 for every look). Placement uses the
engine's own CanPlaceBuilding ("canplace"). Same strategy helpers (attack_all / attack_focus / attack_base, army_types ...)
as ctl.py: ICtl derives from Ctl and overrides the orders / running / building / drive parts.

Orders accepted by the world stay in self.lines (the order file); StartProduction orders the world refuses are dropped.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ctl as _c
from ctl import *  # noqa: F401,F403  (Ctl, parse_trace, main helpers, TMP, EXE, D2K_OUT, ...)


class ICtl(_c.Ctl):
    def __init__(self, mapname, difficulty='easy', player='Harkonnen', enemies=(), packdir=None, lobby=()):
        _c.Ctl.__init__(self, mapname, difficulty, player, enemies, packdir, lobby)
        base = '%s%s' % (mapname, self.tag)
        self.trace = os.path.join(TMP, 'i-%s.trace' % base)
        self.lobbyf = os.path.join(TMP, 'i-%s.lobby' % base)
        self.errpath = os.path.join(TMP, 'i-%s.err' % base)
        with open(self.lobbyf, 'w') as f:
            f.write('\n'.join(self.head) + '\n')
        self.err = open(self.errpath, 'w')
        self.errpos = 0
        self.proc = subprocess.Popen([EXE, '--simworld', '--interactive', '--lua', '--pack', self.pack, '--orders', self.lobbyf,
                                      '--trace', self.trace], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.err,
                                     universal_newlines=True, cwd=TMP)
        self.tick = 0
        self.pending = []      # '@' orders sent since the last run (checked against the refusals)
        self.last = None

    # ---- process ---------------------------------------------------------------------------------------------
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

    def close(self):
        try:
            self.proc.stdin.write('quit\n')
            self.proc.stdin.flush()
            self.proc.wait(timeout=10)
        except Exception:
            self.proc.kill()

    def add(self, tick, text):
        tick = max(tick, self.tick)
        self.lines.append((tick, text))
        self.cmd('order %d %s' % (tick, text))
        if text.startswith('@'):
            self.pending.append((tick, text))

    def run_to(self, n):
        """Runs to tick n (the state of tick n-1 comes back); refused '@' orders are dropped from the file."""
        if n > self.tick:
            self.cmd('run %d' % n)
            self.tick = n
        elif n == self.tick and self.last is not None and not self.pending:
            return self.last
        self.err.flush()
        with open(self.errpath) as f:
            f.seek(self.errpos)
            ref = [l.rstrip('\n') for l in f.readlines() if l.startswith('orders:')]
            self.errpos = f.tell()
        for t, txt in self.pending:
            p = (txt.split() + ['', '', ''])[:3]
            pat = 'orders: %s %s %s refused' % (p[0], p[1], p[2])
            if pat in ref:
                ref.remove(pat)
                self.lines.remove((t, txt))
        self.pending = []
        sts = parse_trace(self.trace)
        self.last = sts[-1] if sts else None
        return self.last

    def run(self, ticks, trace_from=None, extra=None, keep=None):      # Ctl API compatibility (forward only)
        return [self.run_to(ticks)], ''

    def now(self, ticks, extra=None):
        return self.run_to(ticks), ''

    # ---- building --------------------------------------------------------------------------------------------
    def can_place(self, item, x, y):
        return self.cmd('canplace %s %s %d %d' % (self.player, item, x, y))[0] == '1'

    def build(self, t, item, mindist=2, maxcand=400, around=None, maxr=14, wait=4000):
        """StartProduction at t (or now), run until done, place at the first cell CanPlaceBuilding accepts.
        Returns the tick after placing (None: failed)."""
        t = max(t, self.tick)
        self.add(t, '@%s StartProduction %s 1' % (self.player, item))
        st = self.run_to(t + 2)
        end = t + wait
        while True:
            done = any(q[0] == self.player and q[2] == item and q[7] == 1 for q in st.queues)
            if done:
                break
            if self.tick >= end or st.wins.get(self.player) in ('Won', 'Lost'):
                print('  build %s: not done within %d ticks of %d' % (item, wait, t))
                return None
            st = self.run_to(self.tick + 20)
        for x, y in self.candidates(st, around=around, mindist=mindist, maxr=maxr)[:maxcand]:
            if self.can_place(item, x, y):
                self.add(self.tick, '@%s PlaceBuilding %s %d %d' % (self.player, item, x, y))
                st2 = self.run_to(self.tick + 4)
                print('  built %s at %d,%d tick %d' % (item, x, y, self.tick - 4))
                return self.tick
        print('  build %s: no valid cell' % item)
        return None


def _idrive(self, t, tmax, produce, step=200, attack_from=0, attack_types=None, targets_fn=None, quiet=False,
            stage=None, stage_radius=8, stage_frac=0.8, stage_timeout=2500, min_army=0):
    phase = 'wait'
    t_stage = None
    t = max(t, self.tick)
    while t < tmax:
        st = self.run_to(t + 1)
        if st is None:
            print('  native stopped (unported path?) at', t)
            return None
        if st.wins.get(self.player) == 'Won':
            return st.tick
        if st.wins.get(self.player) == 'Lost':
            print('  LOST at', st.tick)
            return None
        for item in produce(t, st):
            self.add(t + 1, '@%s StartProduction %s' % (self.player, item))
        n = 0
        army = self.army(st)
        if phase == 'wait' and self.defend_on:
            n = self.defend(t + 1, st)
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
                    self.add(t + 1, '#%d AttackMove %d %d' % (a.id, stage[0], stage[1]))
                    n += 1
        if phase == 'assault':
            tg = targets_fn(st) if targets_fn else None
            if self.base_mode:
                n = self.attack_base(t + 1, st, targets=tg)
            elif self.focus:
                n = self.attack_focus(t + 1, st, targets=tg)
            else:
                n = self.attack_all(t + 1, st, types=attack_types, targets=tg)
        if os.environ.get('THREAT') and t % 1000 < step:
            cy = self.conyard(st)
            if cy:
                th = [f for f in self.foes(st) if max(abs(f.cx - cy.cx), abs(f.cy - cy.cy)) <= 16 and f.type != 'wall']
                print('  threat t=%d at base: %s ; mine %d; harv %d cash %s' % (t, dict(__import__('collections').Counter(f.type for f in th)), len(army), len(self.mine(st, ('harvester',))), st.cash.get(self.player)))
        if not quiet:
            print('  t=%d %s cash=%s army=%d foes=%d orders=%d' % (t, phase, st.cash.get(self.player, ('?',))[0], len(army),
                                                                  len(self.foes(st)), n))
        t += step
    st = self.run_to(tmax)
    return st.tick if st and st.wins.get(self.player) == 'Won' else None


ICtl.drive = _idrive
