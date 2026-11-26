#!/usr/bin/env python3
"""compare_traces.py -- first-divergence report for ORT1 determinism traces.

Usage: compare_traces.py EXPECTED.bin ACTUAL.bin

Exit 0 = identical. On divergence, names the first bad record per
PORTING-TESTS.md M1: seed, call index, op, field, expected, actual.
Expected files are generated from the pinned C# implementation
(native/tests/traces/csharp), never from the C++ code under test.
"""
import struct
import sys

OPS = {1: "NextUint", 2: "Next", 3: "Next(low,high)", 4: "NextUlong", 5: "NextFloat"}


def read_trace(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"ORT1":
        sys.exit(f"{path}: bad magic {data[:4]!r}")
    version, seed, ticks, events = struct.unpack_from(">IIII", data, 4)
    recs = []
    off = 20
    for _ in range(events):
        recs.append(struct.unpack_from(">7I", data, off))
        off += 28
    if off != len(data):
        print(f"warning: {path}: {len(data) - off} trailing bytes")
    return {"path": path, "version": version, "seed": seed, "ticks": ticks,
            "events": events, "recs": recs}


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    a, b = read_trace(sys.argv[1]), read_trace(sys.argv[2])

    if a["version"] != b["version"]:
        sys.exit(f"version mismatch: {a['version']} vs {b['version']}")
    if a["seed"] != b["seed"]:
        sys.exit(f"seed mismatch: {a['seed']} vs {b['seed']}")
    if a["ticks"] != b["ticks"]:
        sys.exit(f"tickCount mismatch: {a['ticks']} vs {b['ticks']}")

    n = min(a["events"], b["events"])
    for i in range(n):
        ra, rb = a["recs"][i], b["recs"][i]
        if ra == rb:
            continue
        fields = ("tick", "callIndex", "op", "a", "b", "c", "d")
        for j, name in enumerate(fields):
            if ra[j] != rb[j]:
                if name == "op":
                    print(f"seed {a['seed']} call {ra[1]}: op {ra[j]} vs op {rb[j]}")
                else:
                    op = OPS.get(ra[2], f"op{ra[2]}")
                    print(f"seed {a['seed']} call {ra[1]} ({op}) field {name}: "
                          f"expected {ra[j]} actual {rb[j]}")
        sys.exit(1)

    if a["events"] != b["events"]:
        sys.exit(f"event count mismatch: {a['events']} vs {b['events']} "
                 f"(traces identical up to the shorter one)")

    print(f"identical: {a['events']} events, {a['ticks']} ticks, seed {a['seed']}")


if __name__ == "__main__":
    main()
