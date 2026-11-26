# native/tests/traces/

Parity fixtures and traces per `PORTING-TESTS.md` (binding under AGENTS.md).

## M1 RNG fixture (current)

- Format `ORT1` (big-endian), defined in `../../engine/trace.h`; one record
  per RNG call, every result recorded (never a checksum).
- Scripted call sequence: documented in `../../engine/sim.cpp` (C++) and
  `csharp/Program.cs` (C#) — both must change together, with a trace version
  bump.
- Expected file: `expected/mt_seed42_1000.bin`, generated from the pinned C#
  implementation (never from the C++ code under test):
  ```
  DOTNET_ROOT=~/.dotnet10 PATH=~/.dotnet10:$PATH \
    dotnet run --project csharp -- 1000 42 expected/mt_seed42_1000.bin
  ```
  Changing an expected value is a reviewed decision, not a fix
  (PORTING-TESTS.md rule 1). Regeneration is only valid when the pinned C#
  implementation or the fixture sequence changes — same commit, both trees.
- Runners:
  ```
  # C++ (Linux headless; the same binary runs on the board)
  build/linux/openra_native --sim 1000 --seed 42 --trace t.bin
  ```
- Compare (first-divergence report names seed, call index, field, expected,
  actual):
  ```
  python3 compare_traces.py expected/mt_seed42_1000.bin t.bin
  ```
- M4+ adds movement/economy fixtures (tick-stamped order files, actor id /
  position / activity records added to the trace format behind a version
  bump).

Report format per `PORTING-TESTS.md` §Parity report template: per-runner
PASS / FAIL / NOT RUN with build stamps; a missing board run is NOT RUN.
