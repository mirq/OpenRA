#!/usr/bin/env python3
"""Compare a native --simworld trace with an OpenRA.WorldHarness trace.

  compare_world.py EXPECTED(C#) ACTUAL(native) [--quiet]

Per tick: the number of World.SharedRandom draws so far; per actor ID: position x, y, z, facing,
top-level activity chain and health (the sync hash is not compared yet); per player the shroud
(visible / explored cell counts and the visible cells' hash); per frozen actor its state. Prints
the first divergent tick per actor, player and frozen actor (and of the random stream); exit 0
when everything in the C# trace matches on every tick.

Lines: "T <tick> <sync hash> <SharedRandom.TotalCount>",
"A <id> <type> <owner> <x> <y> <z> <facing> <activity chain> <hp>" (the chain may be empty),
"S <player> <visible> <explored> <hash>", "F <viewer> <actor id> <Visible> <IsValid> <HP>".
"""
import sys

FIELDS = ('x', 'y', 'z', 'facing', 'activity', 'hp')


def load(path):
    ticks = {}
    draws = {}
    other = {}  # tick -> {('S', player) or ('F', player, id): fields}
    cur = None
    with open(path) as f:
        for line in f:
            p = line.rstrip('\n').split(' ')
            if not p or not p[0]:
                continue
            if p[0] == 'T':
                t = int(p[1])
                cur = ticks.setdefault(t, {})
                curo = other.setdefault(t, {})
                draws[t] = int(p[3]) if len(p) > 3 else None
            elif p[0] == 'A':
                cur[int(p[1])] = (p[2], int(p[4]), int(p[5]), int(p[6]), int(p[7]), p[8], int(p[9]))
            elif p[0] == 'S':
                curo[('S', p[1])] = tuple(p[2:])
            elif p[0] == 'F':
                curo[('F', p[1], int(p[2]))] = tuple(p[3:])
    return ticks, draws, other


def main():
    (exp, exp_draws, exp_o), (act, act_draws, act_o) = load(sys.argv[1]), load(sys.argv[2])
    first = {}
    first_o = {}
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
        for k in set(exp_o[t]) | set(act_o[t]):
            e, a = exp_o[t].get(k), act_o[t].get(k)
            if e != a:
                first_o.setdefault(k, (t, e, a))
    if not first and not first_o and first_draw is None:
        print(f'compare_world: {len(exp)} ticks identical (actors, shroud, frozen actors)')
        return 0
    if first_draw is not None:
        print(f'SharedRandom draws first differ at tick {first_draw[0]}: C# {first_draw[1]} native {first_draw[2]}')
    for aid, (t, typ, what, e, a) in sorted(first.items(), key=lambda kv: kv[1][0]):
        diff = ''
        if e and a:
            diff = ', '.join(f'{n} C# {x} native {y}' for n, x, y in zip(FIELDS, e[1:], a[1:]) if x != y)
        print(f'actor {aid} ({typ}) first differs at tick {t}: {what}; {diff}')
    for k, (t, e, a) in sorted(first_o.items(), key=lambda kv: kv[1][0]):
        what = f'shroud of {k[1]}' if k[0] == 'S' else f'frozen actor {k[2]} of {k[1]}'
        print(f'{what} first differs at tick {t}: C# {" ".join(e) if e else "missing"} native {" ".join(a) if a else "missing"}')
    return 1


sys.exit(main())
