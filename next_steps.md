# Amiga WarpOS port — handoff summary and next steps

_Updated 2026-11-28. Start here; the details live in the documents listed at the end._

## What this is

A native C++ port of the OpenRA engine (`native/`) that runs Dune 2000 gameplay on real WarpOS
PowerPC hardware, plus a host-side content pipeline (`PackBuilder/`) that turns the original
Dune 2000 files into packs. It is developed against the pinned C# engine in this repository.

## Where things stand

Nothing has ever been run on real hardware. Every result below is verified on Linux and in an
emulated WarpOS machine (Amiberry with a CyberStorm PPC) only; every board run is **NOT RUN**.

| Milestone | State | Verified |
|---|---|---|
| M0 scaffold and toolchains (Linux, WarpOS) | done | Linux, emulated WarpOS |
| M1 random numbers and trace format | done, byte-identical to C# | both |
| M2 screen, mode selection, input | complete in the emulator | emulated WarpOS only |
| M3 content and static rendering | pack loader, indexed renderer, real terrain, real unit and building sprite frames, reduced palette with 8 player colour banks, the real scene scrolling live in the window loop | both |
| M4 simulation pieces | integer math, priority queue, A*, dense path graph, actor blocking, actor map and occupancy, the `Move` activity with its blocked-path branches | both |
| M5 playable Dune 2000 slice | only the palette and rendering parts | both |
| M6 68060 feasibility | not started | — |

Two limits on what "verified" means:

- The M4 movement fixtures compare against a **transcription** of the private C# `Move`
  classes, written once and mirrored on both sides. The maths they call is real C#, but a
  misreading would not show up as a mismatch. Three were found by re-reading the source.
- The renderer fixtures compare against my own naive reference renderer, not OpenRA's.

## State on 2026-11-30 (session 27, machine `/home/maria`)

The real A4000 runs the port: board sim/scene parity PASS, M3 exit test PASS (2500 frames,
1 late), first mission start view with `--pack mission.pack --keys`. Current plan (approved
2026-11-30): mouse + cursor, menus + settings, content from the real rules, then world /
combat / economy / Lua with strict C# parity until Atreides 01a is fully playable.

- Git: `origin` here is the fork `mirq/OpenRA`; the `fork` remote name below belonged to the old
  machine.
- Toolchain: `. ~/amiga/env.sh`; system `dotnet` 10; content in `~/d2k-content`, packs in `~/d2k-out`.
- Board: `amiga` MCP (TF Pi `a314.local`); deploy and traps: `docs/porting-test-environment.md` §9.

## Where the code lives

The port is published on the `amiga` branch of the fork `github.com/mirq/OpenRA` (git remote
`fork`; local branch `amiga` tracks it). `origin` is upstream `OpenRA/OpenRA`: never push there
and open no pull request from this branch — upstream's policy does not allow it.

## Build and test

```sh
export DOTNET_ROOT=$HOME/.dotnet10 PATH=$HOME/.dotnet10:$PATH   # system SDK 8.0 cannot build net10.0
make -C native -f Makefile.linux
make -C native -f Makefile.wos        # needs ppc-amigaos-gcc 8.4 (adtools) + MOS2WOS
native/tests/run_host_tests.sh --csharp
```

The gate script is the single source of truth: all 20 gates passed on 2026-11-28.

Gates 15–17 use real game content and report NOT RUN when it is absent. To enable them
(content stays outside the repository, see the notes):

```sh
dotnet run --project PackBuilder/extract -- <CD>/SETUP/SETUP.Z ~/d2k-content/base
dotnet bin/OpenRA.PackBuilder.dll d2kmap  mods/d2k/maps/atreides-01a ~/d2k-content/base ~/d2k-out/a01a.pack  ~/d2k-out/a01a.render
dotnet bin/OpenRA.PackBuilder.dll d2ksprites ~/d2k-content/base ~/d2k-out/spr.pack ~/d2k-out/spr.render
dotnet PackBuilder/bin/OpenRA.D2kPalette.dll ~/d2k-content/base ~/d2k-out/scene.palette
dotnet bin/OpenRA.PackBuilder.dll d2kmap  mods/d2k/maps/atreides-01a ~/d2k-content/base ~/d2k-out/scene.pack ~/d2k-out/scene.render banks
```

Run these from the repository root (`d2kmap` reads `mods/d2k/tilesets/`). The gate script finds
the packs in `$D2K_OUT` (default `~/d2k-out`).

The window loop can scroll that scene instead of drawing the test pattern (needs a display;
`--ticks N` exits after N frames, a full sweep of the map is 2304 frames):

```sh
native/build/linux/openra_native --pack ~/d2k-out/scene.pack --ticks 2500   # or the WarpOS binary
```

It writes `openra.log` with a line every 250 frames: average time per frame spent in input,
drawing, presenting and waiting, the slowest frame, and the number of late frames.

## Important notes

- **The upstream C# engine and mods are not modified.** All port code is additive:
  `native/`, `PackBuilder/`, `docs/`, `PORTING-*.md`. Keep it that way.
- **`AGENTS.md` is the one upstream file that changed.** Upstream's version is a policy that
  does not permit autonomous agent participation in the OpenRA project; this tree replaces it
  with working rules for this port. The original text is in the history (commit
  `9636b63eae`). Keep that policy in mind for anything that reaches upstream.
- **Never commit game content.** The Dune 2000 files are copyrighted and live outside the
  repository (`~/d2k-extract`, `~/d2k-content/base`, `~/d2k-out`).
- **The emulator proves correctness, not speed.** No timing or performance claim may be made
  before a run on the real board.
- **Player colours on an 8-bit screen:** the real art uses 250 of 256 palette entries, so the
  base palette is reduced on the host to 128 slots and eight 16-slot player banks are added.
  Sprites keep their ramp indices 240–255 and the engine redirects them per actor at blit time.
- **Converter code must stay in small methods.** Calling OpenRA colour maths from a large
  `PackBuilder` method aborted the .NET runtime in a way that was never diagnosed; the palette
  tool therefore lives in its own small project (`PackBuilder/palette`).
- **The emulator says nothing about speed.** In emulated WarpOS the live scene runs at the edge
  of its 20 ms frame: about 5 ms input polling and 10 ms presenting per frame are emulated OS
  calls, drawing the real scene itself takes about 1.8 ms (less than the old test pattern).
  Whether the board keeps up is an open measurement (see the first next step).
- **The run log lives beside the program on WarpOS** (`PROGDIR:openra.log`). It used to be
  relative to the launching shell's current directory, which silently lost the statistics of a
  windowed run.
- **Testing traps** cost hours more than once. The full list is in
  `docs/porting-test-environment.md` (§8b WarpOS, §8c host). The ones that bite hardest:
  - Deploy each WarpOS build under a **new file name** and confirm the output changed.
    Overwriting a binary can leave the guest running the old copy.
  - A file just copied into `Dev:` is invisible to the guest for a few seconds
    ("Unknown command").
  - An old binary ignores unknown flags and starts a normal run, which looks like a hang.
    Rebuild **both** makefiles before deploying.
  - WarpOS `printf` mishandles `%llu` and `%zu`.
  - A hung guest process blocks later runs: `status`, then `Break <process number> C`.

## Next steps, in order

1. **First measurement on the real board** (the M3 exit test; needs the board). Copy
   `native/build/wos/openra_native` and `~/d2k-out/scene.pack` into one drawer on the board
   (WarpOS, RTG) and run in an AmigaShell (each run takes about 51 s, one full sweep):
   ```sh
   openra_native --pack scene.pack --ticks 2500
   Rename openra.log driver.log
   SetEnv OPENRA_RTG_COPY direct
   openra_native --pack scene.pack --ticks 2500
   Rename openra.log direct.log
   ```
   Send back `driver.log` and `direct.log`. They decide how much renderer work is needed
   before M5. After that, run the headless fixtures on the board for the sign-offs that are
   still NOT RUN.
2. **Finish M3:** tile cache under a memory budget sized from real tiles; whole buildings (a
   Dune 2000 building is assembled from several frames; only single frames are converted
   today); sounds.
3. **Finish M4:** assemble the verified pieces into one ticking world with real actors and an
   order stream, wire the `Mobile` trait, and replace the transcribed `Move` scheduling with a
   harness that runs the real classes.
4. **M5:** convert rules (traits), then the playable slice: selection, orders, one weapon,
   harvester loop, HUD, audio.
5. **M6:** the 68060 build and timing gate.

## Where to read more

- `PORTING-WARPOS.md` — the plan: milestones, scope decisions, open questions.
- `PORTING-TESTS.md` — every parity gate with its per-runner status.
- `docs/porting-sdl-to-warpos.md` — the porting manual (binding for anything that runs on the Amiga).
- `docs/porting-test-environment.md` — how to build, test and drive the emulator.
- `docs/porting-agent-log.md` — session-by-session log, including every change made outside
  the repository and how to revert it.
