# OpenRA → Amiga WarpOS port plan (Dune 2000 first)

Status legend: `[ ]` open, `[~]` in progress, `[x]` done. **Agents: update the checkbox and
the "Current status" line at the end of this file whenever a milestone item is completed.**

Goal: a native C++ engine derived from OpenRA that runs the Dune 2000 gameplay loop on a real
WarpOS PowerPC board with an RTG graphics card, developed on and against a Linux SDL build of
the same engine. 68k (68060) is a later, measurement-gated feasibility track, not the first target.

Required reading before any work in this repository's port effort:

- `docs/porting-sdl-to-warpos.md` — the WarpOS porting manual (toolchain flags, ET_REL/hunk
  conversion, RTG video, pacing, input, AHI audio, files/logging, performance). **Its rules are
  binding**; this plan only adds OpenRA-specific decisions on top. Where the manual and this
  plan conflict, the manual wins.
- `PORTING-TESTS.md` — the cross-tree test plan (C# ↔ Linux C++ ↔ WarpOS C++ parity
  gates). Its gates are part of each milestone's exit test; a milestone is not closed while
  a gate is NOT RUN on the board.
- This file.

## 1. Scope decisions (do not re-litigate without changing this file)

| Decision | Choice | Reason |
|---|---|---|
| Rewrite language | C++ (C++11-compatible subset, see §4) | Manual: SDK libstdc++ works with 4 documented fixes |
| First hardware target | WarpOS PPC + RTG (Sonnet MPC7410 class, Picasso96/cybergraphics) | user decision |
| First mod | Dune 2000 (`mods/d2k`) | user decision |
| SDL on Amiga | None. WarpOS gets a hand-written platform layer (manual §Overview) | SDK SDL 1.2 hides the 68k-trip cost |
| Engine draw format | 8-bit indexed framebuffer + palette (player-colour remap in palette space) | manual §Video: "pick the pixel format the program already draws"; D2k sprites are paletted R8 (`OpenRA.Mods.D2k/SpriteLoaders/R8Loader.cs`) |
| Threading | None, on Linux too | manual: no threads on WarpOS; fold everything into the main loop |
| Exceptions/RTTI | `-fno-exceptions`, no RTTI | manual §C++ (eh_frame/REL32 problem) |
| Game data | Binary "pack" files produced by a host-side pack builder; the Amiga never parses YAML, TTF, mix, oramap, or VQA | manual §Files: every stdio call is a 68k trip; startup time |
| Endianness | Pack files and any shared binary format are BIG-ENDIAN, read/written through explicit helpers. Never cast bytes to structs | Amiga targets are big-endian; dev hosts are little-endian |
| Multiplayer | Deferred (§7). Replays (order streams) are in scope early, as the validation tool | no threads; determinism is the foundation either way |
| Mod compatibility | Only the trait/asset subset shipped in the pack. Unknown required trait or asset = pack-builder error, never a runtime guess | scope control |
| Skirmish (2026-12-12) | In scope: d2k skirmish vs the three ModularBot AIs (Omnius, Vidius, Gladius), up to 4 players, small 2-player maps first (then all ~45), lobby options faction / colour / team / spawn, starting cash, tech level, crates, worms, explored map / fog, game speed. Tick-identical to C# like the campaign (harness builds the same LobbyInfo from `native/engine/skirmish.h`) | user decision |

## 2. Repository layout (all new; C# tree stays buildable and untouched)

```
native/
  Makefile.linux            # host build (gcc/clang, SDL2)
  Makefile.wos              # cross build (ppc-amigaos-gcc + MOS2WOS flags, manual §Toolchain)
  engine/                   # portable code: sim, world, renderer (indexed), pack loader, traces
  platform/
    platform_frame.{h,cpp}  # shared: finished frame buffer + palette + pacing rate (manual §Structuring)
    platform_sdl.cpp        # Linux: window/palette/events/clock
    platform_wos.cpp        # WarpOS: cybergraphics screen, GetSysTimePPC clock, IDCMP events
    input_sdl.cpp / input_wos.cpp
    audio_sdl.cpp / audio_wos.cpp   # shared mixer, split at output (manual: split mixers at their output)
  tools/
    elf2warpos/             # C converter + 68k stub (civctp2's; the python twin was removed, see VENDORED.md)
    deploy/                 # Break + copy + CRC + SetEnv + Run script, per manual §Testing
    emu/                    # emulated WarpOS rig: Amiberry CSPPC in Xephyr, wos_parity.sh
  tests/
    run_host_tests.sh       # all host gates in one command
    traces/                 # C# reference traces + C++ trace outputs + comparison script
PackBuilder/                # C# console project (see §6) — lives outside native/ because it reuses OpenRA.Game
docs/porting-sdl-to-warpos.md
docs/porting-test-environment.md   # how to build and test (host + emulated WarpOS); gotchas
docs/porting-agent-log.md          # chronological log of every agent action and external change
PORTING-WARPOS.md           # this file
AGENTS.md                   # agent rules, points here
```

Build-gating rules from the manual, enforced in both makefiles:

- Capability macro for everything portable: `OPENRA_PORTABLE_BUILD`. Library macro only around
  SDL calls: `OPENRA_SDL_BUILD`. WarpOS build defines the first and never the second.
- SDL-only files are excluded **by name** in `Makefile.wos`, and the makefile **fails** if a
  listed name no longer exists (a renamed file must not silently start compiling).
- The SDK's SDL headers are stripped from the WarpOS include path (`$(subst ...)` on the
  MOS2WOS CPPFLAGS) so a stray `#include <SDL.h>` fails to compile.
- WarpOS flags (manual §Toolchain): `-mcpu=603e -fsigned-char -fno-common -msdata=none -G0
  -fno-jump-tables -Uamiga -Uamigaos -fno-exceptions -fno-rtti -fno-strict-aliasing`.
- Every Amiga OS header inside `#pragma pack(push, 2)` / `pop` (manual §Toolchain).
- C++ linking (manual §C++): `objcopy -R .group` on every object and on a copy of
  `libstdc++.a`; link script discards `.eh_frame`/`.gcc_except_table`; ITM stubs that abort;
  corrected `bits/gthr-default.h` earlier on the include path; one-time
  `sizeof(std::filebuf)` check against the library's build.
- Link `startupwos.o` first; keep an unstripped link for `addr2line`; strip debug sections only.

## 3. Engine architecture

- **Single-threaded.** Upstream C# runs logic and render on separate threads
  (`OpenRA.Game/Game.cs`); the native engine folds both into one loop: run N sim ticks due
  since the last frame (never more than 2 catch-up ticks per frame), then render one frame.
  Sim time is counted in ticks, never in wall-clock — presentation slowdown must not change
  game speed.
- **Fixed timestep.** D2k default speed = 40 ms/tick = 25 ticks/s (`mods/d2k/mod.yaml`,
  GameSpeed `default`), and the 80→20 ms ladder becomes a config entry in the pack.
- **Sim determinism.** No floats in the simulation. OpenRA world coordinates are already
  integer-based (`OpenRA.Game/WPos.cs`, `WVec.cs`, 1024 subunits); port them as-is. Randomness
  via a ported Mersenne Twister (C# `OpenRA.Game/Primitives`), seeded from the pack/scenario.
  Per-tick actor iteration order must be deterministic (stable IDs, sorted containers) — the
  C# `World.Tick()`/trait-dictionary order in `OpenRA.Game/World.cs` and
  `OpenRA.Game/TraitDictionary.cs` is the reference for ordering.
- **Order stream in/out.** Player input becomes orders (`OpenRA.Game/Orders/Order.cs` shape)
  appended to a stream; the sim consumes only the stream. Offline play writes/reads it
  immediately; replays and later multiplayer reuse the same path. This mirrors OpenRA's
  `OrderManager`/`OrderIO` without the network layer.
- **Renderer.** CPU renderer into an 8-bit indexed framebuffer: clipped blits, transparency
  index, palette remap by palette-ID ranges baked into sprite data (player colours), terrain
  baked into a tile cache, shroud/fog as palette-level darkening or overlay indices, glyphs
  from a baked atlas, software cursor drawn last. No OpenGL, no shaders, no `Sheet`/texture
  machinery from `OpenRA.Game/Graphics` — those exist to feed GPUs; the manual's frame copy
  path wants raw bytes instead.
- **Memory.** All working buffers in PPC-accessible memory (plain newlib malloc under
  MOS2WOS). Bound the sprite/tile caches (fixed budgets, LRU eviction) instead of growing
  without limit. Target working set: under 64 MB until measured boards say otherwise.

## 4. C++ subset rules (why: libstdc++ on WarpOS, and the 68k track)

Allowed: classes, inheritance, virtuals (vtables are fine), templates used sparingly,
`std::vector`/`std::string` where convenient **outside hot allocation paths**, plain structs.

Banned everywhere: exceptions, RTTI, iostream (logging is the buffered logger, manual §Files),
threads/mutexes, any dependency on `__cxa_*` throwing paths.

Sim core additionally: no heap allocation per tick in steady state (fixed-size pools for
activities/effects), no virtual-heavy per-cell work, integer math only.

Rationale: exceptions are already impossible on WarpOS (manual), and keeping to this subset
keeps the eventual 68k build (vbcc/StormC-class compilers) conceivable instead of fantasy.

## 5. Milestones

### M0 — Scaffolding `[~]`
- [x] Create `native/` tree, both makefiles, capability/library macros, build-stamp logging
      (`git describe --always --dirty` into log line 1, manual §Testing).
- [x] `native/tools/elf2warpos` obtained and vendored — **the C converter** (civctp2's
      `elf2warpos.c` + `stub.inc`, host-built). The python twin initially vendored from
      `/home/mirek/WiiSXRX_2022/tools/elf2warpos` was **replaced after a measured failure**:
      its embedded 992-byte stub is a Sonnet-era variant whose OpenLibrary call fails on
      CyberStorm PPC WarpOS (RC 21), so every python-converted binary died with RC 20
      before main. `tools/elf2warpos/VENDORED.md` records the details.
- [~] hello-world passes: Linux build runs (50 Hz, 0 late, log line 1 = build stamp);
      **WarpOS build converts and runs** — in Amiberry's CyberStorm PPC emulation
      (`amiberry-xephyr.uae`): the frame loop did 150 frames (0 late) + 75 sim ticks
      (0 late) in 2.98 s = exactly 50 Hz / 25 ticks/s and exited clean; `openra.log`
      carries the build stamp first. Auto-exit (`--ticks`) was exercised, but is not a
      Ctrl-C test; a real-board run remains **pending hardware
      confirmation** (deploy script ready, board network path still unknown — §9).

Exit test: two binaries, one log format, build stamp in both. *(Both exist and both
verified running; board sign-off pending hardware access.)*

### M1 — Linux core loop `[~]`
- [x] `platform_frame` + `platform_sdl`: 8-bit window with SDL palette, fixed-tick loop
      (render 50 Hz, sim 25 ticks/s via 40 ms `kSimTickPeriodUs`, max 2 catch-up ticks,
      late tick counting), input into an engine key state, buffered logger,
      `GetTicks`-equivalent from platform.
- [x] Determinism harness: seeded MT port (`native/engine/random.{h,cpp}`, trace-compatible
      with `OpenRA.Game/Support/MersenneTwister.cs`), scripted tick driver
      (`native/engine/sim.{h,cpp}` — the fixture sequence is documented in both C++ and the
      C# runner), binary trace dump (`native/engine/trace.{h,cpp}`, ORT1, big-endian,
      every result recorded). C# expected-value generator: `native/tests/traces/csharp/`
      (additive harness). Comparator: `native/tests/traces/compare_traces.py`.
- [x] Exit test: 1000 ticks, seed 42 — **Linux**: two consecutive runs byte-identical and
      byte-identical to the C# expected file. **WarpOS (emulated PPC, Amiberry
      CyberStormPPC)**: two consecutive runs byte-identical and byte-identical to the C#
      expected file (`t.bin`, `t2.bin` = `expected/mt_seed42_1000.bin`).
      Gate per PORTING-TESTS.md: csharp PASS · linux PASS · wos PASS (emulated) ·
      **board NOT RUN** — the emulated pass is evidence, not hardware sign-off.

### M2 — WarpOS bring-up (start in parallel with M1) `[~]`
- [~] Screen mode selection per manual §Video (ASL → env var → config → size ladder; every
      candidate validated with `IsCyberModeID` + `GetCyberIDAttr` depth/BPIX/size; 8-bit LUT8
      preferred, 16-bit fallback decided by measurement).
      Implemented: ASL, validated `OPENRA_MODE`, `PROGDIR:openra.mode`, LUT8 size ladder.
      Requester selection persists only after screen/window open. Validation on target
      across the mode sources and 16-bit feasibility remain pending.
- [~] Frame present path: `LockBitMapTags` row copy (only changed rows; nothing else inside
      the lock), `WriteLUTPixelArray` fallback, `LoadRGB32` only on palette change.
      Compares rows to a bounded shadow before locking, and uses
      `WritePixelArray(RECTFMT_LUT8)` for an
      indexed destination. The `uaegfx.card` path needs the driver copy so Amiberry can
      see all the writes. An untraced Xephyr A/B at 251 frames completed on both
      paths once: driver copy showed full-height motion, direct lock updated only
      a bottom strip. A driver-copy repeat stalled. Hardware lock path not yet run.
- [ ] Startup measurement harness (manual §Timing): flip cost (best of 8), refresh fit from
      100 flips, chosen mode + measurements into the log. Double buffering only if flip ≤ 4 ms.
      Per-250-frame timing buckets are implemented; startup flip/refresh sampling is not.
- [~] Input: `IDCMP_RAWKEY` scancode table → engine key state; `SetSignal(0,0)` once per
      frame; CTRL-C quits. `ReadJoyPort` only for live ports (mouse emulation for play).
      Initial implementation uses one `SetSignal(0, portSignal)` to snapshot and
      acknowledge only the window signal before draining; Ctrl-C is not cleared.
      `CopyMem` for each received event keeps the PPC from reading 68k-owned fields.
      Emulator keyboard exit verified (Escape logs `quit requested by input`, 2026-11-23);
      real-board Ctrl-C still needs verification.
- [~] Deploy script + self-running `OPENRA_AUTO=<n>` mode (skips menus, runs scripted orders).
+     Deploy script and `--ticks`/`OPENRA_AUTO` auto-exit exist; menu skipping arrives with
+      the first menus.
Exit test: an 8-bit test picture + palette shows at a tear-free measured rate on the board;
log reports flip cost, refresh, frame breakdown every 250 frames.
*(2026-11-23: 3,000-frame sustained run in Amiberry — 59.98 s wall, 0 late frames,
0 late sim ticks, stats every 250 frames; two prior 251-frame runs also exited.
Emulator only: no flip cost, refresh, or tear-free claim; board run pending.)*

### M3 — Content pipeline + static rendering `[~]`
- [~] `PackBuilder` (C#, §6): one D2k map + tileset + required sprites/palettes/fonts/sounds
      → versioned big-endian pack; unsupported trait/asset = hard error listing names.
      *(2026-11-23: PackBuilder project exists (`PackBuilder/`, references OpenRA.Game) and
      writes the M3 synthetic parity fixture (OPAK v1, big-endian: meta canaries, 256-entry
      palette, 16×16 and odd-size tiles with index-0 pixels, 300×200 map). Real D2k assets
      were supplied by the user on 2026-11-23 (`~/Downloads/DUNE2000.iso`, English CD; all 260
      files OpenRA's own d2k installer expects were extracted with upstream's `Blast` — see
      `PackBuilder/extract`) and live OUTSIDE the repo (`~/d2k-content/base`). First real pack:
      `PackBuilder d2kmap` converts a real map (atreides-01a: 28x24 cells, 134 unique 32x32 tiles,
      143,586-byte pack) using upstream `R8Loader` + `ImmutablePalette` + `MiniYaml` tileset
      templates + the `map.bin` layout of `Map.cs`.)*
- [x] Engine pack loader (endian-safe readers, large-block reads, `setvbuf`, manual §Files).
      *(2026-11-23: `native/engine/pack.*` — rejects bad magic, unknown version, truncated
      directory/payload; `--packtest --pack F --dump OUT` verifies the fixture and writes a
      dump byte-identical to the C# one. WarpOS requires the waker in headless modes too —
      added 2026-11-23.)*
- [~] Indexed renderer: terrain tile cache, sprite frames with player-colour remap, viewport
      scrolling, software cursor, glyph atlas text.
      *(2026-11-23: first slice — `native/engine/render.*`: palette load, tile load, grid
      composition of a "screen" entry with transparency index 0. `--rendertest` output
      (palette + framebuffer) is byte-identical to the C# expected on Linux and emulated
      WarpOS. Slice 2 (same day): pixel-scrolling opaque tile map, clipped index-0-transparent sprite blit
      with per-player colour through a 256-entry LUT (player banks of 16 palette slots at 32+16p,
      computed ON THE HOST by the real `PlayerColorRemap` — no colour maths on the Amiga),
      8x8 1bpp glyph text; the software cursor is a sprite blit. `--spritetest`: 40 frames
      (245,760 bytes, remap + text + clipping + negative/overscroll all exercised) identical to the
      naive C# reference on Linux and emulated WarpOS. Real content: `--d2krender` draws two 640x480 views of the REAL atreides-01a terrain from the
      pack, byte-identical to the C# expected (upstream R8 decode) on Linux and emulated WarpOS —
      the first real-asset result. The terrain image is visually correct (seamless Arrakis tiles,
      checked as a PNG). Real sprites: `PackBuilder d2ksprites` exports 32 facings of the real `quad` and one real
      `conyard.atreides` frame (upstream `R8Loader`; the R8 twin was checked against the R16 twin the
      sequences name: 4,841 frames, identical sizes; frames with an embedded palette are a hard
      error). `--d2ksprites` blits them (index 0 transparent) identical to C# on Linux and emulated
      WarpOS. NOTE: D2k buildings are assembled from several frames — only one part is shown.
      RESOLVED (2026-11-24): option (a) landed. `PackBuilder/palette` (separate small tool) reduces
      the 240 non-ramp colours to 128 slots with Ward-style weighted agglomerative merging
      (deterministic; quality: weighted mean error 0.19, max 67/255 per channel over the real
      pixel weights) and appends 8 banks of 16 slots computed by the REAL `PlayerColorRemap` for
      8 house colours. `d2kmap ... banks` consumes it: real atreides-01a terrain + 8 quads (one
      per bank) + one conyard frame in one pack; the engine redirects sprite ramp indices
      240..255 into the actor's bank at blit time (`BuildPlayerLutRange`). `--d2kscene`:
      terrain + 8 player-coloured quads identical to C# on Linux and emulated WarpOS (PNG
      inspected). Landmines found on the way (see log Session 21/22): the big-method abort is a
      PackBuilder-binary-specific miscompile/limitation worked around by the separate tool —
      NOT upstream (the identical calls work in a minimal program); csproj `**/*.cs` globs pull
      in sibling project dirs — explicit `Compile Remove` needed.
      Not yet: tile cache (decode-on-demand
      under a memory budget — needs real tile sizes), real D2k assets, dirty-rect/copper-free
      scroll performance on the board.)*
      *(2026-11-28: viewport scrolling with real content runs in the window loop — the exit-test
      harness. `LiveScene` (`native/engine/livescene.*`) loads the scene pack and draws any frame
      deterministically (the scroll offset is a pure function of the frame number; a full sweep of
      atreides-01a takes 2304 frames); `--pack FILE` on the windowed run replaces the test
      pattern. `--scenelive` renders four frames headlessly and its frame 50 is the static
      `--d2kscene` view (host gate 19); all four frames identical on Linux and emulated WarpOS
      (sha256 f94e4832…). Scene placements are WORLD coordinates now (converter and engine). The
      run log is written beside the program on WarpOS (`PROGDIR:openra.log`; it used to be
      relative to the shell's current directory and a windowed run's statistics were lost).
      Emulated WarpOS, window loop, one full sweep: 2500 frames in 50.16 s, 7 late; per frame
      about 5 ms input, 1.8 ms drawing, 10 ms presenting — EMULATION ONLY (OS calls dominate
      there); the exit test itself is NOT RUN until the board measurement.)*
Exit test: identical map renders identically (pixel-compare script) on Linux SDL and WarpOS;
scrolling the full map at 50 Hz on the board with frame breakdown in the log.

### M4 — Simulation slice vs C# reference `[~]` *(2026-12-12: Linux + emulated WarpOS parity on all campaign maps; board sign-off open)*
Reference files: `OpenRA.Game/World.cs`, `Actor.cs`, `TraitDictionary.cs`,
`OpenRA.Game/Activities/`, `OpenRA.Mods.Common/Activities/Move.cs`,
`OpenRA.Mods.Common/Pathfinder/`, `OpenRA.Game/Orders/`.
- [~] Math primitives (2026-11-23): `native/engine/wmath.*` — `WAngle` (sin/cos/tan,
      arcsin/arccos/arctan, lerp), `Exts.ISqrt`, `WVec` (lengths, yaw, lerp), bit-exact incl.
      32-bit wrap; tables generated from `WAngle.cs`. Slice 2 added `WDist`, `WPos`, `CVec`,
      `CPos` (packed bits, layer, wraparound) and the rectangular-grid `CenterOfCell` /
      `CellContaining`. 17,778 fixture results identical to C# on Linux and emulated WarpOS
      (`--mathtest`). Slice 3: `native/engine/prioqueue.*` — exact port of
      `Primitives/PriorityQueue.cs` (heap layout and tie order, which decide A* route choice);
      fixture of 4 scenarios / 19,534 add-pop-peek-drain operations incl. all-equal priorities,
      identical to C# on Linux and emulated WarpOS (37,312 total results). Not yet:
      `LerpQuadratic` (C# decimal), `Rotate`, isometric grids, actors, occupancy, `Move`. Slice 4: `engine/pathsearch.*` — A* (`PathSearch`, `SparsePathGraph`, default cost
      estimator) driven in C# by the real `PathSearch.ToTargetCellOverGraph` (`native/tests/path/`);
      1,801 trace lines (every considered edge + final path; open/rock/wall/40 seeded mazes)
      identical on Linux and emulated WarpOS. Slice 5: `engine/densegraph.*` — `GridPathGraph`/`DensePathGraph` (directed neighbour
      pruning, diagonal cost, lane bias, per-cell locomotor costs incl. unreachable); C# side
      drives the real internal graph via `PathSearch.ToTargetCell` with reflection-built
      World/Map/Locomotor (`native/tests/dense/`); 2,322 trace lines identical on Linux and
      emulated WarpOS. Slice 6: `engine/movestep.*` — `Util.TickFacing`/`GetTurnDirection`, `Map.FacingBetween` and a
      per-tick straight-leg `MovePart` stepper (TurnsWhileMoving, carryover progress across legs in
      the same tick, no arcs/terrain orientation); `native/tests/move/` (C# runs the real
      `Util.TickFacing`, `WPos.Lerp`, `WVec.Length/Yaw`; the ~20-line `MovePart.Tick`
      orchestration is TRANSCRIBED because the class is private and needs a live Actor) — 12,178
      lines identical on Linux and emulated WarpOS. Slice 7: `engine/blocking.*` — the cache-driven part of `Locomotor.CanMoveFreelyInto`
      (CellFlag, immovable/crushable owner masks, all four `BlockedByActor` levels, no-actor case);
      `native/tests/block/` calls the REAL `Locomotor.MovementCostToEnterCell` with an injected
      blocking cache and real owner `PlayerMask`; 2,050 table rows (806 blocked / 1,071 free / 172
      "slow" = needs the live actor list) identical on Linux and emulated WarpOS. Slice 8: `engine/actormap.*` — actors with stable IDs (creation order, from 1, never
      reused), per-cell occupancy (add/remove influence), `UpdateCellBlocking` and the live-actor
      `IsBlockedBy` path; `native/tests/occ/` drives the REAL private `Locomotor.UpdateCellBlocking`
      and `MovementCostToEnterCell` over reflection-built fake actors (uninitialised
      Actor/Player/Mobile, ICrushable doubles, DispatchProxy `IActorMap`); 3,366 rows (1,623 blocked
      / 1,369 free + cache lines) identical on Linux and emulated WarpOS. Slice 9: `engine/moveact.*` — the full `Move` chain: `Move.Tick` happy path, `Turn`
      (turn in place), `MoveFirstHalf`/`MoveSecondHalf` over cell midpoints, elliptical arcs for
      turns (`IsTurn`), carry-over progress and same-tick activity chaining (RunActivity /
      TickOuter). `native/tests/act/`: the yaw-rotation primitive (`WRot.FromYaw` + `WVec.Rotate`,
      147 rows) is checked against the REAL C#; the scheduling is TRANSCRIBED (private classes need a
      live Actor/Mobile), the arithmetic it calls is real C#. 26,152 lines (arcs and turn-in-place
      both visible in the traces) identical on Linux and emulated WarpOS. Slice 10 (2026-11-26): the
      blocked-path branches of `Move.PopPath` — notify + wait (`WaitAverage`) on pushable blockers,
      repath (`Immovable`, then `All`), `UnblockDestination` (SharedRandom pick), avoid-fight and
      nudge-or-repath near the destination, `CompleteDestinationBlocked` — run over the actor map
      (`MoveWorldCtx`, `MoveEvalPath` in `engine/moveact.*`). `native/tests/blockedmove/`: 10
      scenarios incl. multi-actor layouts (allied / enemy movable blockers, immovable walls, a
      blocker that leaves mid-wait). The blocking, path search, RNG, facing and arc maths there are
      REAL C#; the `Move.cs` scheduling is TRANSCRIBED and was re-read statement by statement on
      2026-11-26 (three misreadings that parity could not catch were fixed on both sides: path cell
      removed only on success, `nearEnough` honoured, nudge test with `BlockedByActor.All`).
      540 lines identical on Linux and emulated WarpOS. Approximations, identical on both sides:
      full 8-neighbour graph instead of the dense graph's directed-neighbour pruning (equally
      priced tie routes may differ from the real pathfinder), `CellIsEvacuating`, temporary
      blockers, `ignoreActor`, sub-cells, backward moves and terrain orientation not modelled.
      CAVEAT: the real private `Move` classes have still never been executed against the port.
      Not yet: backward moves, sub-cells, the `Mobile` trait and its wiring into a ticking world,
      height discontinuities, customCost.
      Slice 11 (2026-11-30): `PathFinder.FindPathToTargetCell` (single source) with the
      `HierarchicalPathFinder` (grids, abstract graph, domains, inserted edges, local search
      when close, guided bidirectional search, `Heuristic` / `AbstractNodeForCost`) over the
      world (`engine/hpf.*`; cost + actor blocking, lane bias, `SharesCell` free sub-cells).
      `native/tests/hpf/`: the REAL `PathFinder` on atreides-01a at tick 0, 3,638 queries (12
      mobile actors, `Immovable` and `All`, ties, unreachable / off-map targets, around the
      construction yard and other units), identical on Linux. `SimWorld::IssueMove` evaluates
      `Move.OnFirstRun`'s `PathSearchOrder` (All, Stationary, Immovable, None) with it. Format
      decision: the mission pack gains a `pathing` entry (`PTH1`: heuristic weight, sub-cell
      count, per locomotor cheapest terrain cost + `SharesCell`); the engine refuses a mission
      pack without it. Limits: flat rectangular maps without custom movement layers (PackBuilder
      refuses others), temporary-blocker immovables not exported. 2026-12-01: blocker and cost
      changes update the finders incrementally (`RequireBlockingRefreshInCell` /
      `RequireCostRefreshInCell` mark dirty grids, the next query runs `RebuildDirtyGrids`).
- [~] Port: fixed tick, stable actor IDs, cell occupancy, `Move` activity, one locomotor
      (wheels), pathfinding A*, order-stream consumption.
      *(2026-11-26: actor IDs, cell occupancy + blocking, A*, dense graph and the `Move`
      activity incl. its blocked branches exist as parity-verified pieces with fixtures; they are
      NOT yet assembled into one ticking world with a real order stream. Order-stream consumption
      not started.)*
- [x] C# reference harness: a small utility command that loads the same packed map, issues the
      same scripted order file, and dumps per-tick traces (positions, activity names, RNG).
- [x] Trace comparator in `native/tests/traces/` (tolerance: exact integers only). *(`native/tests/world/compare_world.py`; the C# runs are cached by `native/tests/world/csref.sh`)*
Exit test: the same order file on a route with two equally-good choices produces identical
tick-by-tick traces in C#, Linux C++, and headless WarpOS C++ (binary copied to the board).

### M5 — Playable D2k slice `[~]` *(2026-12-12: every listed feature and more is in -- see §10; the exit test needs the real board, NOT RUN)*
In: selection (single+drag), right-click orders, camera edge/keys, one weapon + warhead +
health/death, shroud/fog reveal, harvest → refinery → credits → production → placement
(`Harvester`/`StoresResources` in `OpenRA.Mods.Common/Traits`, `D2kResourceRenderer.cs`,
`D2kBuilding.cs` for the D2k placement rules), basic HUD (sidebar essentials, credits, icons
from baked chrome), AHI audio output (manual §Audio: ring + CHANNELINFO hook + dcbf/sync).
Still out: aircraft, sandworms, starport, superweapons, full skirmish AI, multiplayer, Lua.
Exit test: on the real board, build 2 unit types, harvest spice, fight one AI-controlled
scripted opponent squad for 10 minutes at 25 ticks/s with 50 Hz display; `OPENRA_AUTO` mode
runs the same scenario unattended; log shows budget breakdown and zero late sim ticks.

### M6 — Expansion + 68k feasibility gate `[~]`
- [~] Add one gameplay system at a time, each with a trace/regression scenario before the next: *(done: sandworms, aircraft + carryalls, starport, superweapons, the campaign bot; open: the skirmish AI)*
      sandworms (`OpenRA.Mods.D2k/Traits/Sandworm.cs`, `AttractsWorms.cs`, `AttackSwallow.cs`,
      `SpiceBloom.cs`), aircraft + carryalls (`OpenRA.Mods.Common/Traits/CarryableHarvester.cs`),
      starport delivery, superweapons, then the skirmish AI (port the minimal trait subset of
      `mods/d2k/rules/ai.yaml`).
- [ ] **68k gate:** cross-build the M4 headless slice for 68060 and time 1000 ticks on real
      hardware. If the sim slice alone blows the 40 ms budget, 68k is re-scoped to a reduced
      variant (fewer actors, slower speed tier, or abandoned) — decision recorded here.
      **Status 2026-12-12 (branch `m68k-gate`): 68k build works; correctness PASS (emulated, Amiberry
      68060); timing NOT RUN on the board.** `native/Makefile.m68k` (bebbo gcc 6.5, `-m68060 -mhard-float
      -O2 -fno-peephole2 -fbbb=-`, no exceptions/RTTI) builds a headless `openra_native` (`--sim`,
      `--simworld [--lua]`, fixtures; `platform/platform_m68k.cpp`): text 1.14 MB, bss 1.37 MB, exe 1.21 MB,
      stack 1 MB (`platform/m68k_stack.c`). Emulated: the M1 RNG fixture is byte-identical to the C# expected
      file and the `--simworld --lua` traces of atreides-01a orders-01a-win (4990 ticks), harkonnen-02a win
      (10700), ordos-08 easy (19000-19999 traced) and atreides-08-port hard (1600-2599) are byte-identical to
      the Linux native traces. One genuine portability bug found and fixed: `NextFloat` (FPU int->float
      rounding, see the log). Emulated sim cost, Orders+Tick only, trace excluded (EMULATED, not a gate
      decision): atreides-01a 0.46-0.54 ms/tick, harkonnen-02a 0.8-3.1 ms/tick (111 actors), atreides-08-port
      7.4-9.2 ms/tick (317 actors), ordos-08 7-36 ms/tick (560 actors, the worst measured). Peak heap
      1.1 MB (01a), 2.3 MB (02a), 7.9 MB (08-port), 14.4 MB (ordos-08), plus ~2.5 MB for the exe's hunks and
      the 1 MB stack. The real-board 1000-tick measurement is still to do (copy `build/m68k/openra_native`
      and a pack, `openra_native --simworld --lua --timing --pack P --orders O --ticks N --trace T`; the
      timing is in `PROGDIR:openra.log`). Decision pending that measurement.
- [ ] Optional: replace static scripted opponent with real AI; decide about multiplayer (§7).

## 6. PackBuilder (host content pipeline)

A C# console project (like `OpenRA.Utility`) that **references `OpenRA.Game`,
`OpenRA.Mods.Common` and `OpenRA.Mods.D2k`** so R8 sprites, palettes, tilesets, fonts and
sound decoding are exactly the reference implementation — no second decoder to drift.

Input: a manifest listing one map (`mods/d2k/maps` or user oramap), required rules files
(subset of `mods/d2k/rules/*.yaml`), sequences, `campaign`-free palette set
(`mods/d2k/palettes.yaml`, `mods/d2k/cursors.yaml`, `mods/d2k/chrome*`), `mods/d2k/Dune2k.ttf`,
and sounds. It resolves traits through the real MiniYaml/FieldLoader stack
(`OpenRA.Game/MiniYaml.cs`, `FieldLoader.cs`), then:

- Errors on any trait outside the supported list (the list lives in this repo, next to the builder).
- Bakes: indexed sprite sheets (per-palette family, remap ranges tagged), tileset → tile
  descriptors + terrain type matrix, map → cell arrays, rules → flat typed key/value records,
  font → glyph atlas + metrics, sounds → mono 16-bit PCM at the AHI rate (22050 Hz default),
  cursor set, and the game-speed ladder.
- Output: big-endian, magic-tagged, versioned pack + a text manifest of what it contained.
  Any format change bumps the version and the engine refuses stale packs loudly.

Prerequisite: run OpenRA once on Linux with the Dune 2000 content installed
(`mods/d2k-content` installer) so the original-game files are available locally. Original D2k
assets are not redistributed with the port; the pack is generated on the user's machine from
their own copy (same policy as OpenRA itself).

## 7. Deferred, deliberately

Multiplayer/lobby (`OpenRA.Game/Network/`, `OpenRA.Server/`): needs threads today and adds
protocol parity obligations. The order-stream architecture keeps it possible later; when (if)
resumed, determinism/sync-hash parity with upstream (`Sync.cs`, `World.SyncHash()`) becomes an
acceptance test before any socket is opened. Lua/campaign scripting (`mods/d2k/scripts`,
`OpenRA.Game/Scripting/`), movies (`Video.cs`, VQA), Discord/Itch/GeoIP services: out.

## 8. Risks & tradeoffs

- **libstdc++ on WarpOS is fragile** (manual §C++): the four fixes are mandatory; the
  `sizeof(std::filebuf)` check goes into CI-style smoke test of the toolchain.
- **`-fno-jump-tables`** turns big switches into branch chains: keep switch counts low in hot
  code; measure, don't assume.
- **No threads** means no overlapped audio decode/AI: everything is budgeted per frame; the
  250-frame stats line is the arbiter of where time goes.
- **Per-frame OS-call budget** (manual §Performance): platform layer must keep the budget to
  the handful listed in the manual; any new platform call in the loop needs justification in
  the log/measurement.
- **Float leakage into the sim** is the likeliest determinism bug; the trace comparator is the
  guardrail — run it in CI-style on every sim change.
- **Memory on smaller boards** (Blizzard PPC class): the 64 MB working-set target may not hold
  with full D2k sprite sets once M6 expands scope; caches are budgeted for that reason.
- **68k viability is unknown** until the M6 gate measurement; the C++ subset (§4) is the
  insurance policy, paid as a small ongoing convenience tax.
- **Converters must be validated by running their output, not by diffing files.**
  2026-11-22: two elf2warpos implementations produced identical loaded images
  (simulate_load skips hunk 0), yet one's 68k stub could not open powerpc.library on
  CyberStorm PPC. Only a run in the emulator exposed it. Same rule for any future tool.
- **Upstream drift**: this tree is a fork point; the port targets this checkout
  (`4cc9a9f629`). Rebasing the C# side is out of scope.

## 9. Open questions (blockers marked ⛔ must be answered before the milestone they gate)

- ⛔ (M2) Exact board/card/RAM of the target machine (Sonnet model, RAM size, P96 vs CGx,
  monitor modes). Needed to interpret measurements; ask the user. Also needed for M0's
  board leg: the deploy script needs `WOS_BOARD_HOST` + `WOS_BOARD_PATH` (AmigaDOS drawer).
- ~~(M0/M2) MOS2WOS overlay location~~ **RESOLVED 2026-11-22**: working toolchain confirmed
  from the civctp2 build (`/home/mirek/civctp2/Makefile.warpos` +
  `ctp2_code/os/amiga/warpos/Makefile.wos.gcc.common`): cross-gcc at
  `/home/mirek/ppc-amigaos-gcc/native-build/root-cross/bin` (adtools ppc-amigaos-gcc 8.4.0),
  MOS2WOS overlay at `/home/mirek/Downloads/gg/ppc-warpos` (startupwos.o, end.o, newlib,
  libstdc++.a). `native/Makefile.wos` adopts those paths and the proven flags
  (`-mcall-sysv -maix-struct-return` etc. — see the makefile comments for the measured
  failures each prevents). WarpOS hello-world builds and converts (see M0 checklist).
  The 68k track's toolchain (for M6) also exists: bebbo m68k-amigaos-gcc 6.5 at
  `/opt/amiga` (`Makefile.amiga68k` pattern: `-m68060 -mhard-float -noixemul
  -fno-peephole2 -fbbb=-`).
- (M0, ask) ~~The vendored converter tools~~ **RESOLVED 2026-11-22**: the C converter
  (civctp2's `elf2warpos.c`) is canonical and vendored under `native/tools/elf2warpos/`;
  the python twin was removed after its stub failed on CyberStorm PPC (see
  `native/tools/VENDORED.md` and M0 checklist).
- (M1/M4) Host .NET for C# baseline/parity runs: SDK 10.0.404 installed at
  `/home/mirek/.dotnet10` (system SDK is 8.0.134, too old for this tree's `net10.0`
  target). Export `DOTNET_ROOT=/home/mirek/.dotnet10` and prepend to PATH.
- (M2) Emulator clock: the frozen-clock report was the PPC nap; the waker task
  (2026-11-23) fixed it and timestamps advance in Amiberry. Longer RTG runs
  now complete. Real-board timing remains unmeasured.
- (M3) Does the target AHI setup exist on the board (AHI preferred mode, mixing rate)?
- (M5) Target RTG resolution: default plan assumes 640×480 8-bit; confirm against the
  card's mode list. (M0 hello-world already runs 640×480.)
- (M6) Whether the user actually wants multiplayer after the single-player loop works.

## 10. Current status

- 2026-12-12 (mid agent, worktree skirmish-game, branch `skirmish-game`): **skirmish playable end to end on Linux** -- the skirmish map packs
  now carry all game art and sounds (PackBuilder `d2kskirmish`: the campaign exporters once per faction, entries that differ by faction named
  `<name>#<faction>`, shared sprites; 21.8-23.2 MB per map, 15.6 MB of it PCM sounds; palette = `<outdir>/skirmish.palette`), `Game::StartSkirmish`
  builds the world from the lobby setup, lobby colours are built at runtime (OpenRA's PlayerColorRemap over the D2k ramp 240..255 -> palette banks
  128 + 16 * slot, 4 of the 8 banks used), art / voices / speech keyed to each owner's / the local faction, camera on the local MCV, conquest result
  panel from `SkirmishWinState`, skirmish save games (header = FormatSkirmish lines; load = StartSkirmish + replay + hash check), lobby option
  Starting Units + `allybuild False` for team games + `botoff` (the AI plays economy-only until packages B / C), lobby game speed = the pace of the
  sim clock. Gate 49 identical with the new packs (28 / 28), `saveload/run.sh` PASS, new gate 51 `tests/skirmish_game/run.sh` PASS. WarpOS /
  m68k builds: 0 warnings. WarpOS emulator / board: NOT RUN.
- 2026-12-12 (mid agent, worktree ai-economy): **skirmish AI package A** -- BOT3 pack entry (`bot3`, every ModularBot module's settings by reflection), the native bot
  registry (condition gating, TraitEnabled redo, order issue, RespondToAttack / positions / idle-units / unit-request plumbing, LINQ kit `botkit.h`), the economy modules
  (UnitBuilder, McvManager, ResourceMap grid, Harvester incl. the path search with avoidance bins, BaseBuilder skirmish gaps) and the skirmish integration (`bot3@P`,
  `SkirmishBots`, bot-flavour AutoTarget table). Gate 50 "skirmish AI economy identical to OpenRA": Omnius / Vidious / Gladius vs idle, AI vs AI, worms, three more maps
  incl. four AIs -- every tick identical (30000 / 12000 ticks), SquadManager / SupportPower / BuildingRepair removed from the bots (packages B / C; hooks in
  `botsquad.cpp` / `botsupport.cpp`, `docs/porting-ai-infrastructure.md`). Board / emulated WarpOS: NOT RUN.
- 2026-12-12 (mid agent, worktree skirmish-world, branch `skirmish-world`): **skirmish world, phase 1 (no AI), tick-identical to
  C#** -- gate 49 (28 fixtures, 400-11000 ticks) is identical in the C# WorldHarness and the native sim. `HeadlessWorld.CreateSkirmish`
  builds OpenRA's own lobby (Slots = the map's playable players, Clients from the `skirmish ...` order-file lines, LobbyOptions, seed;
  orders are delivered per owning client by `SplitConnection`), so CreateMapPlayers / the player random (faction + spawn draws) /
  SpawnStartingUnits (classes none, carryall, light, heavy) / CrateSpawner / ActorSpawnManager / ConquestVictoryConditions are
  OpenRA's code. PackBuilder `d2kskirmish MAP CONTENT OUT.pack SUPPORT` writes a SIMULATION pack (art / sounds for the game are a
  later step): the sim entries once per lobby player count (`world@2`, `world@3`, ..., from a reference lobby with that many clients;
  `PackFile::SetEntrySuffix`), the faction-dependent templates once per faction (same name appended, "variants"), and `skirmish`
  SKM1 (players, factions, spawn points, starting-unit classes, option defaults, prerequisites of factions / tech levels / the
  autoconcrete box, crate spawner, MustBeDestroyed + OwnerLostAction per type). `SimWorld::SkirmishStart` (engine/skirmishworld.cpp)
  does the lobby start natively; Tick runs conquest (a player with no required units loses -- `shortgame` default: the
  RequiredForShortGame types -- its units die by OwnerLostAction, the last team standing wins; Spectating players are allies
  of every combatant like Player.RelationshipWith). Options: techlevel, startingcash, startingunits, crates (CrateSpawner,
  Duration, HideMap, faction masks), creeps (worms), explored, fog, shortgame, separateteamspawns. Also new: Armament.FireDelay
  (the grenadier). Deviations (reasons in `docs/porting-agent-log.md`): bot slots are human slots until phase 2; the thumper crate
  gives nothing (its deploy is not ported); `allybuild` must be False in a game with teams (ally build radius not ported);
  water crates abort. Maps built: pasty-mesa, mount-idaho, the-duell (.oramap), worm-graveyard (4 players, 2-4 played).
  Not done: art / sound / UI for skirmish packs, `Game::StartSkirmish`, colours, save games, board and emulated WarpOS runs.

- 2026-12-12 (lead): **skirmish AI plan (phase 2)** -- modules d2k uses (mods/d2k/rules/ai.yaml): SupportPower, Harvester,
  ResourceMap, BuildingRepair, McvManager for all three; BaseBuilder / SquadManager / UnitBuilder per personality (Omnius,
  Vidius, Gladius). Not ported because d2k never instantiates them: PowerDown, CaptureManager, Minelayer, McvExpansion, and
  the Air / Naval squad states (no AirUnitsTypes / NavalUnitsTypes in d2k). Module settings travel in a new pack entry
  (BOT3, PackBuilder), never YAML at runtime. Determinism: one bot random stream exactly as the harness already pins it
  (MersenneTwister(0) per module tick, TraitEnabled redraws), .NET HashSet order via DotNetSet, AttackOrFleeFuzzy's double
  arithmetic reproduced operation for operation (IEEE doubles; the PPC has an FPU). Packages: A economy/base (shell,
  UnitBuilder, McvManager, ResourceMap grid, Harvester, BaseBuilder skirmish gaps), B combat (SquadManager + states +
  fuzzy, target types, range / path probes, BuildingRepair), C SupportPower decisions + bot-vs-bot fixtures.
- 2026-12-12 (skirmish-ui, branch `skirmish-ui`): **skirmish lobby UI + game flow done on Linux** (`native/game/skirmish_lobby.cpp`,
  `skirmish_flow.cpp`): map chooser (ui.pack `skirmish.<n>` + `skp.<dir>` previews from PackBuilder D2kUi, 42 Conquest maps listed,
  only those with a pack present are offered), lobby (you + 3 AI slots limited by the map's players / spawns, faction, 16 preset colours,
  team, spawn incl. clicking the preview, options gamespeed / techlevel / startingcash / crates / creeps / explored / fog), settings kept in
  openra.ini `[skirmish]`, Start -> `Game::StartSkirmish(const SkirmishSetup&, FrameBuffer&)` (a STUB until the world agent lands),
  conquest result panel, pause menu "Abort Game" back to the lobby. Open: runtime player-colour banks for the chosen RRGGBB (renderer), save games of skirmish
  (TODO in savegame.cpp). WarpOS board / emulator: NOT RUN.

- 2026-12-12 (lead): **skirmish started** (scope in §1). Phase 1: skirmish world + harness (map packs, slots, spawns,
  starting units / cash, options, ConquestVictoryConditions) and the lobby UI / game flow, in parallel on the shared
  `native/engine/skirmish.h`. Phase 2: the ModularBot modules (economy / base, combat / squads, the rest), parity-tested in
  bot-vs-bot games. Board: NOT RUN.

- 2026-12-12 (lead): **campaign complete in parity** -- all 42 D2k campaign missions have win orders that are tick-identical
  in the C# reference and the native sim (gates 42/43/45; the 14 late ones use DeveloperMode orders, which campaign-rules.yaml
  enables). Emulated WarpOS full game replays them (`--fast`). Scope additions recorded here: DeveloperMode orders (gate 46),
  music streaming + settings menu, replay-based save games, power down / stances / force-fire ground (gate 47), packages A-D
  (building / effect / unit rendering, UI chrome + controls). Board (A4000) validation of all of this: NOT RUN (user's call).
  Still out: skirmish + its AI, multiplayer, movies; 68k gate in progress.

- 2026-12-12 (mid agent, worktree devmode): **DeveloperMode orders (scope addition)** -- OpenRA's developer mode is enabled by the
  campaign rules (`campaign-rules.yaml`: `DeveloperMode: CheckboxEnabled: true`; the single-player host has one non-bot client, so
  `Enabled` is always true) and its orders are legitimate campaign orders. The native sim now resolves them like C#'s
  `DeveloperMode.ResolveOrder` (`engine/devmode.cpp`, `SimWorld::DevOrder`): `DevGiveCash` / `DevGiveCashAll` / `DevAll`'s cash,
  `DevFastBuild` (item build time 0, starport delivery 0), `DevEnableTech` (every queue item buildable, no queue / item / build limits,
  support powers without prerequisites), `DevFastCharge`, `DevUnlimitedPower` (PowerManager totals 0 / 0), `DevBuildAnywhere`,
  `DevGiveExploration` / `DevResetExploration`, `DevKill` / `DevHeal` / `DevDispose`. Order file verbs (`orderfile.h`):
  `<tick> @<player> DevGiveCash [amount]`, toggles `@<player> DevFastBuild ...`, `@<player> DevKill|DevHeal|DevDispose <actor|#id>`;
  the C# WorldHarness parses the same lines (additive). Pack format: the `shroud` entry is now v6 (the per-player byte is a flags byte:
  bit 0 IsBot, bit 1 Playable; v5 packs are still read, Playable = !IsBot) and PackBuilder refuses a DeveloperMode with other defaults
  than the modelled ones (Cash 20000, no toggle on). NOT modelled (the native run aborts or refuses): `DevVisibility` / the
  shroud part of `DevAll` (Shroud.Disabled aborts), `DevGrowResources`, `DevPlayerExperience`, `DevLevelUp` (all four done in the gaps-sim entry above); `DevEnableTech` only
  knows the types of the mission pack (PackBuilder exports what is reachable by prerequisites; ordering another type is refused).
  Gate step 46 (7 order files on atreides-02a, harkonnen-08-nuke, atreides-08-port): native identical to OpenRA on every tick.
  WarpOS parity / board: NOT RUN.

- 2026-12-12 (mid agent, worktree gaps-sim): **remaining sim gaps, gate 48** -- DeveloperMode's Shroud.Disabled (`DevVisibility` / `DevAll`: every
  cell visible + explored for the player, HiddenUnderFog / FrozenUnderFog actors visible, AutoTarget / orders reach them), `DevLevelUp` (actor order),
  `DevPlayerExperience` (PlayerExperience, kills add to it; traced as "Y" lines only for players given the order; capture / repair / resupply experience
  is score only, not simulated), `DevGrowResources` (no ISeedableResource exists in d2k: the order changes nothing, PackBuilder refuses SeedsResource);
  atreides-02b's `outpostnopower` (disabled = powerdown only: ECO power byte bit 2); **frozen actors as order targets** (`IssueAttackFrozen` /
  `IssueCaptureFrozen`, order file verbs `AttackFrozen` / `ForceAttackFrozen` / `CaptureFrozen`, UI queries `FrozenTargetable`, `FrozenActorAtCell`,
  `CanAttackFrozen`, `CanCaptureFrozen`); **impact validity** -- pack entries `impf.<weapon>` (IMF1, additive) carry each CreateEffect warhead's
  filter, the sim evaluates `CreateEffectWarhead.IsValidImpact` at the warhead's place in the impact and puts a per-warhead bit mask into the
  cosmetic sound / explosion events; the game skips the invalid ones (impact sounds, explosions). Eight fixtures identical to C# on Linux
  (`orders-gaps-*.txt`); WarpOS builds 0 warnings, emulated / board NOT RUN.
- 2026-12-12 (mid agent, worktree gaps-ui): **UI / render gaps** -- power on / off sounds (EnablePower / DisablePower, pack `speech.*` entries), the stance
  bar (four buttons, highlight = the selection's stances, click = SetUnitStance, saved), typed text input (`InputState::text`: SDL_TEXTINPUT; WarpOS
  keymap.library `MapRawKey` with a US-table fallback) used for save names, frozen actors drawn from the sprites recorded while they were visible,
  the shadow of a carried unit under its carryall, the sandworm's idle lightning. A frozen-target right-click hook is in place, disabled until the
  sim has the query. Cosmetic only (no sim change; gate traces untouched); Linux screenshots + saveload PASS, WarpOS builds; emulated / board NOT RUN.
- 2026-12-12 (mid agent, worktree simgaps): **sim gaps closed, gate 47** -- the PowerDown order (power 0, "disabled" = lowpower || powerdown for
  the outpost's vision / the turret / the palace; UI key X + sidebar Power button + cursor + offline sign + tint), unit stances (SetUnitStance, target
  cancelling on a more restrictive stance, stance-gated AutoTarget priorities in the pack; Alt+A/S/D/F), force fire on terrain (`ForceAttack` on a cell;
  Ctrl + right click), all recorded in save games; an Attack on an air actor no weapon fits could not be reproduced as a divergence (fixture kept).
  Six fixtures (engine/simgaps.cpp, `orders-simgaps-*.txt`) identical to C# on Linux; WarpOS emulated / board NOT RUN.
- 2026-12-11 (mid agent, worktree music-settings): **music + settings menu** -- `music.pack` (PackBuilder `d2kmusic`, entries
  `playlist` `MPL1` + `mus.<id>` `MUS1`, the 17 real tracks kept as IMA ADPCM: 45.7 MB, PCM would be ~179 MB) streamed from disk by
  `audio/music.*` (4 KB reads, ~1 per 18 frames, 11 KB/s; ring 32 KB; OpenRA's MusicPlaylist: shellmap "options" over the menus,
  random start + next/shuffle/repeat in a mission, "score" at game over) into the existing mixer; the Settings screen
  (`game/settings_menu.cpp`: Audio / Input / Game / Display tabs, sliders, music player) persists the audio prefs in openra.ini.
  Default sound / music volume now 50 % as OpenRA's (sound effects were at 100 % before). Linux checked (decoded output equals the
  reference ADPCM decode x gain; loops, track changes, score at game over); WarpOS builds; board / emulator run NOT RUN.
- 2026-12-12 (mid agent, worktree saveload): **save / load games, replay-based** -- a save is a text file `PROGDIR:saves/<name>.orsave`
  (header + lobby options + every applied player order in OrderFile format + state hash; also a valid `--replay` file); load starts the
  mission as a replay, runs the sim silently to the saved tick with a progress bar, checks the hash (mismatch: warning dialog, play on).
  Pause menu "Save Game" (new / overwrite / delete with confirmation, no free-text name: the input layer has no typed characters yet),
  singleplayer menu "Load Game". Code: `game/savegame.cpp`, `platform/files*.{h,cpp}`. Linux round trip bit-identical (traces); emulated
  WarpOS: save, list, load (hash ok), delete work. Load time ~ the `--fast` time to that tick (Linux harkonnen-02b 20025 ticks: 2.2 s
  `--fast`, 4.0 s paced loop; board estimate ~55 s, see the log). Board run: NOT RUN.

- 2026-12-11 (mid agent, worktree ui-buildings): **render package A, building rendering** -- new pack entry `bld.<image>`
  (`BLD1`, PackBuilder `D2kBuildingArt.cs`), drawn by `game/render_buildings.cpp`: WithMakeAnimation (make frames, a sale
  backwards), WithCrumbleOverlay, WithBuildingPlacedOverlay (conyard crane), damaged / critical body art
  (RenderSprites.NormalizeSequence), WithDamageOverlay fire (from the sim's own overlay state), WithProductionOverlay,
  WithDockedOverlay, WithDeliveryOverlay, WithRepairOverlay, WithSupportPowerActivationOverlay, the low-power darkening
  (WithColoredOverlay@IDISABLE). Read-only sim queries (`SimWorld::BuildingMakeFrame / IsProducingAt / MostLikelyProducer /
  IsDelivering / IsRepairingUnit`, `engine/renderq.cpp`, `capture.cpp`): no behaviour change, traces identical. **Every
  mission pack must be rebuilt** (old packs load, buildings are drawn as before; +1.4..2.8 MB per pack). Not done: WithIdleAnimation
  (sandworm, not a building), WithColoredOverlay@husk, powerdown. WarpOS board run NOT RUN.
- 2026-12-11 (mid agent, worktree ui-units): **render package C: unit animations** -- `uart.<type>` (`UAR1`, PackBuilder
  `D2kUnitArt.cs`) drawn by `Game::DrawUnitBody` (`native/game/render_units.cpp`): infantry run / shoot / prone / idle
  (WithInfantryBody.cs, state read from the sim's own port), harvester dock / dock-loop / harvest puff, ornithopter rotor,
  WithShadow for aircraft, cloak alpha, sandworm mouth / sand + make animation. Sim untouched; **every mission pack must be
  rebuilt** (+4.2 % size). Shortcuts: dithered translucency; worm lightning and muzzle flashes left out; worm / cloak /
  harvest puff not yet seen on screen. WarpOS board run NOT RUN.
- 2026-12-12 (mid agent, worktree ui-chrome): **package D, UI chrome + controls** -- `chromeart` (`CHR1`) pack entry (selection
  bounds, decorations, placement overlay, support power icons; PackBuilder `D2kChromeArt.cs`), `game/ui_chrome.cpp` (selection
  box / bars / rank / repair wrench / PRIMARY / pips / control group digits, frozen actors, placement preview, power icons,
  move-blocked cursor) and `game/controls.cpp` (S stop, D guard, A attack-move, F deploy / primary, Z / C sell / repair modes +
  sidebar buttons, Ctrl+X scatter, Q / W select, H / N base / harvester, Help to selection, E R T Y I U O production tabs, 1..0
  control groups, Ctrl force fire, Alt force move, engineer capture by right click, production hold / cancel / batch of 5). New
  orders reach the sim through the replay path (`IssueStop / IssueGuard / IssueScatter / PauseProduction`); gate 41 (Atreides 02a,
  1800 ticks, Stop / Scatter / Guard / RepairBuilding / PauseProduction / CancelProduction) identical to OpenRA, all 41 host gates
  PASS (Linux; WarpOS parity NOT RUN, board NOT RUN). Not done: PowerDown (not in the sim), stances, upgrade star, F-key
  production slots, ground force fire; see the 2026-12-11 package D log entry. **Every mission pack and ui.pack must be rebuilt.**
- 2026-12-11 (mid agent, package B): **combat effects** -- projectiles in flight (Bullet / Missile / GravityBomb image, shadow,
  trail, contrail), impact explosions (CreateEffectWarhead, all warheads), FloatingSpriteEmitter smoke (units, buildings, husks),
  WithDamageOverlay fire, husk fire (decoration conditions), the sandworm's sand trail. New pack entries `fxw.<weapon>`
  (`FXW1`), `fxa.<type>` (`FXA1`), `fxf` (`FXF1`) (PackBuilder `D2kEffectArt.cs`); drawn by `game/render_effects.cpp` from
  read-only sim views (`SimWorld::ProjectileViews / ImpactEvents`, no draw, trace unchanged). **Every mission pack must be
  rebuilt** (old packs load and show no new effects). d2k has no WithMuzzleOverlay; WithAttackOverlay (worm) left out. Board /
  WarpOS run NOT RUN.

- 2026-12-11 (lead): **building bibs + idle overlays** -- `bib.<type>` (`BIB1`) and `ovl.<type>` (`OVL1`) pack entries
  (PackBuilder D2kImages), drawn by Game::DrawBibs / DrawOverlays (WithBuildingBib.cs, WithIdleOverlay.cs): the refinery /
  factory tops, outpost dish, research lights, wind trap zaps. Every pack must be rebuilt. Next: the 27 missing campaign
  wins (three worktree agents), then render packages A-D (make animation, effects, unit anims, UI chrome) and controls.

- 2026-12-11 (mid agent): **combat sounds** -- weapon `Report`, warhead `ImpactSounds`, `DeathSounds` "Die" voices played
  (Armament.cs, CreateEffectWarhead.cs, DeathSounds.cs; Sound.cs / OpenAlSoundEngine.cs for the attenuation). New pack
  entries `wsnd.<weapon>` (`WSN1`) and `dsnd.<type>` (`DSN1`), voices of the runtime types, more `snd.*`: **every mission
  pack must be rebuilt** (old packs still load and play, silent in combat). The sim only emits cosmetic events
  (`SimWorld::SoundEvents`, no draw, no trace change); `Sounds` has 16 channels, positional attenuation, instance limit.
  Shortcuts: no fog gating (OpenRA has none), impact sounds without the valid-actor/terrain check, nothing beyond ~70
  cells, `StartBurstReport` unused. WarpOS board run NOT RUN (sound heard on the A4000 not yet checked).
- 2026-12-12 (wins-harkonnen worktree): **Harkonnen campaign wins 03a, 03b, 04, 05, 06a, 06b** (C# identical, C# records
  "W Harkonnen Won"; gate step "Harkonnen campaign wins"): controllers in `native/tests/world/controllers/harkonnen/`
  (ctl.py re-simulating, ictl.py on the interactive `--simworld --interactive` mode from the Ordos worktree). Sim: the Lua actor
  `Stance` property (harkonnen-04's explosion crate). harkonnen-07 (capture works, the base is overrun by the Atreides / Corrino
  waves), 08 (defence fails), 09a, 09b (4-5 enemy bases on 130x98 maps): not won, see the log. WarpOS NOT RUN.
- 2026-12-12 (wins-ordos agent): **Ordos campaign wins** -- verified win orders (C# identical to the win tick + margin, "W Ordos
  Won" in the C# trace) for ordos-02a (9280 ticks), 03a (14000), 04 (33480), 05 (40040), 06a (35680) via the new interactive
  `--simworld --interactive` controllers (`native/tests/world/controllers/ordos/`), gate step 41. Sim: AutoTarget.Damaged ignores
  a dead attacker (`simworld.cpp:2431`), PackBuilder adds Transforms targets of templates (`D2kEconomy.cs:907`, every pack
  rebuilt), Turreted yaw by quaternion. ordos-06b / 07 / 08 / 09a / 09b not won (log 2026-12-12). Linux parity PASS for the
  five; WarpOS parity NOT RUN.

- 2026-12-01 session 40 (worktree agent): **Atreides 05 win + capture / sell / repair pad** -- gate 35 now 8 runs: the four
  earlier ones plus `orders-05-win` (engineers capture the Harkonnen barracks 10371, Atreides win 10446), `-starport` (the
  starport captured: contraband frigate, the Smugglers' wind traps sold by Lua), `-sell`, `-repair`; results in the session 40
  log. Ported (engine/capture.cpp): Captures / CaptureManager / Capturable, CaptureActor + Enter, MoveAdjacentTo,
  LocalMoveIntoTarget, Actor.ChangeOwnerSync (target generations), Trigger.OnCapture, Sellable / Sell / SpawnActorsOnSell,
  the make animation of runtime buildings (build-incomplete), Repairable / Resupply / RepairsUnits, actor.Patrol (no fixture
  reaches it). Packs: units UNT3, economy ECO7 (every pack must be rebuilt). UI: IssueCaptureAt / CanCapture, Sell / CanSell,
  IssueRepairAt / CanRepairAt, Actor::buildIncomplete / generation. Not delivered: starport purchases (BulkProductionQueue /
  ProductionStarport), 06a / 06b (PackBuilder stops at siege_tank's AttackFrontal TargetFrozenActors and large_gun_turret's
  low-power pause; Lua Map.ClosestEdgeCell missing).

- 2026-12-01 session 39 (worktree agent): **Atreides 04 win + Atreides 05 (partial: no win fixture)** -- gate 34 gained
  `orders-04-win` (15500, Atreides win 15244; generated by stepping the native world, then compared with OpenRA); gate 35
  (05: prod 20000 easy, lose 8500 (lost 8177), normal 20000, hard 20000) all compare_world identical: Linux PASS; WarpOS
  parity NOT RUN. Ported (engine/carryall.cpp): AutoCarryall / Carryall / AutoCarryable / Carryable / CarryableHarvester
  (the Harkonnen carryall ferrying harvesters: FerryUnit, PickupUnit, Land on an actor, AttachUnit, the "notmobile" pause
  and its cell-cache refresh), map aircraft creation, the carryall's airborne / cruising RevealsShroud pair (shroud v5),
  transit-only building cells (repair pad), footprint triggers (shared trigger ids with proximity triggers), the frigate
  (non-sliding, hovering Cargo transport), CVec, Utils.FormatTime, HSLColor.FromHex; a Lua error now aborts. Found by the
  04 win trace: husks targeted their spawn position (now CenterPosition), death-spawned crates / debris sat at the
  victim's centre (now their cell). Packs: shroud v5, economy ECO6 (every pack must be rebuilt). UI: SimWorld::CargoOf /
  CarrierOf. Not delivered: an 05 win (needs Captures / CaptureManager / CaptureActor + owner change); repair pad
  orders (RepairsUnits / Resupply), starport purchases (BulkProductionQueue / ProductionStarport), actor.Sell and
  actor.Patrol (abort when reached).

- 2026-12-01 session 38 (worktree agent): **Atreides 04, strict parity (partial: no win fixture)** -- gate 34
  (prod 20000 easy, lose 16000, normal 16000, hard 9500, all compare_world identical incl. turret facings as "U"
  lines): Linux PASS; WarpOS parity PASS on the A4000 (4 runs, aeb83945aa); C# baseline PASS (509/0/2); gates 1-34 PASS. Ported (engine/turret.cpp
  and the files named in the log): AttackFollow + AttackTurreted + Turreted (IOverrideAutoTarget, opportunity fire,
  AttackFollow's AttackActivity), several armaments per actor (the fremen), Armament recoil, Bullet.Blockable +
  BlocksProjectiles (walls), LineBuild placement, map spice blooms and blooms killed by damage, SpawnActorOnDeath
  offsets, Harvester.Created's FindAndDeliverResources for produced harvesters, actor.Guard (AttackMove + Follow),
  ActorMap proximity triggers, Actor.Create, Beacon.New (no-op), WVec / WPos+WVec, Player.Color; actors created
  during the trait phase tick from the next tick (TraitContainer span). Packs: combat CMB6, economy ECO5, units UNT2
  (every pack must be rebuilt). UI: SimWorld::TurretFacing, WallConnections. Not delivered: an 04 win fixture (no
  scripted order file found that beats the Harkonnen); repair_pad and mcv are not exported (ordering one aborts).

- 2026-12-01 session 37 (worktree agent): **Atreides 03a / 03b above easy, strict parity** -- the three gaps
  session 36 left are closed (gate 33, 4 runs, Linux PASS; WarpOS parity PASS on the A4000, session 38; gates 27-32 still
  identical). (1) The campaign bot: the harness client is now the host (IsAdmin), so OpenRA activates the
  map's bot players as the real single-player game does (before, no ModularBot ever ticked in the harness);
  the bot modules draw from their own MersenneTwister(0) in place of the clock-seeded World.LocalRandom
  (harness BotTickSwap, native SimWorld::botRandom_). Ported (engine/bot.cpp): ModularBot (orders issued
  ceil(n/5) per tick, taking effect on the UI's net-frame schedule in issue order), ResourceMapBotModule's
  first-tick draw (it is no ConditionalTrait: it ticks for every bot), BaseBuilderBotModule +
  BaseBuilderQueueManager (rally points, building choice, refinery / building placement, cancel after
  failures, ActorIndex HashSet order), player.GrantCondition, CancelProduction, D2kBuilding's
  ConcretePrerequisites per owner (campaign bots get auto concrete), UnloadCargo's blocked exits (found by
  03a hard). Difficulty: order-file line `lobby difficulty normal|hard` (harness and --simworld);
  SimWorld::SetLobbyOption for the game. (2) actor.Deploy (Transforms -> sandworm.script, WithMakeAnimation
  pausing Mobile). (3) The effect pass ticks every effect kind in World.Add order. Packs: economy ECO4, new
  "bot" BOT1 (every pack must be rebuilt). Atreides 04 / 05: NOT started beyond analysis (see the session 37
  log: turrets, walls, capture, repair pad, starport, player carryalls, proximity / footprint triggers).
- 2026-12-01 session 36 (worktree agent): **Atreides 03a and 03b, strict parity** -- both maps run
  identically to OpenRA with their Lua scripts (the Ordos campaign AI included) for 20000-tick games, a
  win and a loss each, plus debris / crates (gate 32, 7 runs, Linux PASS; WarpOS parity PASS on the A4000, session 38; gates
  27-31 still identical). Ported: a map refinery's FreeActorWithDelivery run in its constructor while the
  map loads (carrier + cargo are pack records in ActorID order, WLD2 in-world flag, ECO3 load deliveries),
  the Upgrade queue and its actors without IOccupySpace (never in the ActorMap or the trace; Production.Produce
  without an exit), ProductionProperties.Produce (WaitFor), player.HasPrerequisites, Trigger.OnBuildingPlaced,
  armaments firing Bullets (Bazooka / Rocket: troopers, quads; inaccuracy and firepower modifiers),
  StoresPlayerResources.Killed, runtime crates in the ActorMap (SpawnActorOnDeath of the debris),
  AffectsShroud's first-tick update (cachedRange starts at zero). Packs: WLD2, ECO3 (all six maps must be
  rebuilt). Not ported (Lua error, not silent): player.GrantCondition (03a/03b above easy: the
  BaseBuilderBotModule), 03b's HarvesterDebris.Deploy (Transforms into sandworm.script when damaged below
  half). New UI API: SimWorld::HasPosition (false for upgrades).
- 2026-12-01 session 35 (worktree agent): **Atreides 02a and 02b, strict parity** -- both maps run
  identically to OpenRA with their Lua scripts (campaign.lua, utils.lua, the map script and its
  campaign AI) for 20000-tick games, a win and a loss each (gate 31, 7 runs, Linux PASS; WarpOS parity
  NOT RUN). Ported: ActorMap position bins + FrozenActorLayer partitions (the enumeration order of
  FindActorsInCircle / FrozenActorsInCircle: SpreadDamage, AutoTarget, worm scans, bullets,
  Map.ActorsInCircle) -- the first known approximation is gone; every ClassicProductionQueue per player
  (Infantry, Vehicle, ...), Production / Exit / RallyPoint / PrimaryBuilding, LeaveProductionActivity /
  ReturnToCell, RepairableBuilding, Cargo + UnloadCargo + Reinforcements.ReinforceWithTransport (the
  carryall waves), crates (Crate.OnCrush, all crate actions' shares), the outpost's low-power reveal,
  Actor.CurrentActivity skipping done activities, and the Lua API the scripts call (Trigger.OnDamaged /
  OnKilled / OnAllKilled[OrCaptured] / ClearAll / OnAnyProduction, player.Build / IsBot / IsAlliedWith /
  GetGroundAttackers, actor Stop / Move / AttackMove / CallFunc / Wait / Kill / Health /
  StartBuildingRepairs, Map.ActorsInCircle / TerrainType, CPos / WPos / WDist, Camera.Position). Packs:
  ECO2, CMB5, SCR3, shroud v4 (all four maps must be rebuilt). Still approximated: a carryall killed
  while landed aborts (the delivering carryall is airborne and cannot be targeted; the script's
  carryall.reinforce is ground-targetable for ~35 ticks with 20000 HP: 39 trikes did 9000 -- no fixture
  reaches it). Next: board parity of gate 31, the game UI for the new queues / rally points, 03a.
- 2026-12-01: **Atreides 01a plays to the end on the A4000** (menus, mouse, sidebar production,
  placement, fog, combat, harvesting, Lua mission script, speech on CA0106 16-bit). Board parity
  of gates 27 (4), 28 and 29 (lua, win, lose, long 20000 ticks) identical to OpenRA. Sign-off run:
  the winning order file replayed through the game reaches "Accomplished" (video). 01b runs.
  Gate 30 (husks, crushing, veterancy, concrete damage, two refineries, carryall landing,
  nudging; 01a and 01b) identical on Linux and on the board. Plan phases P0-P9 are done for
  01a/01b. Still reachable but approximated (silent, rare): splash damage on several actors in
  one blast visits victims in actor order; a carryall killed while landed aborts.
  Next: the later campaign missions (02a+), radar (outpost), music.
- 2026-12-01 session 34 (worktree agent): **the rest of a game of 01a / 01b, strict parity** --
  new pack entry `units` (UNT1, PackBuilder `D2kUnits.cs`, native `engine/units.cpp`); `combat` CMB4
  (DamagesConcrete, death traits with condition truth tables, attack-move flags on priorities);
  `script` SCR2. Ported: concrete damage (BuildableTerrainLayer.HitTile/RemoveTile), veterancy
  (GivesExperience, GainsExperience and the rank modifiers; found unlisted: infantry rank up after
  two kills), GrantConditionOnDamageState speed, ChangesHealth (harvester, carryall, elite, husks),
  husks (SpawnActorOnDeath with harvester-empty, Husk, Drag, DragAndCrush, GrantRandomCondition),
  conditional FireProjectilesOnDeath (full harvester shrapnel), ScalePowerWithHealth on damage,
  crushing (blooms in the ActorMap, Crushable per locomotor, Mobile FinishedMoving/EnteringCell),
  Target.RequiresForceFire, DockExts.ClosestDock occupancy cost, Aircraft.FindLandingLocation and the
  Land holding pattern (FlyIdle), NotifyBlocker / Nudge / CellIsEvacuating (found unlisted: units
  bumping into each other), D2kBuilding kills via Health, the campaign bot's attack-move
  ignore-creeps. Gate 30 (6 runs: veteran, husk, crush, tworef, carryall, 01b-rest) Linux PASS;
  WarpOS parity NOT RUN. Still not modelled: a carryall killed (aircraft husks, only while landed;
  aborts), SpreadDamage victim order (ActorMap bins), see the session 34 log.

- Last updated: 2026-12-01 session 33 (worktree agent: P9 long game -- bloom, worms, building deaths). Before: 2026-12-01 session 31, 2026-11-30 session 28. The plan approved on 2026-11-30 (menu, settings, mouse,
  Atreides 01a playable; strict C# parity; Lua 5.1; D2k look) replaces the milestone order above
  as P0..P9 (see `next_steps.md`). Done: P0; P1 (mouse, software cursor, edge/drag scroll, board
  verified); P2 (D2k-look main menu over the live map, mission browser with the real campaign
  list and briefings, settings in `openra.ini`, pause menu; board verified); P3 (mission data
  from the REAL d2k rules via ModData: actors, images per facing, sprites read back from OpenRA's
  sheets and checked against the source frames, gate 23); P4 in progress: OpenRA's real world runs
  headless as the parity reference (`native/tests/world/csharp`, OpenRA.WorldHarness); the native
  world (`engine/simworld.*`) starts from OpenRA's exported tick-0 state and applies Move orders on
  OpenRA's net-frame schedule; on the board units can be selected and moved with the mouse.
  Parity on 01a: every actor identical to OpenRA on every tick (positions, facings, activities,
  health, SharedRandom draw count) for 400 ticks of `orders-01a.txt` and 1000 ticks of
  `orders-01a-combat.txt` (gate 27; Linux PASS, WarpOS PASS 2026-11-30: both board traces identical to C#).
- 2026-12-01 (worktree agent): a long game of 01a, strict parity -- the spice bloom bursts
  (SpiceBloom.SeedResources, FireProjectilesEffect, Bullet, CreateResource warhead +
  ResourceLayer.AddResource, FireWarheadsOnDeath BloomExplosion, SpawnActorOnDeath -> new spawn point
  with KillsSelf's lifetime draw), sandworms (ActorSpawnManager + ActorSpawner, Sandworm + Wanders,
  AttractsWorms noise, AttackSwallow's SwallowTarget, SwallowActor, ChanceToDisappear,
  HarvesterInsurance's new harvester by carryall, RevealOnFire), RevealOnDeath's WinState check, and
  damaged / destroyed buildings (WithDamageOverlay's draws and animation timing, FireProjectilesOnDeath
  debris Bullets with inaccuracy and bounces, AnyValidTargetsInRadius over circle / rectangle
  HitShapes, FireWarheadsOnDeath for every killed actor) (`engine/creeps.cpp`). Pack: `combat` CMB3,
  `shroud` v3, new `creeps` CRP1 (PackBuilder `D2kCreeps.cs`); old packs are refused. Gate 29 now 4
  runs: + `orders-01a-lose` 1000 (loss at 459, debris after) and `orders-01a-long` 20000 ticks (~13
  min: bloom burst at 5362, worms at 4999 / 12303 / 19350 swallow four harvesters, the Atreides win
  at ~4990 and keep harvesting into four more silos): Linux PASS; WarpOS parity NOT RUN. Still not
  modelled (SimAbort or shortcut in code): husks (SpawnActorOnDeath of a vehicle killed by damage --
  a harvester killed by the Harkonnen aborts), ChangesHealth self-repair below 50% (silent: asserted
  only at export), concrete damage by debris (DamagesConcrete, silent), several refineries, the
  carryall's landing search / holding pattern, the bot attack-move "ignore-creeps" condition,
  crushing (a unit driving over a bloom), ActorMap bin order of FindActorsInCircle.
- 2026-12-01 (worktree agent): P7 mission script, strict parity -- Atreides 01a's real scripts
  (atreides01a.lua, campaign.lua, utils.lua, unchanged; LuaScriptInfo.Scripts order) run in the native
  world (`script/mission.*`, Lua 5.1.5, OpenRA's sandbox) with the bindings 01a/01b call: Trigger
  (AfterDelay, OnIdle, OnAdded/OnRemovedFromWorld, OnAllRemovedFromWorld, OnPlayerWon/Lost,
  OnObjectiveAdded/Completed/Failed), Media (DisplayMessage[ToPlayer], PlaySpeechNotification),
  UserInterface (SetMissionText, GetFluentMessage), Reinforcements.Reinforce (SpawnActorEffect),
  Utils (Do/Any/All/Where/Random/RandomInteger), DateTime, Map (LobbyOption[OrDefault], ActorsInWorld),
  Player.GetPlayer + player / actor members, MissionObjectives (EarlyGameOver, WinState), Hunt +
  AttackMoveActivity, ScriptTriggers' order among the INotify* traits. New pack entry `script` (`SCR1`
  v1, PackBuilder `D2kScript.cs`: scripts, fluent messages formatted by OpenRA, lobby options,
  script-visible traits, per-owner AutoTarget of the templates); script-created unit types are economy
  templates. `--simworld --lua`; the default stays nolua. Traces gained M/N/X/W/O lines; harness runs
  with Lua (MISSION_TEXT stand-in) and accepts ForceAttack. Gate 29 (`orders-01a-lua` 3000 ticks:
  waves, reinforcements, hints, secondary objective completed; `orders-01a-win` 4990 ticks: 2500 spice,
  Atreides win, Harkonnen lose): Linux PASS; 01b (no orders, 3000 ticks) also identical (manual run);
  WarpOS parity NOT RUN. Not modelled: building damage effects (WithDamageOverlay,
  FloatingSpriteEmitter draw SharedRandom: `orders-01a-lose.txt`, own conyard force-fired, diverges at
  tick 233), the attack-move condition for bot owners, Eluant's instruction / memory limits.
- 2026-12-01 (worktree agent): P6 economy and base building on 01a, strict parity -- player cash /
  resources / storage (PlayerResources), PowerManager + Power + ScalePowerWithHealth,
  ClassicProductionQueue@Building (start, progress, cost per tick, low-power slowdown, speed-up,
  cancel of unbuildable items, tech-tree prerequisites), PlaceBuilding (CanPlaceBuilding,
  IsCloseEnoughToBase), D2kBuilding (concrete via BuildableTerrainLayer, rock damage), concrete
  changing locomotor costs (path finders rebuilt), StoresPlayerResources, the refinery's
  FreeActorWithDelivery (carryall: Fly, Land, TakeOff, DeliverUnit, RemoveSelf), the harvester loop
  (FindAndDeliverResources, HarvestResource, MoveToDock, MoveOntoAndTurn, GenericDockSequence with
  the dock animation, Refinery.AcceptResources), ResourceLayer removal, the spice bloom spawn point
  (KillsSelf via GrantConditionOnTerrain, SpawnActorOnDeath, SpiceBloom's lifetime draw)
  (`engine/economy.*`, `aircraft.cpp`, `harvest.cpp`, `ecoact.h`). New pack entry `economy` (`ECO1`,
  PackBuilder `D2kEconomy.cs`); `combat` is now `CMB2` and `shroud` v2 (both + template records).
  Traces gained `P`/`Q`/`R` lines; harness orders `@Player StartProduction` / `PlaceBuilding`.
  Gate 28 (`orders-01a-base.txt`, 4000 ticks: 3 full unloads): Linux PASS; WarpOS PASS (2026-12-01, with all four gate-27 fixtures).
  Not modelled (shortcuts in code): the bloom bursting (aborts; ~5000+ ticks), ActorSpawnManager
  (worms after 5000 ticks), several refineries (dock occupancy cost), Aircraft landing search /
  holding pattern, InfiniteBuildLimit, cliff avalanches.
- 2026-12-01 (worktree agent): P8 simulation part, shroud and fog -- per-player Shroud with fog,
  RevealsShroud (footprint / center sources, tick-order of the updates), RevealOnDeath,
  HiddenUnderFog, FrozenUnderFog + FrozenActorLayer, Target.Recalculate in Attack / MoveWithinRange,
  AutoTarget seeing only visible actors (+ frozen actors when it may move) and AutoTarget.Damaged's
  visibility check (`engine/shroud.cpp`); new pack entry `shroud` (`SHR1` v1, PackBuilder
  `D2kShroud.cs`); traces gained `S` (per player) and `F` (per frozen actor) lines. Gate 27 now runs
  4 fixtures (`orders-01a` 400, `-combat` 1000, `-attack` 800, `-fog` 800): Linux PASS, WarpOS NOT
  RUN. Frozen-actor targeting is ported but no fixture exercises it (Harkonnen units cannot be
  ordered from the harness, and never see the Atreides base).
- 2026-11-30 (worktree agent): world parity slice -- OpenRA's activity scheduler, Move with
  sub-cells (infantry share cells), Turn, MoveWithinRange, Attack, AutoTarget (scan timing,
  priorities, return fire), AttackFrontal/Armament, InstantHit, SpreadDamage, Health, TakeCover,
  TerrainModifiesDamage and WithInfantryBody's SharedRandom use ported (`engine/activity.*`,
  `engine/simworld.*`); new pack entry `combat` (`CMB1`, PackBuilder `D2kCombat.cs`). Not modelled
  (documented as shortcuts): shroud/fog and frozen actors (done 2026-12-01), NotifyBlocker/Nudge,
  crushing, temporary blockers, veterancy, the ActorMap bin order of scan/impact candidates.
- Earlier status (2026-11-28): M3 exit test passed on the A4000 (2500 frames / 50.01 s, 1 late).
- 2026-11-30: M4 slice 11, the real path finder (HierarchicalPathFinder) parity-verified on
  Linux (gate 23); world parity: trike 10's Move now identical to OpenRA (route and every tick
  to arrival). WarpOS run of gate 23 NOT RUN.
- 2026-12-12 (worktree wins-atreides): verified win orders (C# `Won`, native identical) for Atreides 01b (3984), 04 (21646) and 06a (44429, real map); new gate step "Atreides campaign wins"; sim fix: `Turreted.WorldOrientation` quaternion composition (`ComposeYaw`); interactive controllers (`controllers/atreides/genbase2.py`). 06b, 07, 08, 09a, 09b: no win yet (docs/porting-agent-log.md). WarpOS parity of the new orders NOT RUN.
