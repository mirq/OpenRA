#!/usr/bin/env python3
"""Compare a native --simworld trace with an OpenRA.WorldHarness trace.

  compare_world.py EXPECTED(C#) ACTUAL(native) [--quiet]

Per tick: the number of World.SharedRandom draws so far; per actor ID: position x, y, z, facing,
top-level activity chain and health (the sync hash is not compared yet). Prints the first
divergent tick per actor (and of the random stream); exit 0 when everything in the C# trace matches
on every tick.

Lines: "T <tick> <sync hash> <SharedRandom.TotalCount>" and
"A <id> <type> <owner> <x> <y> <z> <facing> <activity chain> <hp>" (the chain may be empty).
"""
import sys

FIELDS = ('x', 'y', 'z', 'facing', 'activity', 'hp')


def load(path):
    ticks = {}
    draws = {}
    cur = None
    with open(path) as f:
        for line in f:
            p = line.rstrip('\n').split(' ')
            if not p or not p[0]:
                continue
            if p[0] == 'T':
                t = int(p[1])
                cur = ticks.setdefault(t, {})
                draws[t] = int(p[3]) if len(p) > 3 else None
            elif p[0] == 'A':
                cur[int(p[1])] = (p[2], int(p[4]), int(p[5]), int(p[6]), int(p[7]), p[8], int(p[9]))
    return ticks, draws


def main():
    (exp, exp_draws), (act, act_draws) = load(sys.argv[1]), load(sys.argv[2])
    first = {}
    first_draw = None
    for t in sorted(exp):
        if t not in act:
            print(f'tick {t}: missing in the native trace')
            return 1
        if first_draw is None and exp_draws[t] != act_draws.get(t):
            first_draw = (t, exp_draws[t], act_draws.get(t))
        for aid, e in exp[t].items():
            a = act[t].get(aid)
            if a is None:
                first.setdefault(aid, (t, e[0], 'missing', e, None))
            elif a[1:] != e[1:]:
                first.setdefault(aid, (t, e[0], 'state', e, a))
        for aid, a in act[t].items():
            if aid not in exp[t]:
                first.setdefault(aid, (t, a[0], 'extra', None, a))
    if not first and first_draw is None:
        print(f'compare_world: {len(exp)} ticks identical')
        return 0
    if first_draw is not None:
        print(f'SharedRandom draws first differ at tick {first_draw[0]}: C# {first_draw[1]} native {first_draw[2]}')
    for aid, (t, typ, what, e, a) in sorted(first.items(), key=lambda kv: kv[1][0]):
        diff = ''
        if e and a:
            diff = ', '.join(f'{n} C# {x} native {y}' for n, x, y in zip(FIELDS, e[1:], a[1:]) if x != y)
        print(f'actor {aid} ({typ}) first differs at tick {t}: {what}; {diff}')
    return 1


sys.exit(main())
