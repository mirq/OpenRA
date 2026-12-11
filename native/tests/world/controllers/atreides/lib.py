"""Shared helpers of the Atreides win controllers: run the native simworld, read the last tick of its trace.

  run(map, orders_path, ticks) -> State (actors, players, win states at the last tick)
Environment: D2K_OUT (pack dirs), run from anywhere.
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
NATIVE = os.path.abspath(os.path.join(HERE, '..', '..', '..', '..'))
EXE = os.environ.get('NATIVE_EXE') or os.path.join(NATIVE, 'build', 'linux', 'openra_native')
D2K_OUT = os.environ.get('D2K_OUT', '/home/mirek/OpenRA/gamedata/d2k-out-atreides')
TMP = os.environ.get('CTRL_TMP', '/tmp/opencode/atreides-t')


class State:
    def __init__(self):
        self.tick = 0
        self.actors = {}   # id -> (type, owner, x, y, z, facing, activity, hp)
        self.players = {}  # name -> (cash, res, cap, pw, drain)
        self.win = {}
        self.queue = []    # (player, queue, item, total, remaining, done)

    def of(self, owner, types=None):
        return {i: a for i, a in self.actors.items()
                if a[1] == owner and (types is None or a[0] in types)}

    def cell(self, a):
        return (a[2] // 1024, a[3] // 1024)


def parse_last(path):
    """State of the last tick of a trace (reads only the tail of the file)."""
    s = State()
    size = os.path.getsize(path)
    chunk = 1 << 20
    while True:
        with open(path, 'rb') as f:
            f.seek(max(0, size - chunk))
            data = f.read().decode('latin-1')
        i = data.rfind('\nT ')
        if i >= 0 or chunk >= size:
            break
        chunk *= 4
    data = data[i + 1:] if i >= 0 else data
    if True:
        cur = None
        for line in data.split('\n'):
            if line.startswith('T '):
                cur = State()
                cur.tick = int(line.split()[1])
                s = cur
            elif line.startswith('A '):
                p = line.rstrip('\n').split(' ')
                s.actors[int(p[1])] = (p[2], p[3], int(p[4]), int(p[5]), int(p[6]), int(p[7]), p[8], int(p[9]))
            elif line.startswith('P '):
                p = line.split()
                s.players[p[1]] = tuple(int(x) for x in p[2:])
            elif line.startswith('Q '):
                p = line.split()
                s.queue.append((p[1], p[2], p[3], int(p[4]), int(p[5]), p[8] == '1'))
            elif line.startswith('W '):
                p = line.split()
                s.win[p[1]] = p[2]
    return s


def first_win(path, player):
    """Tick at which `player` first has WinState Won (None if never)."""
    t = None
    with open(path, 'r', errors='replace') as f:
        for line in f:
            if line.startswith('T '):
                t = int(line.split()[1])
            elif line.startswith('W ') and line.split()[1] == player and line.split()[2] == 'Won':
                return t
    return None


def run(map_name, orders, ticks, tag='run', pack=None, lua=True, trace_from=None):
    os.makedirs(TMP, exist_ok=True)
    pack = pack or os.path.join(D2K_OUT, map_name, 'mission.pack')
    trace = os.path.join(TMP, tag + '.n')
    cmd = [EXE, '--simworld'] + (['--lua'] if lua else []) + ['--pack', pack, '--orders', os.path.abspath(orders),
                                                              '--ticks', str(ticks), '--trace', trace] + (['--trace-from', str(trace_from)] if trace_from is not None else [])
    r = subprocess.run(cmd, cwd=os.path.join(NATIVE, 'build', 'linux'), capture_output=True, text=True, timeout=3600)
    if r.returncode != 0:
        print(r.stdout[-500:], r.stderr[-500:], file=sys.stderr)
    return trace


def write_orders(path, header, lines):
    with open(path, 'w') as f:
        for h in header:
            f.write('# ' + h + '\n')
        for ln in lines:
            f.write(ln + '\n')
