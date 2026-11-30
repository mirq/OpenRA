#!/usr/bin/env python3
"""Compare a native --simworld trace with an OpenRA.WorldHarness trace.

  compare_world.py EXPECTED(C#) ACTUAL(native) [--quiet]

Per tick: the number of World.SharedRandom draws so far; per actor ID: position x, y, z, facing,
top-level activity chain and health (the sync hash is not compared yet); per player: cash,
resources, storage capacity, power provided / drained; the production queue items; the resource
cells that changed. Prints the first divergent tick per actor, per player, of the queues, the
resource layer and the random stream; exit 0 when everything in the C# trace matches on every tick.

Lines: "T <tick> <sync hash> <SharedRandom.TotalCount>",
"A <id> <type> <owner> <x> <y> <z> <facing> <activity chain> <hp>" (the chain may be empty),
"P <player> <cash> <resources> <capacity> <power provided> <power drained>",
"Q <player> <queue> <item> <total time> <remaining time> <total cost> <remaining cost> <done>",
"R <x> <y> <type or -> <density>".
"""
import sys

FIELDS = ('x', 'y', 'z', 'facing', 'activity', 'hp')
PFIELDS = ('cash', 'resources', 'capacity', 'power provided', 'power drained')


def load(path):
    ticks, draws, players, queues, res = {}, {}, {}, {}, {}
    cur = None
    t = None
    with open(path) as f:
        for line in f:
            p = line.rstrip('\n').split(' ')
            if not p or not p[0]:
                continue
            if p[0] == 'T':
                t = int(p[1])
                cur = ticks.setdefault(t, {})
                draws[t] = int(p[3]) if len(p) > 3 else None
                players[t], queues[t], res[t] = {}, [], []
            elif p[0] == 'A':
                cur[int(p[1])] = (p[2], int(p[4]), int(p[5]), int(p[6]), int(p[7]), p[8], int(p[9]))
            elif p[0] == 'P':
                players[t][p[1]] = tuple(int(x) for x in p[2:7])
            elif p[0] == 'Q':
                queues[t].append(' '.join(p[1:]))
            elif p[0] == 'R':
                res[t].append(' '.join(p[1:]))
    return ticks, draws, players, queues, res


def main():
    (exp, exp_draws, exp_p, exp_q, exp_r) = load(sys.argv[1])
    (act, act_draws, act_p, act_q, act_r) = load(sys.argv[2])
    first = {}
    first_draw = None
    first_player = {}
    first_queue = None
    first_res = None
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
        for pl, e in exp_p[t].items():
            a = act_p[t].get(pl)
            if a != e and pl not in first_player:
                first_player[pl] = (t, e, a)
        if first_queue is None and exp_q[t] != act_q[t]:
            first_queue = (t, exp_q[t], act_q[t])
        if first_res is None and exp_r[t] != act_r[t]:
            first_res = (t, exp_r[t], act_r[t])
    if not first and first_draw is None and not first_player and first_queue is None and first_res is None:
        print(f'compare_world: {len(exp)} ticks identical')
        return 0
    if first_draw is not None:
        print(f'SharedRandom draws first differ at tick {first_draw[0]}: C# {first_draw[1]} native {first_draw[2]}')
    for pl, (t, e, a) in sorted(first_player.items(), key=lambda kv: kv[1][0]):
        diff = 'missing' if a is None else ', '.join(f'{n} C# {x} native {y}' for n, x, y in zip(PFIELDS, e, a) if x != y)
        print(f'player {pl} first differs at tick {t}: {diff}')
    if first_queue is not None:
        print(f'production queues first differ at tick {first_queue[0]}: C# {first_queue[1]} native {first_queue[2]}')
    if first_res is not None:
        print(f'resource cells first differ at tick {first_res[0]}: C# {first_res[1][:6]} native {first_res[2][:6]}')
    for aid, (t, typ, what, e, a) in sorted(first.items(), key=lambda kv: kv[1][0]):
        diff = ''
        if e and a:
            diff = ', '.join(f'{n} C# {x} native {y}' for n, x, y in zip(FIELDS, e[1:], a[1:]) if x != y)
        print(f'actor {aid} ({typ}) first differs at tick {t}: {what}; {diff}')
    return 1


sys.exit(main())
