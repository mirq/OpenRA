# OpenRA native engine (Amiga WarpOS port)

Portable C++ core plus per-platform backends, developed on Linux (SDL2) and
deployed to a WarpOS PowerPC board. Everything here is governed by:

- `../PORTING-WARPOS.md` — the migration plan (milestones, scope decisions)
- `../docs/porting-sdl-to-warpos.md` — the porting manual (**binding**)
- `../PORTING-TESTS.md` — cross-tree parity gates

## Layout

```
engine/       portable: logger, build stamp (no platform calls)
platform/     platform_frame (shared) + per-OS screen/clock/events/input backends
tools/        elf2warpos (C converter, vendored), deploy/, emu/ (emulated WarpOS rig)
tests/        traces/ (C# <-> C++ parity fixtures, M1+)
```

## Macros (manual §Structuring)

- `OPENRA_PORTABLE_BUILD` — the portable program (libc, renderer, formats). Defined by both makefiles.
- `OPENRA_SDL_BUILD` — only around code that calls SDL. Defined only by `Makefile.linux`.
  The WarpOS build never defines it, and `Makefile.wos` excludes SDL-only files **by
  name** and fails if such a file disappears (a renamed file must not silently compile).

## Rules (subset of the binding docs; the docs win)

- No threads, no exceptions, no RTTI, no iostream. Logging goes through the buffered
  logger (`engine/log.h`), flushed every 2 s and at exit — never line-by-line.
- Binary formats are BIG-ENDIAN via explicit helpers; never cast raw bytes to structs.
- No `./` or `../` path prefixes; config/logs/saves live beside the program (`PROGDIR:`).
- Integer-only math in the simulation (M4+); stable iteration order.

## Build

```
make -f Makefile.linux          # Linux SDL2 build -> build/linux/openra_native
make -f Makefile.wos            # WarpOS build (needs ppc-amigaos-gcc + MOS2WOS overlay)
make -f Makefile.wos check-files  # verify the SDL-exclusion rule alone
```

## Test

```
tests/run_host_tests.sh [--csharp]   # host gates: check-files, both builds, Linux RNG parity (+ C# NUnit)
tools/emu/wos_parity.sh              # same fixture on emulated WarpOS PPC (Amiberry CSPPC, Xephyr :7)
tools/emu/emu.sh start|stop|status|shot|shell|type|deploy
```

Full environment description, gotchas and the reasons behind each setting:
`../docs/porting-test-environment.md`. What every agent did so far, in order:
`../docs/porting-agent-log.md`.

Binary modes: `--sim N --seed S --trace F` (M1 fixture), `--smoke <stage>` (startup
bisect, prints markers), `--dos-test` (file-I/O bisect, writes files),
`--ticks N` (frame loop, exits after N frames).

The WarpOS frame loop requests a 640×480 LUT8 RTG screen. To pick a mode
interactively, `SetEnv OPENRA_REQUEST_MODE 1` for the next launch (remove it
afterward with `UnsetEnv OPENRA_REQUEST_MODE`). The selection is saved as
`OPENRA_MODE` in ENV/ENVARC after the screen opens. Without a requester
selection, the engine tries `OPENRA_MODE`, then `PROGDIR:openra.mode` (a single
decimal or `0x`-prefixed mode ID), then the built-in size ladder. Non-LUT8
and undersized modes are rejected. The `uaegfx.card` path sends pen indices
through the driver so Amiberry sees the writes. `--sim` still runs without
RTG. The frame loop logs a breakdown every 250 frames; only hardware runs
count for performance sign-off.

For a stalled emulator run only, `SetEnv OPENRA_FRAME_PROBE 1` produces
`PROGDIR:openra-frame-probe.log`. Unset the variable before normal runs:
the extra writes can change the timing and are not a performance test.

Run: `./openra_native --ticks N` runs N frames then exits (automated runs; the seed of
the `OPENRA_AUTO` self-running mode). Without `--ticks` it runs until quit
(ESC / window close / CTRL-C on the board).
