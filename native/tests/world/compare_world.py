#!/usr/bin/env python3
"""Compare a native --simworld trace with an OpenRA.WorldHarness trace.

  compare_world.py EXPECTED(C#) ACTUAL(native) [--quiet]

Per tick and actor ID: position x, y, z and facing (the sync hash and activity names are not
compared yet). Prints the first divergence and the first divergent tick per actor; exit 0 when
every actor in the C# trace matches on every tick.
"""
import sys


def load(path):
    ticks = {}
    cur = None
    with open(path) as f:
        for line in f:
            p = line.split()
            if not p:
                continue
            if p[0] == 'T':
                cur = ticks.setdefault(int(p[1]), {})
            elif p[0] == 'A':
                cur[int(p[1])] = (p[2], int(p[4]), int(p[5]), int(p[6]), int(p[7]))
    return ticks


def main():
    exp, act = load(sys.argv[1]), load(sys.argv[2])
    first = {}
    for t in sorted(exp):
        if t not in act:
            print(f'tick {t}: missing in the native trace')
            return 1
        for aid, e in exp[t].items():
            a = act[t].get(aid)
            if a is None:
                first.setdefault(aid, (t, e[0], 'missing', e, None))
            elif a[1:] != e[1:]:
                first.setdefault(aid, (t, e[0], 'state', e, a))
    if not first:
        print(f'compare_world: {len(exp)} ticks identical')
        return 0
    for aid, (t, typ, what, e, a) in sorted(first.items(), key=lambda kv: kv[1][0]):
        print(f'actor {aid} ({typ}) first differs at tick {t}: {what}; C# x,y,z,facing={e[1:]} native={a[1:] if a else None}')
    return 1


sys.exit(main())
