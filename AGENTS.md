# AGENTS.md — working rules for AI agents in this repository

This repository contains two separate efforts that must not contaminate each other:

1. **The upstream C# / .NET OpenRA engine and mods** (everything outside `native/` and
   `PackBuilder/`). It must stay buildable and semantically untouched.
2. **The Amiga WarpOS port** (the native C++ engine under `native/`, the C# content-pipeline
   tool under `PackBuilder/`, and the plan documents).

## Before doing any port work

1. Read `PORTING-WARPOS.md` — the full migration plan. Work only within the current
   milestone recorded at the bottom of that file, and update its checkboxes + status line
   when you complete, start, or block an item.
2. Read `docs/porting-sdl-to-warpos.md` — the WarpOS porting manual. **Its rules are binding
   for everything that will run on the Amiga.** If the manual and any other document
   disagree, the manual wins; then fix the other document.
3. Read `docs/porting-test-environment.md` (how to build and test: host gates, the
   emulated WarpOS rig in `native/tools/emu/`, required emulator settings, known traps)
   and the tail of `docs/porting-agent-log.md` (what earlier agents did, including
   changes outside this repo).
4. **Log your own actions** at the bottom of `docs/porting-agent-log.md` before you end:
   repository changes, and *every* change outside the repo (installed tools, emulator
   configs, ROMs, files in `Dev:`, processes left running) with how to revert it.

## Hard rules for the port (`native/`, `PackBuilder/`)

- **Never modify the C# engine or mods to serve the port**, with one exception: new
  *additive* utility/harness code (e.g. the PackBuilder project, a trace-dump utility
  command) that does not change existing engine behavior. If a port task seems to require
  editing existing C# behavior, stop and raise it in the plan's Open Questions instead.
- **Platform discipline** (manual §Structuring): SDL exists only behind
  `OPENRA_SDL_BUILD`, in `platform/*_sdl.cpp` files. Portable code is gated by
  `OPENRA_PORTABLE_BUILD`. Never include SDL headers anywhere else. `Makefile.wos` excludes
  SDL files by name and must fail if a listed file disappears.
- **No threads, no exceptions, no RTTI, no iostreams** in `native/` (manual §Timing, §C++).
  Logging goes through the buffered in-memory logger (flushed periodically, manual §Files).
  Errors: return codes / abort paths, not throw.
- **Endianness**: all pack files and shared binary formats are big-endian, read/written only
  through explicit byte-order helpers. Never `reinterpret_cast` raw file bytes into structs.
  Add or extend fixtures when you touch a binary format.
- **Sim determinism**: integer-only math in the simulation; no wall-clock dependence; stable
  iteration order; Mersenne Twister port for randomness. After any simulation change, run the
  trace comparison (`native/tests/traces/`) against the C# reference traces and make it pass.
- **OS-call budget on WarpOS** (manual §Performance): the per-frame platform calls are only
  those listed in the manual. Any new per-frame OS call needs a measured justification in the
  log. Between `LockBitMapTags` and `UnLockBitMap`: the row copy and nothing else.
- **Measure, don't guess**: WarpOS performance claims come from the board's stats log
  (manual §Testing), not from emulation or intuition. WinUAE PPC does not validate RTG timing.
- **Paths**: no `./` or `../` prefixes, no newlib `chdir` (manual §Files). Data lives in
  packs; config/logs/saves live beside the program (`PROGDIR:`).
- **Pack files are the only game data format** on the Amiga. Content conversion happens in
  `PackBuilder` on the host. The engine must hard-fail on unknown pack versions.
- **C++ subset** per `PORTING-WARPOS.md` §4 (keep the future 68k build conceivable).
- **Cross-tree parity tests** per `PORTING-TESTS.md`: every ported behavior gets a shared
  fixture and is compared against the pinned C# result. Linux parity runs on every relevant
  change; real WarpOS results are recorded before milestone close. Report C# baseline /
  Linux parity / WarpOS parity separately as PASS, FAIL or NOT RUN — a board run is never
  implied by a Linux pass. Never regenerate expected output from the C++ code under test.

## C# side rules

- Do not "modernize", reformat, or refactor upstream code you merely read for reference.
- Reference implementations for ported behavior live in `OpenRA.Game/` and
  `OpenRA.Mods.*/` — cite the exact file when you port a behavior, and keep the port
  trace-compatible with it (see M4 in the plan).

## Workflow

- Prefer small, verifiable steps with the exit tests defined per milestone in
  `PORTING-WARPOS.md`. Do not start a later milestone's work while an earlier exit test is
  failing.
- Toolchain facts (locations, board details) are recorded in the plan's Open Questions;
  update that section instead of asking the user twice.
- When a decision would change scope (new trait in the supported list, new binary format, new
  platform call), record it in `PORTING-WARPOS.md` first, then implement.
