# Agent action log — OpenRA WarpOS port

Every action taken by agents on this port, in order, **including changes outside this
repository**. Append new sessions at the bottom; don't rewrite history. The "Revert"
column says how to undo anything outside the repo. How to *use* the environment is in
`docs/porting-test-environment.md`.

## Session 1 — 2026-11-22 (M0 + M1)

### A. Reading and discovery (no changes)

1. Read `AGENTS.md`, `PORTING-WARPOS.md`, `docs/porting-sdl-to-warpos.md`, `PORTING-TESTS.md`.
   Current milestone was M0, and `native/` did not exist yet.
2. Toolchain search:
   - no `ppc-amigaos-gcc` on PATH
   - `/home/mirek/ppc-amigaos-gcc` is the adtools source tree
   - docker `amigadev/crosstools:ppc-amigaos` has gcc 11.5 and **no MOS2WOS**, so it was rejected
3. At the user's direction, read `/home/mirek/civctp2` (`Makefile.warpos`,
   `ctp2_code/os/amiga/warpos/Makefile.wos.gcc.common`). The working toolchain is there:
   gcc 8.4.0 at `~/ppc-amigaos-gcc/native-build/root-cross/bin` and MOS2WOS at
   `~/Downloads/gg/ppc-warpos`.

### B. Changes outside the repository

| # | Change | Why | Revert |
|---|---|---|---|
| B1 | Installed .NET SDK 10.0.404 into `~/.dotnet10` (script `dot.net/v1/dotnet-install.sh`, downloaded to `/tmp/opencode`) | the tree targets net10.0; system SDK 8.0.134 can't build it | `rm -rf ~/.dotnet10` |
| B2 | Created `/home/mirek/Amiberry/share/Dev/OpenRA/` (= `Dev:OpenRA` in the emulator) | deploy target | delete the folder |
| B3 | Extracted `fpse_wos_beta3b` from `~/Downloads/fpse10-lite_warpos_3b.lha` into `Dev:OpenRA` | known-good WarpOS control binary | delete the file |
| B4 | `~/Amiberry/ROMs/ralphschmidt-cyberstorm-ppc-4471.rom` (0 bytes, broken download) renamed to `…4471.rom.empty-broken-download`; the valid `…4471-v1.8.rom` (131072 B) copied to `…4471.rom` | `Best_warpos_a4000.uae` loads that name; with 0 bytes the PPC board couldn't work | `mv …4471.rom.empty-broken-download …4471.rom` (would break WarpOS again) |
| B5 | `~/Amiberry/Configurations/Best_warpos_a4000.uae`: `cachesize=0` → `cachesize=16384`. Backup at `Best_warpos_a4000.uae.bak-20261122` | with the JIT off every WarpOS program hung in RunPPC | restore the `.bak` file |
| B6 | amiga-mcp emulator restarted 3× (`amiga_emulator_restart`). After the last one it didn't come back, so it was started by hand: `DISPLAY=:0 nohup …amiberry -G --config …Best_warpos_a4000.uae &` | clear hung PPC tasks; apply B4/B5 | none needed |
| B7 | Started Xephyr `:7` + Amiberry with civctp2's `build/amiberry-xephyr.uae` (via `civctp2/build/xephyr/run.sh`) | proven WarpOS config, used to find B5 | stopped in session 1b, see C below |
| B8 | Created `civctp2/build/xephyr/xin2.py` (xin.py + `<`) | type `<RC>` | **removed** in session 1b; replaced by `native/tools/emu/xin.py` |
| B9 | Scratch builds in `/tmp/opencode` (ret7*, wos_hello*, hello_cpp, stub dumps, `elf2warpos_c`) and test binaries/scripts in `Dev:OpenRA` | bisecting the startup failure | `/tmp` is temporary; `Dev:OpenRA` was cleaned in 1b, keeping the controls |

The civctp2 tree was not modified (`git status` there shows only the user's own untracked files).

### C. Repository changes (all new, under `native/`, `docs/`, plan files)

1. **M0 scaffold:** `native/` with `engine/log.*` (buffered logger),
   `platform/{platform.h,input.h,platform_frame.*,platform_sdl.cpp,platform_wos.cpp,input_sdl.*,input_wos.*}`,
   `main.cpp`, `Makefile.linux`, `Makefile.wos` (rewritten on the civctp2 pattern: flags,
   gthr-default.h patch, libstdc++ ungrouping, ET_REL validation),
   `platform/warpos-etrel.ld`, `tests/toolchain_filebuf_check.cpp`,
   `tools/deploy/deploy.sh`.
2. **Converter:** first vendored the python `elf2warpos.py`/`simulate_load.py`/`stub.s`
   from `~/WiiSXRX_2022/tools/elf2warpos`. **Replaced** by civctp2's C converter
   (`native/tools/elf2warpos/`) after the python stub was proven broken on CSPPC (RC 21
   in its OpenLibrary; see `native/tools/VENDORED.md`). The python files were deleted.
3. **M1:** `engine/random.*` (MT19937 port of `OpenRA.Game/Support/MersenneTwister.cs`),
   `engine/trace.*` (ORT1 big-endian trace), `engine/sim.*` (scripted tick driver +
   `SimTick` placeholder), fixed-tick loop in `main.cpp`, C# expected-value generator
   `native/tests/traces/csharp/` (additive, references OpenRA.Game, changes no C#),
   `compare_traces.py`, `expected/mt_seed42_1000.bin` (generated from C#).
4. **Diagnostic modes** in `main.cpp`: `--smoke`, `--dos-test`. Amiga proto includes sit at
   file scope: inside a namespace they made `DOSBase` an anonymous-namespace symbol, and
   the link failed.
5. Plan/test docs updated: M0 `[x]`, M1 `[x]` (Linux + emulated), §8 converter lesson,
   §9 resolved toolchain + emulator clock issue, §10 status; PORTING-TESTS M0 baseline
   recorded, M1 per-runner status.

### D. Results (evidence is in the session transcript)

- C# baseline: 509 pass / 0 fail / 2 skipped (`PngConstructor_*`).
- Linux: 0 warnings. `--ticks 150` gives 150 frames + 75 ticks, 0 late, 2.98 s. M1 trace
  byte-identical ×2 and against C#.
- WarpOS build: ET_REL contract passes; `sizeof(std::filebuf)` = 172 with the patched
  header (matches the library).
- WarpOS emulated (CSPPC): M1 trace byte-identical to C# on two runs, plus a third via the
  amiga-mcp bridge. `--ticks 150` exits clean.

### E. Debugging path (so nobody repeats it)

Everything WarpOS hung → the CSPPC ROM was 0 bytes (B4), and that alone didn't fix it →
JIT off (B5); the civctp2 Xephyr config worked → our binaries returned to the Shell but
did nothing, and even `int main(){return 7;}` gave **RC 20** → a stub replaced with
`moveq #42,d0; rts` gave "bad loadfile hunk" (a separate failure, ignored) → an instrumented
stub returned **RC 21** = its own OpenLibrary failed → the user's `hello.wos` ran and its
stub was civctp2's 1008-byte one, not the vendored 992-byte one → converting with the C
tool worked (`hello wos` printed) → the parity trace was identical.

## Session 1b — 2026-11-22 (test environment made reproducible)

At the user's request ("establish proper test environment, note every action"):

1. Added **`native/tools/emu/`**:
   - `openra-wos.uae`: copy of civctp2's `amiberry-xephyr.uae`, serial moved to 1237
   - `xin.py`: civctp2's XTEST typer + `< ! ( ) , +`, display from `EMU_DISPLAY`
   - `emu.sh`: start/stop/status/shot/shell/type/deploy; kills only rig instances
   - `wos_parity.sh`: build → deploy → `execute` script → poll `done.flag` → compare → report
2. Added **`native/tests/run_host_tests.sh`**: check-files, both builds, Linux parity, optional C# baseline.
3. Stopped the civctp2-config Xephyr instance (B7) and started the rig with its own config.
   **The rig instance and Xephyr `:7` were left running** for the next agent
   (`emu.sh stop` ends them). The amiga-mcp `:0` instance was not touched.
4. `native/.gitignore` now ignores `tests/traces/bin/` and `tests/traces/csharp/{obj,bin}/`.
5. Fixed stale references to the removed python converter (`Makefile.wos`, `warpos-etrel.ld`,
   `native/README.md`, plan §2 layout). `docs/porting-sdl-to-warpos.md` (the binding manual)
   was **left unchanged** at this point; updated in session 1c at the user's request.
6. Removed `civctp2/build/xephyr/xin2.py` (B8). Cleaned `Dev:OpenRA` down to the controls
   (`fpse_wos_beta3b`, `wos_hello_c`) plus the latest parity outputs.
7. Wrote `docs/porting-test-environment.md` and this log; `AGENTS.md` points to both.
8. Verified from cold: `run_host_tests.sh --csharp` passed all 5 gates, and
   `wos_parity.sh` (fresh emulator boot) gave **wos-emulated PASS** with the trace
   byte-identical to C#.

### Open items handed to the next agent

- Board network path + hardware facts (plan §9). Every board column is NOT RUN.
- `GetSysTimePPC` is constant under emulation (plan §9). Consider the civctp2 waker task
  (porting notes item 4).
- `--sim` ignores CTRL-C; a hung run can only be cleared by restarting the emulator.
- Next milestone work: M2 (RTG screen; needs the board for measurements) or M3 PackBuilder (host-only, unblocked).

## Session 1c — 2026-11-22 (manual updated)

At the user's request ("please update docs"), `docs/porting-sdl-to-warpos.md` was brought
in line with what was measured. Repository-only change; nothing outside the repo touched.

- §Making a runnable program: the C converter (civctp2's `elf2warpos.c`, 1008-byte stub
  with the `STK!` footer) is the recommended one. The old 992-byte python stub's failure on
  CyberStorm PPC is recorded (RC 21 inside its OpenLibrary → "failed returncode 20").
  Stub job 1 now covers boards without `MEMF_PPC` memory (run in place).
  `simulate_load` is noted to skip hunk 0, so a converter is accepted only after a
  converted `return 7` program returns 7.
- §Testing: the three emulator settings WarpOS needs in Amiberry (JIT, a real CSPPC ROM,
  board type), the known-good-program-first rule, and the emulator's clock/stdout limits,
  with a pointer to `docs/porting-test-environment.md`.
- §Checklist: the converter line has the run-in-place, current-stub and `return 7` checks.

The manual and the port's docs (plan §8, `native/tools/VENDORED.md`,
`docs/porting-test-environment.md`) no longer disagree.

## Session 2 — 2026-11-22 (first M2 RTG slice)

- Consulted the civctp2 WarpOS screen and IDCMP paths and checked MOS2WOS headers.
  The read-only explorer failed to start (expired provider key); no subagent edits.
- Added the WarpOS 8-bit RTG screen/window lifecycle, validated `OPENRA_MODE`
  and LUT8 size ladder, palette-on-change and full-row bitmap-lock path.
  `WritePixelArray(RECTFMT_LUT8)` preserves palette indices on the fallback;
  `uaegfx.card` uses it directly so redirected PPC writes reach the display.
  No calls are made inside the lock apart from the row copy itself.
- Added signal-gated IDCMP RAWKEY handling with cache-coherent `CopyMem`,
  corrected Escape/Return/Space rawkey values, retained input state across
  frames, and made screen creation failure exit nonzero. `--sim` stays headless.
- Changed the log timestamp prefix from `%llu` to `%lu`. Short WarpOS runs now
  show advancing timestamps; the older frozen-clock diagnosis was not supported.
- Host gates passed (both builds, ET_REL, Linux trace, NUnit 509/0/2).
  MCP ran `--sim 1000 --seed 42 --trace t_wos_m2.bin` on the new binary:
  `cmp` against C# succeeded (5,084 events). Real board: NOT RUN.
- Xephyr: saw all eight color bars and the moving marker at 640×480 mode
  `0x50031000`; screenshot `/tmp/opencode/openra-m2-final.png`.
  `--ticks 10` returned to the Shell and logged `done: 10 frames (0 late),
  5 sim ticks (0 late)`. Longer visual runs did not reliably return; Escape
  injection did not confirm a clean exit. No RTG timing or hardware claims.
- Outside repo: restarted only the nested `:7` rig after a stalled run,
  deployed the new `openra_native` over the old test copy in `Dev:OpenRA`,
  and created `t_wos_m2.bin` there. The guest updated `openra.log`; diagnostic
  screenshots were written under `/tmp/opencode/openra-m2-*.png`.
  Remove disposable outputs to undo; redeploy a prior build to restore the old
  binary or delete these disposable outputs to restore the old
  test binary. No ROM, emulator config, or civctp2 files changed this session.

## Session 7 — 2026-11-23 (M3 pack pipeline slice)

- Created `PackBuilder/` (C# console, references OpenRA.Game per plan §6).
  `PackBuilder fixture OUT.pack OUT.dump` writes the M3 synthetic OPAK v1
  fixture (big-endian: meta canaries 0xCAFEBABE/0x1234/0x5678, 256-entry
  palette, 16×16 and 3×2 tiles with index-0 pixels, 300×200 u16 map) plus the
  expected text dump. Generated `native/tests/packs/fixture.pack` and
  `fixture-expected.dump` (committed).
- Added the native loader `native/engine/pack.*` (endian-safe decoders, 64 KB
  `setvbuf`, hard rejects: bad magic / unknown version / truncated directory
  or payload) and `openra_native --packtest --pack F --dump OUT`.
- Verified: Linux `--packtest` dump identical to the C# dump; corrupted packs
  (truncated, bad magic, bad version) rejected with nonzero exit; emulated
  WarpOS `--packtest` dump identical via amiga-mcp.
- Fixed two self-inflicted issues found by the tests themselves: the C# writer
  double-counted payload lengths (offsets off — caught by the C++ canary
  check), and `PackFile::Open/Close` collided with the Amiga DOS macros
  `Open`/`Close` on WarpOS (renamed `Load`/`CloseFile`).
- Moved the waker out of the screen path: headless file I/O stalls too (the
  first `--packtest` via MCP stalled until the waker started in that mode).
  The waker now starts in every WarpOS run and logs `wos: waker task started`.
  Fixed brace structure broken during that refactor.
- Outside repo: deployed `openra_native` and `fixture.pack` to `Dev:OpenRA`;
  guest writes there: `pack_wos.dump`, `pack_done.flag`. Disposable; delete to
  revert. No emulator config, ROM, or civctp2 changes. Board: NOT RUN.

## Session 6 — 2026-11-23 (M2 stall fixed: waker task)

- Root-caused the intermittent RTG stall: without a ready PPC task, Amiberry's
  PPC naps and the emulated clock stops advancing — frames stop presenting,
  the 2-second log flush never fires (0-byte `openra.log`), and `--ticks` is
  never reached. That is the documented Amiberry PPC-nap problem
  (porting notes item 4), not an engine bug.
- Fixed by porting civctp2's waker: a PPC task at pri −100, NICE 20 that
  `WaitTime(0, 2000)`s in a loop and touches nothing but two volatile flags.
  Started at `InitScreen`, stopped in `Shutdown` (bounded ~1 s wait).
- Emulator verification (stock `openra-wos.uae`, driver copy, no probe):
  - three consecutive `--ticks 251` runs all returned (`waker_runs.flag` written);
  - unattended `--ticks 3000`: 59.98 s wall, **3000 frames / 1500 sim ticks, 0 late**,
    stats lines every 250 frames;
  - second 3,000-frame run: 60.00 s, 1 late frame, 0 late sim ticks;
  - keyboard exit: Escape → `quit requested by input`, 327 frames, Shell prompt;
  - sim fixture on the waker build via MCP: byte-identical to C# (5,084 events).
- The waker runs in the RTG path only; headless `--sim` is unchanged. The
  frozen-clock diagnosis from session 1 was wrong in part: the clock does
  advance when the PPC is kept awake; the nap was the cause all along.
- Outside repo: started and stopped the nested `:7` rig; guest runs rewrote
  `Dev:OpenRA/openra.log`, `t_wos_waker.bin`, `waker_runs.flag`, `run3.scr`
  (disposable). No config, ROM, or civctp2 changes. MCP untouched.

## Session 3 — 2026-11-22 (M2 mode selection and diagnostics)

- Added the opt-in ASL screen-mode requester, saved accepted modes via
  `SetVar(..., GVF_SAVE_VAR)` after successful screen/window open, and added
  the one-line `PROGDIR:openra.mode` fallback. All sources use the same
  LUT8/size validator. Did not request a mode interactively or write ENVARC
  during testing.
- For the direct bitmap path, allocated a bounded row shadow and computed
  changed rows before locking. Updated the shadow after unlock and invalidated
  it on a failed lock path. Added frame diagnostics every 250 frames.
- `native/tests/run_host_tests.sh --csharp` passed host gates (including both
  builds and NUnit 509 passed / 0 failed / 2 skipped). Linux dummy display ran
  `--ticks 251` and logged both `stats: frame 250` and `done: 251 frames`.
  MCP ran the latest WarpOS build's 1,000-tick fixture; both comparator and
  `cmp` passed (5,084 events). Real hardware: NOT RUN.
- On Xephyr, `--ticks 251` again showed visible RTG bars but did not produce
  a final log before stopping the stalled rig. The screenshot is
  `/tmp/opencode/openra-m2-stage2-result.png`. The emulator uses the driver-copy
  path; this result does not test the direct bitmap lock, the ASL selection,
  or refresh/flip timing.
- Outside repo: restarted, deployed to, and then stopped only the nested
  `:7` test rig; the separate MCP instance remained running. Replaced the
  test binary and refreshed `t_wos_m2.bin` and `openra.log` in `Dev:OpenRA`.
  Redeploy a prior build or delete these disposable outputs to revert.
  No emulator configuration, ROM or reference-project changes. The requested
  read-only explorer did not start (expired provider key).

## Session 4 — 2026-11-22 (M2 frame-stall probe)

- Added `OPENRA_FRAME_PROBE=1`, an opt-in WarpOS-only stage trace in
  `PROGDIR:openra-frame-probe.log`. Probes bracket input, palette and driver
  copy calls, log flushing, pacing, and shutdown. The bitmap lock and unlock
  are bracketed together: no diagnostic I/O while locked.
- The stock `ppc_cpu_idle=3` Xephyr run of `--ticks 251` reached frame 21:

  ```
  20 WritePixelArray return
  20 LogFlushIfDue enter
  20 LogFlushIfDue return
  21 frame clock enter
  21 SetSignal enter
  21 SetSignal return
  21 DrawTestPattern enter
  21 WritePixelArray enter
  ```

  No return marker or final log followed. The next suspect is the uaegfx
  driver-copy call or its PPC-to-68k handoff, but probe flushing itself
  adds a DOS call, so this is not a root cause.
- Retried with probing off and `ppc_cpu_idle=0` in a disposable copy of the
  config. Color bars rendered, but the run again failed to emit the
  251-frame completion line within the observation window. No sustained
  render, keyboard exit, or real-board sign-off claimed.
- Both builds, Linux RNG parity, and the C# baseline passed (`509/0/2`).
  No simulation changes. The read-only explorer failed (expired provider key).
- Outside repo: started and stopped only the nested `:7` rig, replaced the
  test binary in `Dev:OpenRA` (revert by redeploying the prior build), and
  wrote the test logs there. `/tmp/opencode/openra-probe-idle3.log` and
  `openra-idle0-251.png` preserve evidence; the first temp config under
  `/tmp/opencode/openra-idle0/` was not visible inside Flatpak, so the
  working test copy was under ignored `native/build/emu-idle0/`. No tracked
  emulator config, ROM, or reference-project changes. MCP remained running.

## Session 5 — 2026-11-22 (tracing-off RTG A/B)

- Added `OPENRA_RTG_COPY=driver|direct` for explicit path selection without
  changing the default. Forced direct logs an unavailable LUT8 lock and
  does not fall back. The read-only explorer failed to start (expired key).
- Host checks passed: Linux/WarpOS builds, ET_REL, SDL exclusions, Linux
  RNG parity. No simulation changes.
- Cold-boot direct test, `OPENRA_FRAME_PROBE=0`, `OPENRA_RTG_COPY=direct`,
  `openra_native --ticks 251`: the log confirmed `640x480, bitmap lock
  (no fallback)`, logged frame 250, and ended with `done: 251 frames
  (0 late), 125 sim ticks (0 late)`. A screenshot confirmed the Shell prompt
  returned. Full-screen progression **failed**: differencing two RTG
  captures showed updates only at `(57, 830, 228, 840)` in the 1100×860
  Xephyr image. The bottom marker moved from x=58 to x=226; the rest
  retained the column at x=42. This is consistent with uaegfx not picking
  up all PPC writes.
- Restarted the same stock rig, then ran the same deployed build and 251-frame
  command with tracing off and `OPENRA_RTG_COPY=driver`. Both the completion
  log and Shell prompt were observed. The two captures differed at
  `(58, 72, 230, 840)`: the marker moved across the full displayed height.
  A second driver run from the same Shell did not finish within the 20-second
  observation window, showed the bars, and left a zero-byte log. Intermittent
  hangs are not fixed. No hardware timing or sign-off claimed.
- Outside repo: deployed the new test binary to `Dev:OpenRA` (restore by
  redeploying the prior copy); guest runs overwrote `openra.log`. Test
  captures and log copies are under `/tmp/opencode/openra-ab-*`. Started,
  restarted, and stopped the nested `:7` rig only; `SetEnv` switches were
  RAM-only and went away when it stopped. MCP remained running; no config,
  ROM or reference-project edits.

## Session 8 — 2026-11-23 (M3 renderer slice)

- Extended the fixture (7 entries: tile0, tile1, tileodd, map, screen) and added
  `native/engine/render.*` plus `openra_native --rendertest --pack F --out BIN`.
  PackBuilder also writes `native/tests/packs/render-expected.bin` (RDR1 header, palette,
  framebuffer).
- Bugs found by the tests: C# expected render ignored the 4-byte tile header (fixed in
  PackBuilder); screen payload is 38 bytes, not 36 (all three sides corrected);
  `LoadTileFromPack` read only a header but `ReadEntry` demands exact length; payload read
  indices after adding tile1; loader accepted truncated packs (now checks extents at
  `Load`). `ReadEntry` now prints why a read failed.
- Added host gate 6 (render parity) to `tests/run_host_tests.sh`; gates are 1-7 now, all
  PASS with `--csharp` (NUnit 509/0/2).
- Emulated WarpOS (amiga-mcp instance): `--packtest` dump and `--rendertest` bytes
  identical to expected (sha256 0d96046c…). Board: NOT RUN.
- Outside repo: deployed `openra_native` and `fixture.pack` to `Dev:OpenRA`; guest wrote
  `pack_wos.dump`, `render_wos.bin` there (disposable). The Xephyr `:7` rig was not
  running this time; no emulator config, ROM or civctp2 changes.

## Session 9 — 2026-11-23 (M4 math slice)

- Added `native/engine/wmath.*` (WAngle, ISqrt, WVec subset; tables generated from
  `OpenRA.Game/WAngle.cs` into `wangle_tables.inc`), `engine/mathfixture.*`, mode
  `openra_native --mathtest --out FILE`, and the C# generator `native/tests/math/csharp/`
  producing `math-expected.txt` (17,379 lines). Host gate 7 added (gates now 1-8).
- Linux matched C# on the first run. Emulated WarpOS first mismatched in the `isqrt` block:
  WarpOS newlib `%llu` bug (see test-environment §8b), not a math error. Fixed by manual
  formatting; also removed `%llu/%zu` from `pack.cpp` and the `--smoke` clock print.
- Result: Linux and emulated WarpOS output byte-identical to C# (sha256 e624c49c…).
  Board NOT RUN.
- Outside repo: the amiga-mcp instance had a stale `openra_native` render loop (~92 min)
  from an earlier run, blocking new runs; cleared with `Break 1 C` / `Break 7 C`. Deployed
  new `openra_native`; guest wrote `math_wos.txt` in `Dev:OpenRA` (disposable). No config,
  ROM or civctp2 changes.

## Session 10 — 2026-11-23 (M4 math slice 2)

- Ported `WDist`, `WPos`, `CVec`, `CPos`, rectangular `CenterOfCell`/`CellContaining` into
  `engine/wmath.*`; extended both fixture sides (+399 lines → 17,778). Linux identical to C#.
- Emulated WarpOS first appeared to fail: the guest produced the OLD 17,379-line output even
  though the new binary was on disk (stale executable served after overwrite — see
  test-environment §8b). Re-deployed as `Dev:OpenRA/on_math2`: output byte-identical to C#
  (sha256 81bef324…). Board NOT RUN.
- Outside repo: `Dev:OpenRA` gained `on_math2`, `math_wos.txt`, `math_wos2.txt` (disposable).

## Session 11 — 2026-11-23 (M4 PriorityQueue)

- Ported `OpenRA.Game/Primitives/PriorityQueue.cs` to `native/engine/prioqueue.*` (priority-only
  comparer so equal priorities show the heap's own order). Fixture extended with 4 seeded
  add/pop/peek/drain scenarios (shared 31-bit LCG on both sides): 37,312 lines total.
- Linux and emulated WarpOS output byte-identical to C# (sha256 09981190…). Board NOT RUN.
- Deploy note: copying a new binary to `Dev:OpenRA` needs a few seconds before the guest sees
  it ("Unknown command" until then); a fresh name per build avoided the stale-binary trap.
- Outside repo: `Dev:OpenRA` gained `on_math3`, `math_wos3.txt` (disposable).

## Session 12 — 2026-11-23 (M4 A* PathSearch)
- Added `native/tests/path/csharp` (additive harness driving the real C# `PathSearch`), C++ port
  `engine/pathsearch.*`, `engine/pathfixture.*`, `--pathtest`, host gate 8. 1,801 lines identical
  on Linux and emulated WarpOS (board NOT RUN).
- WarpOS trap: `std::vector` pulls `__throw_length_error` -> `_ITM_RU1` undefined at elf2warpos;
  fixed by defining it (abort) in pathsearch.cpp. Also: an old binary silently ignores unknown
  flags and starts the normal run — always rebuild BOTH makefiles before deploying.
- Outside repo: `Dev:OpenRA` gained on_path1/2/3, path_wos3.txt (disposable).

## Session 13 — 2026-11-23 (M4 dense path graph)
- `native/tests/dense/csharp` drives the real internal `GridPathGraph` (reflection-injected
  uninitialised World/Map/ActorMap/Locomotor, no actors); C++ `engine/densegraph.*`,
  `engine/densefixture.*`, `--densetest`, host gate 9 (NUnit now gate 10).
- 2,322 trace lines (2 open-ground + 40 seeded cost maps, lane bias on/off): identical to C# on
  Linux and emulated WarpOS (sha256 prefix of the guest file recorded in the run output). Board NOT RUN.
- Outside repo: `Dev:OpenRA` gained `on_dense1`, `dense_wos.txt` (disposable).

## Session 14 — 2026-11-23 (M4 movement step)
- Added `engine/movestep.*`, `engine/movefixture.*`, `--movetest`, `native/tests/move/csharp`, host
  gate 10 (NUnit now 11). 12,178 lines identical to C# on Linux and emulated WarpOS; path and
  dense fixtures re-verified on WarpOS with the same binary. Board NOT RUN.
- Caveat recorded: the C# move fixture transcribes the MovePart.Tick orchestration (private class);
  only the arithmetic primitives are the genuine C#. Replace with a live-Actor harness when actors land.
- WarpOS link: `engine/nothrow.cpp` now defines all `std::__throw_*` (abort) so libstdc++'s
  functexcept.o (needs `_ITM_*`) is never pulled in; removed the one-off stub from pathsearch.cpp.
- Outside repo: `Dev:OpenRA` gained `on_move1/2`, `move_wos.txt`, `path_wos4.txt`, `dense_wos4.txt` (disposable).

## Session 15 — 2026-11-23 (M4 actor blocking decision)
- Added `engine/blocking.*`, `engine/blockfixture.*`, `--blocktest`, `native/tests/block/csharp`, host
  gate 11 (NUnit now 12). Real C# `Locomotor.MovementCostToEnterCell` driven via reflection
  (uninitialised Locomotor/World/Map/Actor/Player; injected `blockingCache`). 2,050 rows identical
  on Linux and emulated WarpOS. Board NOT RUN.
- My first fixture had cell (2,2) at cost 0 (reachable); the "terrain-unreachable" row was a harness
  mistake, fixed in the C# generator (expected values still come only from C#).
- Outside repo: `Dev:OpenRA` gained `on_block1`, `block_wos.txt` (disposable).

## Session 16 — 2026-11-23 (M4 actor map / occupancy)
- Added `engine/actormap.*`, `engine/occfixture.*`, `--occtest`, `native/tests/occ/csharp`, host gate 12
  (NUnit now 13). `CanMoveFreelyInto` gained the `ignoreActorGiven` guard (blocking fixture still identical).
  3,366 rows identical to C# on Linux and emulated WarpOS. Board NOT RUN.
- Trap: the Makefiles do not track header dependencies; after changing a header used by several
  objects, delete the stale `.o` files (here `block*.o`) or the link fails with undefined references.
- Outside repo: `Dev:OpenRA` gained `on_occ1`, `occ_wos.txt`, `block_wos2.txt` (disposable).

## Session 17 — 2026-11-23 (M4 Move activity: arcs, turn-in-place)
- Added `engine/moveact.*`, `engine/actfixture.*`, `--acttest`, `native/tests/act/csharp`, host gate 13
  (NUnit now 14). 26,152 lines identical to C# on Linux and emulated WarpOS. Board NOT RUN.
- Correction to Session 14: the earlier `movestep` model used one centre-to-centre leg. The real
  chain is first half (centre -> midpoint) + second half (midpoint -> centre) with carry-over;
  `moveact` is the faithful version. `movestep` stays as a primitives test (TickFacing etc.).
- Assumption recorded: WorldTick is incremented before actors tick (first tick = 1) and
  `lastMovePartCompletedTick` starts at 0, so speed applies on the first tick.
- Transcribed scheduling again (C# classes private); arithmetic primitives are the genuine C#.
- Outside repo: `Dev:OpenRA` gained `on_act1`, `act_wos.txt` (disposable).

## Session 18 — 2026-11-23 (M3 renderer slice 2)
- Added `DrawTileMap`, `BlitSprite`, `BuildPlayerLut`, `DrawText` to `engine/render.*`, `--spritetest`,
  `native/tests/sprite/csharp` (writes `palette.bin` using the REAL `PlayerColorRemap` + the expected
  frames from a naive per-pixel reference), host gate 14 (NUnit now 15). 40 frames identical on
  Linux and emulated WarpOS. Board NOT RUN, no real assets, no performance claims (manual: measure on board).
- Design decision: 8-bit screen => one global palette; player colours are pre-baked banks of 16
  slots (host-side float maths), sprites redirect their remap range into the bank via a LUT.
- Outside repo: `Dev:OpenRA` gained `on_spr1`, `sprite_palette.bin`, `sprite_wos.bin` (disposable).

## Session 19 — 2026-11-23 (real Dune 2000 content, first real-map render)
- User supplied `/home/mirek/Downloads/DUNE2000.iso` (English CD). Treated as untrusted data:
  extracted with `7z` into its own new dir; nothing executed from it.
- Outside-repo changes (revert by deleting): `/home/mirek/d2k-extract/` (full ISO tree, 703 MB),
  `/home/mirek/d2k-content/base/` (1,161 files unpacked from SETUP.Z with `PackBuilder/extract`),
  `/home/mirek/d2k-out/` (a01a.pack, a01a.render, PNG previews, linux output),
  `Dev:OpenRA`: `on_d2k1`, `a01a.pack`, `a01a_wos.bin`. The content is copyrighted: never commit it.
- Added `PackBuilder/extract` (additive; reuses upstream `Blast`), `PackBuilder/D2kMap.cs`
  (`d2kmap` command; PackBuilder now also references OpenRA.Mods.D2k and excludes `extract/**`),
  engine `TerrainMap` + `--d2krender`, pack type `D2KM`, host gate 15 (runs only when
  `$D2K_OUT` has a pack; NUnit now 16).
- Verification: all 260 files of the upstream d2k installer list present; PALETTE.BIN 768 B;
  R8 and R16 frame counts agree (800 x 32x32 in BLOXBASE); real-map frames identical to the
  C# expected on Linux and emulated WarpOS (sha256 a6a679ba…), PNG inspected: correct terrain.
- Findings: terrain templates may omit `Id` (FieldLoader default 0) and `Frames`; tileset
  `Images` name the true-colour `.R16` while the indexed twin is `.R8`.
- Board still NOT RUN. Pack is 143 KB for one 28x24 map; real play also needs sprites (units,
  buildings), rules and sounds converted next.

## Session 20 — 2026-11-23 (real unit/building sprites)
- Added `PackBuilder/D2kSprites.cs` (`d2ksprites`), pack types `SPR8`/`SLAY`, `SpriteSet` +
  `--d2ksprites`, host gate 16 (NUnit now 17; gates 15/16 report NOT RUN without a pack in $D2K_OUT).
- 33 real frames (quad x32 facings, one conyard.atreides frame) identical to the C# expected on Linux
  and emulated WarpOS (sha256 prefix recorded in the run output). PNG inspected: sprites are correct.
- Palette-budget measurement (python scan of the real R8 files): terrain union 131/256 indices,
  sprites+terrain 250/256, remap ramp 240..255 -> no room for extra player banks (see plan).
- Outside repo: `/home/mirek/d2k-out/spr.*`; `Dev:OpenRA`: `on_spr2`, `spr.pack`, `spr_wos.bin`.
- Board NOT RUN.

## Session 21 — 2026-11-23 (FAILED attempt: palette reduction + player banks; rolled back)
- Attempted the M5 palette design (128-slot weighted median cut + 8x16 per-player banks) as a
  `PackBuilder scene` command over real content. Did NOT converge: the upstream `ImmutablePalette`
  ctor deterministically aborts the runtime when called from this new tool while the IDENTICAL call
  in `d2kmap` works (no diagnosis in the time budget), and my rewrites under pressure started
  producing unverified/broken code — stopped there deliberately.
- Rolled back completely: `PackBuilder/Scene.cs` deleted, dispatch removed; `d2ksprites` output
  re-checked byte-identical; full host gate suite PASS; `git diff --check` clean.
- Lesson recorded: never push through with unverified rewrites; land the palette work in small
  verified pieces (next attempt: root-cause the ctor abort first, or do the reduction in the
  existing python tooling with upstream colour maths reimplemented there).
- The M5 player-colour design decision (reduction vs fewer players vs 16-bit) remains OPEN.

## Session 22 — 2026-11-24 (M5 palette: root cause + scene landed)
- Root-caused yesterday's mystery enough to work around: the abort (bogus single-frame
  IndexOutOfRangeException that `catch (Exception)` cannot catch, point moves with code layout)
  happens ONLY inside the big PackBuilder binary; the identical calls work from a minimal program
  against the same OpenRA.Game.dll (native gdb backtrace: CLR abort path). NOT diagnosed further;
  NOT upstream's code. Workaround: palette computation lives in its own small project
  `PackBuilder/palette` (like extract/), which works reliably.
- Second trap: PackBuilder.csproj's `**/*.cs` glob (Directory.Build.props) compiles sibling dirs —
  palette/Program.cs was being compiled INTO OpenRA.PackBuilder.dll. Fixed with explicit
  `Compile Remove` for palette/**, obj/** (and extract/** already removed).
- Palette quality: first median cut was bad (mean 42, max 307); switched to Ward-style weighted
  greedy merging + fixed a wrong-mean-slot bug: mean 0.19, max 67/255 (excellent).
- Landed: `d2kpalette` tool (palette + 256-byte index map), `d2kmap ... banks` (real terrain +
  8 quads in 8 bank colours + conyard frame, remapped through the map), pack types SLA2,
  `SpriteSet` v2 + `BuildPlayerLutRange`, `--d2kscene`, host gate 17 (NUnit now 18).
- Verification: scene identical to C# on Linux and emulated WarpOS; PNG inspected (terrain intact,
  8 visibly different player colours); plain d2kmap pack byte-identical after the refactor
  (LoadTerrain extraction); d2ksprites/d2krender still identical. Board NOT RUN.
- Outside repo: `/home/mirek/d2k-out/scene.*`, `banks.palette`; `Dev:OpenRA`: on_scn1, scene.pack,
  scene.palette(.map), scene_wos.bin.

## Session 23 — 2026-11-26 (M4 slice 10: blocked-path Move branches)
- Added the blocked-path branches of `Move.PopPath` to the engine (`MoveWorldCtx`,
  `MoveCanEnter`, `MoveEvalPath`, `PopPathCtx`, `MoveTickCtx`, `UnblockDestination` in
  `engine/moveact.*`), fixture `native/tests/blockedmove/` (C# generator + native
  `engine/blockedfixture.cpp`, `--blockmovetest`), host gate 18 (NUnit is now gate 19).
- 10 scenarios, 540 trace lines: reach-around, walk-blocked, avoid-fight, no-nudge, nudge,
  dest-fight, unblock, wait-blocked, wait-unblock, wait-repath (a blocker leaves at tick 33 so the
  repath after the wait succeeds). Identical to the C# generator on Linux and emulated WarpOS
  (sha256 830059c7…). `--acttest` re-run from the same WarpOS binary: still identical. Board NOT RUN.
- Makefiles now track header dependencies (`-MMD -MP`, `-include *.d`); closes the stale-object
  trap from Session 16. Full rebuild of both targets done; all other fixtures unchanged.
- Fixed in the engine: the repath graph was stateless (Get/Set no-ops), i.e. any repath would
  have looped forever. Found by review after a busy loop under an ASAN harness and a segfault.
- Transcription errors found by re-reading Move.cs (they were on BOTH sides, so parity could not
  catch them): the next cell is removed from the path only on the success return; `nearEnough`
  was ignored; the nudge test uses the default `BlockedByActor.All`. Also fixed on both sides:
  the same-tick run of a freshly queued child, the starting facing, arc support in this fixture.
- Fidelity limits recorded in the plan and PORTING-TESTS.md: the Move scheduling is still a
  transcription (real private classes never executed against the port); full 8-neighbour graph
  instead of the dense graph's directed-neighbour pruning; `CellIsEvacuating`, temporary blockers,
  `ignoreActor`, sub-cells, backward moves and terrain orientation are not modelled.
- Docs: `PORTING-WARPOS.md` (slice 10, M4 port checkbox -> [~], status line), `PORTING-TESTS.md`
  (fixture table + status), `docs/porting-test-environment.md` (new §8c host-side traps).
- Outside repo: `Dev:OpenRA` gained `on_bm1`, `blockedmove_wos.txt`, `act_wos2.txt` (disposable).
  A temporary ASAN harness under `native/build/asan` was removed.

## Session 24 — 2026-11-26 (commit + handoff document)
- Added `next_steps.md`: where the port stands per milestone, the exact build / test / converter
  commands, the important notes (upstream policy, game content outside the repo, board NOT RUN,
  fidelity limits, palette design, traps) and the ordered next steps.
- `PORTING-WARPOS.md`: replaced a stale status bullet (it still said the Dune 2000 content was
  not installed) and added a pointer to `next_steps.md`.
- Re-validated every command quoted in `next_steps.md` by running it into a scratch directory:
  all outputs byte-identical to the earlier ones (packs, renders, palette + index map), and the
  CD extraction reproduces `~/d2k-content/base` exactly. Scratch copy deleted.
- Committed the whole port tree (native/, PackBuilder/, docs/, PORTING-*.md, next_steps.md and
  the AGENTS.md working rules) as one commit on `bleed` on top of 4cc9a9f629. Checked before
  committing: no build outputs, no binaries, no secrets and no game-derived files in the set
  (124 files, ~4 MB); the only tracked upstream file that differs is AGENTS.md, which replaces
  upstream's "no autonomous participation" policy (original in 9636b63eae) with the rules of this
  private port — flagged to the user.
- Outside repo: nothing added this session.

## Session 25 — 2026-11-27..28 (M3: live scrolling scene + log location; branch `amiga`)
- 2026-11-27: added `LiveScene` (`native/engine/livescene.*`): loads a `d2kmap ... banks` pack
  and draws any frame deterministically (scroll = pure function of the frame number, full sweep
  of atreides-01a in 2304 frames). `--pack FILE` makes the window loop scroll the real scene
  instead of the test pattern (M3 exit-test harness); `--scenelive` renders four frames
  headlessly. Scene placements are WORLD coordinates now (converter + engine): the static
  expected frame was regenerated by the C# converter and both paths re-verified.
- 2026-11-28: fixed the log location — the windowed run's `openra.log` was written relative to
  the launching shell's current directory and a run's statistics were lost. `Platform::
  LogFilePath()` now returns `PROGDIR:openra.log` on WarpOS (also for `--sim` and `--smoke`).
- Verification: all 20 host gates PASS on the final tree (new gate 19: live frame 50 == the
  static C# scene frame). Emulated WarpOS: `--scenelive` four frames identical to Linux
  (sha256 f94e4832…); window loop with the scene, 2500 frames in 50.16 s with 7 late frames and
  the log beside the program; screenshot analysed against the world image (frame 546, scroll
  68,30, sprites at their world positions). Baseline without the scene in the emulator: 600
  frames, 1 late, about the same input/present time per frame. EMULATION ONLY — no performance
  claim; the exit test is NOT RUN until the board measurement.
- `next_steps.md` now contains the exact first board measurement (driver copy and direct lock,
  what to send back). Also updated `PORTING-WARPOS.md` (M3 renderer note, status line),
  `PORTING-TESTS.md`, `docs/porting-test-environment.md` (§8b: five new traps).
- Repository: the port moved to a new local branch `amiga` (the first port commit 58db7086b3
  plus this one); local `bleed` still points at 58db7086b3. NOT pushed: the only remote is
  `origin` = upstream `OpenRA/OpenRA`, which has no write credentials here and whose own
  policy does not permit autonomous participation. Waiting for the user's fork URL.
- Outside repo: `Dev:OpenRA` gained `on_live1`, `on_live2`, `scenelive_wos.txt`, `openra.log`
  (disposable).

## Session 26 — 2026-11-28 (published to the fork)
- User confirmed the fork is their own account (`Mirq`). Checked first, read-only: the fork
  exists with only `bleed` at 4cc9a9f629 (no `amiga` to collide with); the GitHub CLI is logged
  in as `mirq`; no secret patterns and no game-derived files in the two commits to be published
  (the `.aud` / `.r16` files my grep listed are assets upstream OpenRA ships itself).
- Repository config change (outside the tracked tree, revert with `git remote remove fork`):
  added remote `fork` = `https://github.com/mirq/OpenRA.git`. `origin` (upstream OpenRA) is
  untouched and was not pushed to.
- Pushed `amiga` (1b18641a84) to the fork with `git -c credential.helper='!gh auth git-credential'`
  (one-off credential helper; nothing persisted). Verified with `git ls-remote`: fork has
  `amiga` = 1b18641a84 and `bleed` = 4cc9a9f629. Local `amiga` tracks `fork/amiga`. No pull
  request was opened.
- `next_steps.md`: new section "Where the code lives" (fork / upstream rule); the AGENTS.md note
  no longer calls this a private fork, since the branch is now public on the user's fork. The
  commit author address (the user's configured git identity) is public with it.
- This entry and the `next_steps.md` change are the commit that follows; nothing else changed.

## Session 27 — 2026-11-28 (first real-board runs; first mission's start state on the A4000)
New machine (`/home/maria`): toolchain ppc-amigaos-gcc 11.5 (`/opt/ppc-amigaos`) + MOS2WOS at
`~/amiga/toolchains/mos2wos/gg` (`source ~/amiga/env.sh`; `Makefile.wos` takes both), system
.NET SDK 10.0.115. The build works unchanged with gcc 11.5.
- Content: CD image `~/Pobrane/Dune.2000...CD.7z` (raw 2448-byte sectors) converted to
  `~/d2k-extract/DUNE2000.iso`; `PackBuilder/extract` -> `~/d2k-content/base`; packs in `~/d2k-out`.
  The 1.06 patch (OpenRA requires it) downloaded from OpenRA's mirror (zip SHA1 86f3e468…,
  matches `mods/d2k-content/installer/downloads.yaml`) -> `~/d2k-content/patch106/DATA.R16`.
- **Content bug fixed:** the sequences number frames of the 1.06-patched DATA.R16; the CD's
  DATA.R8 lacks three inserted blocks (2518..2765, 3618..3622, 4264..4274). `D2kMap.R8Index`
  maps them; the old "conyard" (frame 2807 of the CD file) was a 26x25 turret fragment, the
  real one is R8 frame 2559 (94x84). Gates 16/17/19 regenerated and pass.
- Board, first runs ever: RNG trace (`--sim 1000 --seed 42`) and `--d2kscene` byte-identical to
  C#. Window loop hung the machine (see test-environment §9: GetSysTimePPC spin) -> clock replaced
  by OpenCMR2's `wos_clock.c`; newlib malloc replaced by OpenCMR2's `wos_malloc.c` (user's
  standing pattern from civctp2/OpenCMR2; host test = gate 21). **M3 exit test on the board:
  2500 frames in 50.01 s, 1 late, 0 late sim ticks; per frame input 0.6, draw 3.8, present
  5.9 ms (bitmap lock), 9.6 ms idle.**
- First mission: `PackBuilder d2kmap MAP CONTENT OUT.pack OUT.render mission` places the map's
  own actors (atreides-01a: 3 trikes, 6+4 infantry, construction yard; invisible markers
  skipped, unknown types a hard error) with OpenRA's facing/offset/footprint rules;
  `D2kPalette CONTENT OUT [RRGGBB...]` takes the map's player colours (5A7394 D64A42). Engine:
  `--keys` = arrow-key camera; key presses latched per frame (`InputState::keyPressed`). Linux
  render == C# expected; on the board the start view equals it and the camera scrolls.
- Also: `pack.cpp` reports path + errno; `OPENRA_WAKER=0` skips the emulator-only waker task.
- Outside the repo: `~/d2k-extract`, `~/d2k-content/{base,patch106}`, `~/d2k-out` (game data,
  delete to revert); on the Amiga `PI0:openra/` (ora1..ora7, packs, logs; disposable),
  `ENV:OPENRA_WAKER` was set to 0 then lost at the power cycle. One soft reboot attempt and one
  power cycle (user-approved) after the hang.
- Not committed (user did not ask).

## Session 28 — 2026-11-30 (plan P0-P4: mouse, menus, real-rules data, world harness, playable moves)
- TF Pi renamed to `a314.local` (user-run sudo on the Pi; `raspberrypi.local` is another Pi now);
  `~/.ssh/known_hosts` gained `a314.local` (key verified = the old 192.168.100.50 key);
  `~/.claude.json` amiga MCP `--host mirek@a314.local`; `~/amiga/tfpi-mcp-proxy` default/README too.
- P1/P2/P3 as in `PORTING-WARPOS.md` §10; commits on `amiga` (not pushed).
- Content outside the repo: `~/d2k-content/patch106/DATA.R16` (1.06 patch from OpenRA's mirror),
  `~/d2k-support` (PackBuilder d2ksupport: links to `~/d2k-content/base` + rebuilt DATA.R16),
  `~/d2k-out/{ui.pack,mission.pack}`.
- Board: agent-started (`amiga_start`) runs die intermittently (#80000008); start from the A314
  shell. The game was left running on the board for the user. Open question: after screen changes,
  captures show the top rows of the previous screen for a few seconds.
- Found and fixed: PackBuilder aborts came from OpenRA logging to unregistered channels (debug,
  perf); sprites read from OpenRA sheets used the wrong byte (BGRA, Util.ChannelMasks).
- A separate agent is porting HierarchicalPathFinder in a git worktree (route parity).

## Session 28b — 2026-11-30 (worktree agent; M4 slice 11: the real path finder)
- Worktree branch fast-forwarded from `bleed` to `amiga` (a6ab819ac2) before any work.
- Ported `PathFinder.FindPathToTargetCell` (single source) + `HierarchicalPathFinder` +
  the world-bound `DensePathGraph` to `native/engine/hpf.*`; `PathSearch` gained custom
  heuristics, `ExpandToTarget`/`ExpandAll`/`FindBidiPath`; `ActorMap` keeps sub-cells
  (`HasFreeSubCell`), `UpdateCellBlocking` honours `SharesCell`.
- Found while porting: `Move.OnFirstRun` tries `PathSearchOrder` = All, Stationary, Immovable,
  None (not Immovable first). `SimWorld::IssueMove` now does the same; trike 10's route
  (9,11 10,12 10,13 10,14 9,15 ...) comes from the `All` search around trike 12.
- New fixture `native/tests/hpf/` (C# `OpenRA.HpfFixture`, 3,638 queries) and gate 23.
  Linux PASS; WarpOS NOT RUN. Mutation check: breaking `AbstractNodeForCost`, the weight or
  the bidi order makes 76..120 lines differ; the abstract-cell tie-break is not exercised.
- Pack format: new `pathing` (`PTH1`) entry, written by `D2kWorld`; regenerate the mission pack
  (`dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-01a ~/d2k-content/base
  ~/d2k-out/mission.pack ~/d2k-out/mission.render mission ~/d2k-support`). Old packs are refused.
- Outside the repo: nothing in `~/d2k-out` was changed (another session rewrote
  `mission.pack` during this one); the regenerated pack and the test traces live in the session
  scratchpad only. `bin/` gained `OpenRA.HpfFixture.dll` (build output, gitignored).

## Session 28c — 2026-11-30 (worktree agent; world parity: sub-cells + combat on 01a)
- Worktree branch reset to `amiga` (5e6d1b2b4f) before any work.
- Harness (`native/tests/world/csharp/Program.cs`, additive): trace lines gained the actor's
  `IHealth.HP` and the tick line `SharedRandom.TotalCount`; `WORLDHARNESS_RNGLOG=FILE` runs
  World.Tick step by step and logs trait orders + every SharedRandom draw (how the draw order was
  found: AutoTarget scans, WithInfantryBody idle animations, InstantHit inaccuracy). No upstream
  C# was changed (a temporary MersenneTwister hook was considered and not used).
- Ported: the activity scheduler (Activity.cs/ActivityUtils.cs), Move with sub-cells and
  Mobile.OccupiedCells' SharesCell hack, Turn, MoveWithinRange, Attack (+MoveCooldownHelper),
  AutoTarget, AttackFrontal/Armament, InstantHit, SpreadDamage, Health, TakeCover,
  TerrainModifiesDamage, WithInfantryBody (+Animation timing). `SimWorld::OrderTick` corrected
  (measured 0..13: `(t + 2) / 3 * 3 + 3`). HPF FindPath gained `inReverse` (FindPathToTargetCells).
- Pack format: new `combat` (`CMB1`) entry (PackBuilder `D2kCombat.cs`); old packs are refused.
  Regenerate: `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-01a
  ~/d2k-content/base OUT/mission.pack OUT/mission.render mission ~/d2k-support` (needs
  `OUT/mission.palette{,.map}`). `~/d2k-out/mission.pack` was NOT regenerated (another session
  owns it): the game needs a regenerated pack there before it can start 01a again.
- Gate 27 (01a world vs OpenRA, 400 + 1000 ticks): Linux PASS; WarpOS NOT RUN. All gates PASS
  with `D2K_OUT` = the session scratchpad.
- Outside the repo: only the session scratchpad (packs, traces). `bin/` build outputs (gitignored).

## Session 29 — 2026-11-30 (P8 sound, first part)
- Unit voices: PackBuilder `D2kSounds` (VOI1/SND1 entries in the mission pack, clips resolved
  like `Sound.PlayPredefined`, decoded by OpenRA's sound loaders), `native/audio/sounds.*` on
  OpenCMR2's mixer, `Platform::OpenAudio/PumpAudio` (SDL queue; WarpOS: OpenCMR2's AHI ring,
  `platform/wos_ahi.c`). Units answer Select / Action.
- Board: the AHI prefs default is "CA0106: HiFi 24 bit stereo++"; with it every frame was late
  (present 110-146 ms, 6-8 s screen open). First worked around with Paula 14-bit; the user wants
  CA0106 16-bit, so the engine now replaces a HiFi / >16-bit default by the best 16-bit non-HiFi
  mode of the driver (AHI_BestAudioID): "CA0106: 16 bit stereo" 48 kHz, 0 late frames in the
  mission (present 1.5 ms), main menu present 12.5 ms. `--ahimodes` lists the modes. New ini
  keys: `[audio] enabled`, `ahi_mode` (0 = that automatic choice).
  Voices verified by the log (`sound: trike.Atreides Select -> A_VSEL3.AUD`, output peak 6791);
  not heard: the phone mic picks up only room noise (as in OpenCMR2: speakers likely not wired).
- Found: `Makefile.wos` had no header dependencies; a stale `game.o` built against the old
  `Sounds` layout hung the board at mission start. Now `-MMD -MP` + `-include`.
- Board traps: wget'd files lack the `e` bit (`Protect +e`); the ini beside the program cannot be
  read from PI0: (PPC fopen), so tests run from `RAM:ora/`; homing the pointer to a corner
  edge-scrolls the map in a mission.
- Mission browser on the board: work 32.5 ms + present 6-10 ms (every frame late) -> 15.2 ms +
  1.9 ms, 0 late frames: `TileBlit` lost its per-pixel divide and bounds checks (output
  byte-identical on Linux), and the shellmap is not redrawn behind the full-screen browser.
- Outside the repo: `PI0:openra/openra.ini` (`[audio] ahi_mode=0`), `RAM:ora/` (lost at reboot);
  `~/d2k-out/mission.pack` regenerated with sounds. The board is idle (last runs: RAM:ora/ora20, timed).
- Worktree agent running: infantry sub-cells + combat parity (P4 rest / P5).
- Merged the world-parity agent (session 28c). Gate 27 needed a rebuilt `OpenRA.WorldHarness`
  (stale DLL wrote traces without health). `~/d2k-out/mission.pack` regenerated (combat + sounds).
- Gate 27 on the board: `--simworld` with `orders-01a.txt` (400 ticks) and
  `orders-01a-combat.txt` (1000 ticks) from RAM:, traces uploaded to the PC with
  `wget --post-file` to a small receiver (scratchpad `recv.py`, port 8766): both identical to
  the C# traces. C# baseline PASS / Linux parity PASS / WarpOS parity PASS.
- Attack orders: `SimWorld::IssueAttack[At]` (AttackBase.ResolveOrder), order files accept
  `<tick> <actor> Attack <target actor>` (native + harness). `orders-01a-attack.txt` diverges
  from OpenRA at once because OpenRA ends attacks on fogged targets: shroud/fog port handed to a
  worktree agent (with that fixture as its driver); economy/production (P6) to another agent.
- Game: right click on an enemy = attack, OpenRA targeter cursors (select/move/attack/
  generic-blocked, exported from MOUSE.R16), health bars on selected units
  (SelectionBarsAnnotationRenderable). Board (ora22, CA0106 16-bit): trike ordered onto a
  Harkonnen infantryman kills it; 0 late frames, present 1.6-4 ms in the mission.


## Session 30 — 2026-12-01 (worktree agent; P8 simulation: shroud and fog, strict parity)
- Worktree branch reset to `amiga` (14aa00aafd) before any work.
- Ported (new file `native/engine/shroud.cpp`, SimWorld members; small hooks in `simworld.cpp`,
  `activity.cpp`): Shroud.cs (fog on, no explored map; cells resolve in the player actors' tick
  between the activity and trait passes), AffectsShroud/RevealsShroud.cs (AddedToWorld,
  CenterPositionChanged with MoveRecalculationThreshold, MovementTypeChanged(None),
  RemovedFromWorld), RevealOnDeath.cs + RevealShroudEffect.cs (the missing piece for the existing
  fixtures: dead infantry reveal for 100 ticks), HiddenUnderFog, FrozenUnderFog +
  FrozenActorLayer, TargetExtensions.Recalculate (bots ignore visibility), Attack.cs /
  MoveAdjacentTo.cs hidden-target and frozen-target logic, AutoTarget.ChooseTarget visibility +
  frozen candidates, AutoTarget.Damaged visibility. SimTarget gained FROZEN.
- Harness (additive): per-tick `S <player> <visible> <explored> <hash>` and
  `F <viewer> <id> <Visible> <IsValid> <HP>` lines; `compare_world.py` compares them.
- Pack: new `shroud` entry (`SHR1`, version byte 1), PackBuilder `D2kShroud.cs`; packs without it
  are refused. Regenerate: `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-01a
  ~/d2k-content/base OUT/mission.pack OUT/mission.render mission ~/d2k-support`.
  `~/d2k-out/mission.pack` was NOT regenerated (another session owns it): the game needs it
  regenerated before it can start 01a again.
- New fixture `orders-01a-fog.txt` (scout, attack, target hides in fog). Found: the harness cannot
  order Harkonnen units (OpenRA drops orders for actors the client does not own); the native
  `IssueMove` / `IssueAttack` accept them.
- Gate 27 (4 runs) Linux PASS; all gates PASS with `D2K_OUT` = the scratch dir below; WarpOS build
  OK; WarpOS parity NOT RUN.
- Outside the repo: only `scratchpad/shroud-agent/` (packs, traces; the session scratchpad root is
  shared with other agents -- one of them overwrote `scratchpad/out/` meanwhile). `bin/` build
  outputs (gitignored).

## Session 30 — 2026-12-01 (worktree agent; plan P6: economy and base building, strict parity)
- Worktree branch reset to `amiga` (f7b10d7a39) before any work; `amiga` (shroud merge dd2ec744a7)
  merged back in at the end.
- Harness (additive): orders `<tick> @<player> StartProduction <type> <n>` and `PlaceBuilding <type>
  <x> <y>` issued as the UI issues them; trace lines `P` (cash, resources, capacity, power), `Q`
  (queue items), `R` (changed resource cells). `HeadlessWorld` turns `Refinery.ShowTicks` off (its
  FloatingText needs Game.Renderer; not synced, no SharedRandom).
- Ported (C# files cited per function): PlayerResources, PowerManager / Power / ScalePowerWithHealth,
  ClassicProductionQueue + ProductionItem + TechTree prerequisites, PlaceBuilding + BuildingUtils +
  IsCloseEnoughToBase, Building / D2kBuilding (concrete, rock damage), BuildableTerrainLayer +
  Locomotor.UpdateCellCost, StoresPlayerResources, FreeActorWithDelivery + Carryall + Aircraft
  (Fly, Land, TakeOff, DeliverUnit, ReleaseUnit, RemoveSelf), Harvester / DockClientManager /
  DockHost / Refinery (FindAndDeliverResources, HarvestResource, MoveToDock, MoveOntoAndTurn,
  GenericDockSequence, WithDockingAnimation timing), PathFinder.FindPathToTargetCellByPredicate,
  ResourceLayer.RemoveResource, KillsSelf + GrantConditionOnTerrain + SpawnActorOnDeath + SpiceBloom
  (lifetime draw). Actors are created at runtime (`SimWorld::CreateActor`, next ActorID from the
  pack); frame-end tasks are one ordered queue (`RunFrameTasks`). Shroud: runtime actors get their
  template's reveal record, FrozenUnderFog state, HiddenUnderShroud (the bloom).
- Pack format: `economy` (`ECO1`, new, `PackBuilder/D2kEconomy.cs`), `combat` `CMB1` -> `CMB2`
  and `shroud` v1 -> v2 (template records appended). Old packs are refused. Regenerate:
  `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-01a ~/d2k-content/base
  OUT/mission.pack OUT/mission.render mission ~/d2k-support` (needs `OUT/mission.palette{,.map}`).
  `~/d2k-out/mission.pack` was NOT regenerated: the game needs that before it can load 01a again.
- Gate 28 (01a base building, 4000 ticks, identical incl. shroud): Linux PASS; WarpOS NOT RUN.
  Gate 27 (4 fixtures) still PASS. `PACKBUILDER_TRAITS=1` prints each template's trait lists.
- Outside the repo: only the session scratchpad (`out/` packs, traces). `bin/` build outputs.
- Merged the shroud/fog agent (session 30) and the economy agent (P6, gate 28: 4000 ticks of
  base building identical). Both rebuilt `~/d2k-out/mission.pack` (shroud v2, CMB2, ECO1,
  shroudart). Gates: C# baseline PASS, Linux parity PASS (27 x4, 28); WarpOS parity of gate 28
  NOT RUN yet.
- Game: D2k sidebar frame (ui.pack sidebar images), shroud + fog drawn with OpenRA's
  ShroudRenderer edge art (PackBuilder D2kShroudArt "shroudart": per-pixel brightness levels from
  the Subtractive/Multiply blends), enemies hidden under fog and not targetable, camera edge
  scroll at the screen edge with a 414 px map view. Board (ora26, CA0106 16-bit), mission with a
  unit moving: work 9.4 ms, present 2.9 ms, input 1.7 ms, 0 late frames (shroud edge masks are
  cached per cell and updated from ShroudChanges; uncached it was work 11.6 ms).
- Game: production sidebar (cash counter as IngameCashCounterLogic, power excess, Building tab +
  ProductionPalette icons, READY, placement preview + PlaceBuilding), runtime actor images
  (PackBuilder "typeimg"/"icon.<type>"). Board (ora27): wind trap built, placed, power 50 -> 150,
  refinery unlocked; work ~10 ms, present ~1.7 ms, 0 late frames.
- Board incidents: one run (ora26) vanished while leaving the mission (no quit line, its screen
  and AHI left allocated; the next run blocked). Not reproduced: the same abort+quit path is clean
  on Linux under AddressSanitizer. Watch for it. After the following reboot the Amiga's TCP/IP
  did not work (wget rc 20); files went `scp` -> TF Pi share (`mirek@a314.local:a314shared/openra`)
  -> `Copy PI0:... RAM:d/` instead. Left on the board: ora27 running from RAM:ora with data in RAM:d/.
- WarpOS parity (ora28 = amiga 3f620b93b1, run from RAM: via the TF Pi share because the Amiga's
  TCP/IP was down): orders-01a 400, -combat 1000, -attack 800, -fog 800, -base 4000 ticks all
  identical to fresh C# traces (actors, shroud, frozen actors, economy). Gates 27 and 28:
  C# baseline PASS / Linux parity PASS / WarpOS parity PASS.


## Session 31 — 2026-12-01 (worktree agent; plan P7: the mission script, strict parity)
- Worktree branch reset to `amiga` (3f620b93b1) before any work.
- Harness (additive): runs WITH Lua (no `nolua`): `HeadlessWorld` installs a stand-in
  INGAME_ROOT/MISSION_TEXT label (UserInterface.SetMissionText) and drops `ShakeOnDeath` (ScreenShaker
  reads the WorldRenderer when a building dies; camera only). Trace gained per tick `M <prefix>: <text>`
  (mission-pool chat lines), `N <player> <notification>` (the script's PlaySpeechNotification, recorded
  by a Lua stand-in for the Media table), `X <text>` (mission text when changed), `W <player>
  <WinState>` and `O <player> <id> <type> <required> <state>`. Orders accept `ForceAttack`.
  `WORLDHARNESS_RNGLOG` now also logs WorldLoaded draws and the activity tree with children.
  `compare_world.py` compares the new lines.
- Found: Lua-created actors tick their ITick traits before they are in the world
  (World.ApplyToActorsWithTrait covers every undisposed actor: Mobile.UpdateMovement sees the jump
  from 0,0, WithInfantryBody goes Moving -> Waiting before the first idle tick); WithInfantryBody.Created
  draws idleDelay; Mobile with LocationInit has OccupiedCells before AddedToWorld (RevealsShroud's
  footprint); the Harkonnen of 01a are a `campaign` bot (bot-owned conditions: AutoTarget priorities
  per owner are exported); LuaScript's WorldLoaded draws SharedRandom after SpawnMapActors' 10 draws.
- Native: `script/mission.*` (MissionScript), Hunt / AttackMoveActivity / CallFunc (`activity.*`),
  `HierarchicalPathFinder::PathExists`, SimWorld hooks (TickIdle, AddToWorld, RemoveFromWorld, the
  world actor's tick, the effect pass, FT_SCRIPT frame end tasks, trace). `--simworld --lua` (default
  nolua). SimWorld::StartScript / Script() for the UI (messages, speech, mission text, objectives,
  win states, GameOver). `game.cpp` untouched.
- Pack format: new `script` entry (`SCR1` v1, PackBuilder `D2kScript.cs`); the types the map's own
  scripts name (light_inf, trike) became economy templates (`ECO1` content, same format). Regenerate:
  `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-01a ~/d2k-content/base
  OUT/mission.pack OUT/mission.render mission ~/d2k-support` (needs `OUT/mission.palette{,.map}`).
  Packs without the entry still load (Lua off); `StartScript` refuses them.
- Gates with `D2K_OUT` = scratch: all PASS incl. 27, 28 unchanged and new 29 (orders-01a-lua 3000,
  orders-01a-win 4990); C# baseline PASS, Linux parity PASS, WarpOS build OK, WarpOS parity NOT RUN.
  01b (own pack, no orders, 3000 ticks with Lua) identical too (manual, not a gate).
- First remaining difference (not a gate): `orders-01a-lose.txt` (units force-fire on their conyard)
  diverges at tick 233: the conyard's WithDamageOverlay / FloatingSpriteEmitter draw SharedRandom when
  damaged (not ported). The orders file is kept for when they are.
- Outside the repo: only `scratchpad/lua-agent/` (packs incl. `b/` for 01b, traces). `~/d2k-out` NOT
  touched: its mission.pack still loads without Lua; StartScript needs a regenerated one. `bin/` build
  outputs (gitignored).

## Session 32 — 2026-12-01 (main session: rendering, script UI, board parity)
- Game: spice (D2kResourceRenderer art "spiceart"), concrete (BuildableTerrainLayer tiles
  "concreteart"), death animations and death explosions ("death.<type>"), production clock
  ("clockart"), the mission script's lines / mission text / objectives / result panel, speech
  notifications ("speech.<notification>": script speech, Building, BuildingReady,
  BuildingCannotPlaceAudio). Merged the P7 agent (session 31, gate 29).
- Board parity (ora28/ora30 from RAM: via the TF Pi share): gates 27 (4 runs), 28 and 29 (lua 3000,
  win 4990 ticks) identical to OpenRA. C# baseline PASS / Linux PASS / WarpOS PASS.
- Board game with the script (ora31): work ~11 ms, present ~1.7 ms, 0 late frames, Reinforce
  speech at ~25 s; the mission pack (6.8 MB with 45 speech files) loads in ~4 s.
- Found: the runs that vanished on the board (ora26, ora29) hit the economy's unported spice
  bloom burst (~tick 5000) and abort()ed, leaving screen and AHI allocated. Now SimAbort (log,
  flush, platform shutdown, exit): verified on the board (exit at 239 s, screen closed). An agent
  is porting the bloom burst and sandworms for a 20000-tick parity run.
- Amiga TCP/IP is down after reboots in this session; files go through the TF Pi share.

## Session 33 — 2026-12-01 (worktree agent; plan P9: a long game of 01a, strict parity)
- Worktree branch reset to `amiga` (96e0d3c121); `amiga` (16c12aed6f SimAbort, 73a3e6919c pack
  limit 2048) merged in during the session.
- Ported (`native/engine/creeps.cpp`, hooks in `simworld.cpp`, `economy.cpp`, `activity.*`, `shroud.cpp`;
  C# file per function in the code): SpiceBloom.cs (burst: Kill -> SpawnActorOnDeath, SeedResources,
  FireWarheadsOnDeath in that trait order; FireProjectilesEffect), Bullet.cs (constructor draws,
  inaccuracy, flight length, bounces, WPos.LerpQuadratic, AnyValidTargetsInRadius + HitShape
  Circle/Rectangle.DistanceFromEdge), CreateResourceWarhead.cs + ResourceLayer.CanAddResource /
  AddResource, FireWarheadsOnDeath.cs, FireProjectilesOnDeath.cs, KillsSelf.cs (lifetime draw at
  creation), ActorSpawnManager.cs + ActorSpawner.cs, Wanders.cs, Sandworm.cs, AttractsWorms.cs,
  AttackSwallow.cs (SwallowTarget = Attack without visibility + AttackRequiresEnteringCell),
  SwallowActor.cs, HarvesterInsurance.cs, RevealOnFire.cs, RevealOnDeath's WinState check (found by
  the long run: the Harkonnen had lost, OpenRA adds no death reveal), WithDamageOverlay.cs (+ the
  Animation.Tick/PlayThen timing of its sequences; DamageState is a flag enum 1..32).
- Pack format: `combat` CMB2 -> CMB3 (projectile kinds incl. Bullet, CreateResource warhead,
  AttackSwallow, SpiceBloom weapon, FireWarheadsOnDeath, HitShapes, WithDamageOverlay,
  FireProjectilesOnDeath, husk count), `shroud` v2 -> v3 (RevealOnFire), new `creeps` (CRP1,
  PackBuilder `D2kCreeps.cs`: ActorSpawnManager state, HarvesterInsurance, ActorSpawner,
  AttractsWorms, Sandworm, the bloom's spawn, KillsSelf.Delay). Templates gained the bloom's spawn
  point and the ActorSpawnManager actors (sandworm, owner from RequiresSpecificOwners). Regenerate:
  `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-01a ~/d2k-content/base
  OUT/mission.pack OUT/mission.render mission ~/d2k-support` (needs `OUT/mission.palette{,.map}`).
  `~/d2k-out/mission.pack` was NOT regenerated: the game needs it rebuilt before it loads 01a again.
- SimWorld API for the UI (simworld.h): `BloomStage(actor)` (growth sequence 0..2), `WormAttacking`
  (Sandworm.IsAttacking: mouth/sand overlay). Sandworms are ordinary actors (type `sandworm`, owner
  Creeps, HiddenUnderFog). PackBuilder's images skip the sandworm ("not indexed art"): no worm sprite yet.
- Fixtures: new `orders-01a-long.txt` (20000 ticks with Lua); `orders-01a-lose.txt` now identical
  (2000 ticks checked). Gate 29 runs lua 3000, win 4990, lose 1000, long 20000 (C# ~40 s, native ~2 s).
- PackBuilder `PACKBUILDER_TRAITS=1` also prints killed / disposing / attack trait orders and overlays.
- Outside the repo: only `scratchpad/worm-agent/` (packs, traces, a throwaway `placemap` tool that
  printed where silos fit). `bin/` build outputs (gitignored).
- Merged the creeps agent (session 33: bloom bursts, sandworms, damage effects; gate 29 x4 incl.
  a 20000-tick run and the loss). Board parity (ora33): orders-01a-lose 1000 and orders-01a-long
  20000 ticks identical to C#. Game: sandworm (RGBA art, nearest colours) and bloom growth stages
  drawn; a Linux game ran 7000 ticks past the old bloom stop. Objectives panel wraps long lines.
  Another agent is porting the remaining reachable unported paths (husks, crushing, two
  refineries, carryall landing search, terrain damage, self-repair, concrete damage).
- P9 sign-off run of 01a on the board (ora34 = 94fd97229a): `--mission atreides-01a --replay
  orders-01a-win.txt` plays the parity-checked winning order file through the normal game (UI,
  Lua script, CA0106 16-bit sound): base built, harvester delivers, "Win" speech at 188 s,
  Accomplished panel. Phone video recorded (the speech is audible: CA0106 output confirmed).
- A gate 29 FAIL ("tick 3000 missing") was a concurrent gate run of an agent sharing
  /tmp/opencode; rerun alone: PASS. Don't run the gate script in parallel.

## Session 34 — 2026-12-01 (worktree agent; the rest of a game of 01a / 01b, strict parity)
- Worktree branch reset to `amiga` (274f19e705); `amiga` (a9671dcd3b: order files, worm/bloom art)
  merged in at the end (`#<ActorID>` order names moved into `engine/orderfile.cpp`).
- Ported (C# file cited per function; `native/engine/units.cpp` + hooks in simworld/activity/
  aircraft/harvest/economy/creeps/hpf/actormap): BuildableTerrainLayer HitTile/RemoveTile +
  DamagesConcreteWarhead; GivesExperience, GainsExperience (rank modifiers: Damage/Firepower/Speed/
  ReloadDelay/InaccuracyMultiplier read per level from PackBuilder probe actors);
  GrantConditionOnDamageState (+SpeedMultiplier); ChangesHealth; SpawnActorOnDeath of killed units
  (truth table over harvester-empty / cruising, draw position in the INotifyKilled order), Husk,
  Drag, DragAndCrush, GrantRandomCondition; conditional FireProjectilesOnDeath/FireWarheadsOnDeath;
  ScalePowerWithHealth on damage (was missing); Crushable + Locomotor.Crushes per locomotor (one
  blocking World per locomotor), Mobile.FinishedMoving/EnteringCell crush, HPF ActorIsBlocking for
  crushables, Immobile.OccupiesSpace (the bloom is in the ActorMap); Target.RequiresForceFire;
  DockExts.ClosestDock occupancy customCost (HPF multi-source FindPath gained `custom`);
  Aircraft.FindLandingLocation search, Land's fly-on / holding pattern (FlyIdle with IdleSpeed /
  IdleTurnSpeed, NotifyBlocker); Move.PopPath NotifyBlocker, Mobile.OnNotifyBlockingMove, Nudge,
  GetAdjacentCell, CellIsEvacuating, influence removal around the repath; D2kBuilding damage via
  Health (kills); AttackMoveActivity's condition -> ignore-creeps (campaign-rules makes the
  campaign bot "bot-owned"); ReleaseUnit's cargo footprint for RevealsShroud (was missing).
- Found beyond the task's list (were silent divergences): veterancy, units nudging each other,
  ScalePowerWithHealth on damage, the released harvester's reveal footprint. Trikes have no
  ChangesHealth (the list was wrong): harvester, carryall, elite ranks and husks have.
- Pack format: new `units` UNT1 (D2kUnits.cs header documents it), `combat` CMB3 -> CMB4, `script`
  SCR1 -> SCR2; old packs are refused. Templates gained `harvester.husk` (D2kEconomy.AddHusks; also
  its images). Regenerate: `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-01a
  ~/d2k-content/base OUT/mission.pack OUT/mission.render mission ~/d2k-support` (and atreides-01b
  into OUT/01b/). `~/d2k-out` was NOT regenerated: the game needs both packs rebuilt.
- Harness / compare (additive): trace lines `C <x> <y> <concrete strength>` and `E <id> <exp>
  <level>`; order names `#<ActorID>`.
- Fixtures (WITH Lua): orders-01a-veteran 3000, -husk 3500, -crush 3800, -tworef 7000, -carryall 3600,
  orders-01b-rest 4500 (01b pack): gate 30. Gates 27/28/29 still identical.
- Remaining reachable: a carryall killed while landed (~25 ticks per delivery, 20000 HP: aborts;
  aircraft husks / FallsToEarth not ported); SpreadDamage victims in actor order instead of ActorMap
  bin order (draw order when one impact damages two idle units); FindPathToTargetCells from an
  inaccessible source returns no path; Harvester unblock NearestMoveableCell(1,5) approximated by
  (1,10). Exercised but not decisive in a fixture: ClosestDock occupancy, the attack-move
  ignore-creeps (no Harkonnen hunter met a worm), infantry crushing (only one bloom per game).
- Outside the repo: only `scratchpad/rest-agent/` (packs, traces, edit scripts). `bin/` outputs.
- Merged the rest agent (session 34, gate 30). Board parity (ora35 = 212dd85608): veteran 3000,
  husk 3500, crush 3800, tworef 7000, carryall 3600, 01b-rest 4500 ticks identical to C#.
  Gates 27-30: C# baseline PASS / Linux parity PASS / WarpOS parity PASS.

## Session 35 — 2026-12-01 (worktree agent; Atreides 02a / 02b, strict parity; ActorMap bin order)
- Worktree branch reset to `amiga` (632c55ee62) before any work.
- Part A1 (ported): ActorMap position bins (`engine/spatial.cpp`: AddPosition / RemovePosition /
  UpdatePosition collected per tick and applied in the world actor's first ITick, removals then
  additions in first-insertion order, stale entries kept; ActorsInBox / FindActorsInCircle) and the
  per-player FrozenActorLayer partitions (SpatiallyPartitioned with .NET Dictionary slot reuse, InBox
  dedupe). SpreadDamage, AutoTarget.ChooseTarget (actors, then frozen actors), Sandworm.RescanForTargets,
  Bullet.AnyValidTargetsInRadius, LevelUpCrateAction and Lua Map.ActorsInCircle use them. The 02a fixtures
  hit hundreds of multi-victim impacts out of actor order, all identical; forcing actor order back still
  matched (no fixture where the order is observable was found: it shows only through SharedRandom
  draws in kill handlers).
- Part A2 (NOT ported, analysed): the delivering carryall (`carryall.reinforce`, MinAirborneAltitude 1)
  lands at z 128 = airborne: only `Air` targetable, no ground weapon or warhead can hit it. The script's
  `carryall.reinforce` lands at z 0 (Ground, Vehicle) for ~35 ticks with 20000 HP: 24 units did 8000,
  39 trikes 9000 in C#-identical runs. The death path (carryall.huskVTOL, FallsToEarth, ExplosionAircraft,
  Cargo.Killed killing the passengers) stays a SimAbort.
- Part B: 02a / 02b run identically with Lua. Ported (C# file per function in the code): ECO2 (every
  ClassicProductionQueue per player, Exit, RallyPoint, PrimaryBuilding, RepairableBuilding, Cargo),
  `engine/production.cpp` (ClassicProductionQueue.BuildUnit, Production.Produce / SelectExit with the
  lazy Shuffle / CanUseExit / DoProduction, LeaveProductionActivity, ReturnToCellActivity, Drag with a
  facing, ActorMap.FreeSubCell, PrimaryBuilding, RallyPoint, RepairableBuilding.Tick / RepairBuilding,
  Cargo.Load / Unload / CanUnload / CurrentAdjacentCells, UnloadCargo, crates: Crate.OnCrush with every
  CrateAction's shares and GiveCash / Explode / LevelUp / GiveUnit), Actor.CurrentActivity skipping done
  activities after a cancel (found by 02b: an OnIdle Hunt canceled by AutoTarget), the owner's AutoTarget
  for every runtime actor (found by 02a: bot-produced units), Lua (mission.cpp): Trigger.OnDamaged /
  OnKilled / OnProduction / OnAnyProduction / OnAllKilled / OnAllKilledOrCaptured / ClearAll, player.Build
  (ClassicProductionQueueProperties) / IsBot / IsAlliedWith / GetGroundAttackers / Cash =, actor
  CenterPosition / IsIdle / Stop / CallFunc (CallLuaFunc) / Wait / Move / AttackMove / Kill / Health /
  MaxHealth / StartBuildingRepairs, Map.ActorsInCircle / TerrainType, CPos.New / WPos.New / WDist,
  Camera.Position (recorded for the UI), Utils.Shuffle, Reinforcements.ReinforceWithTransport (aircraft
  transports). Shroud v4: the outpost's RevealsShroud pair switched by "disabled" (low power).
- Harness (additive): Camera.Position gets a bare Viewport (HeadlessWorld); GiveCashCrateAction
  UseCashTick off (its FloatingText needs fonts; after the cash change); orders `PrimaryProducer` and (via
  the cell branch) `SetRallyPoint` / `AttackMove`. Native `orderfile.cpp`: SetRallyPoint, PrimaryProducer,
  AttackMove.
- Pack format: `economy` ECO2, `combat` CMB5, `script` SCR3, `shroud` v4; terrain maps up to 4096 tiles
  (02a has 348; `render.cpp` cells are u16; 02a terrain render identical to C#); RGBA map-actor art
  (crates, harvester.debris) gets nearest-colour images. Old packs are refused. Regenerate:
  `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-<01a|01b|02a|02b> ~/d2k-content/base
  OUT[/01b|/02a|/02b]/mission.pack OUT[...]/mission.render mission ~/d2k-support` (needs mission.palette{,.map}).
  `~/d2k-out` was NOT regenerated: the game needs all four packs rebuilt.
- Fixtures (WITH Lua): orders-02a-prod (20000: production, rally points, primary, refinery, light
  factory, three waves survived), -win (12500: Atreides win 11361), -lose (13000: no orders, lost 12529),
  -crate (3000: crate pickup, GiveCash); orders-02b-prod (20000), -win (11500: win 10789), -lose (13000:
  lost 12522). Gate 31 (7 runs).
- Outside the repo: only `scratchpad/m02-agent/` (packs, traces, generators gen.py / terrain.py, edit
  scripts). `bin/` build outputs (gitignored). No processes left running.
- Merged the 02a/02b agent (session 35, gate 31: ActorMap bin order for every spatial query, all
  production queues, transports, crates, rally/primary). Not ported (analysed): a carryall killed
  while landed (the death path aircraft husk / FallsToEarth; no fixture could kill one in its ~35
  landed ticks with 20000 HP). Game: every production tab, building selection + rally points,
  UnitReady/Training speech, Camera.Position, radar minimap (outpost with power).
- Board parity (ora36 = 43bd70b74d): gate 31's 7 runs (02a prod 20000, win 12500, lose 13000,
  crate 3000; 02b prod 20000, win 11500, lose 13000) identical to C#. Board game 02a with the
  production replay: work ~10.7 ms, present 3-5 ms, late frames <1 per 250, late sim 0.
- Disk: / was at 99%; removed finished agents' scratch dirs and old traces (~1 GB). Traces are now
  gzipped / deleted right after comparison.


## Session 36 — 2026-12-01 (worktree agent; Atreides 03a / 03b, strict parity)
- Worktree branch reset to `amiga` (43bd70b74d) before any work.
- Ported (C# file per function in the code): FreeActorWithDelivery.TraitEnabled of a MAP refinery (runs in
  the constructor during the map load: carrier ActorID+1, cargo +2, carrier added at the first tick's frame
  end; PackBuilder D2kEconomy.LoadDeliveries, the records keep their ActorID places, native
  SimWorld::Load + DoDelivery(refinery, edge, carrier, cargo)); Production.Produce without an exit for
  producees without IOccupySpace (upgrade.*; Exits(productionType null)); ProductionProperties.Produce
  (ScriptProduceActivity "WaitFor"); PlayerProperties.HasPrerequisites (TechTree); TriggerGlobal.OnBuildingPlaced
  (PlaceBuilding's INotifyBuildingPlaced); Armament.FireBarrel with a Bullet projectile (Bazooka, Rocket:
  MakeBullet with InaccuracyModifiers, the impact with the DamageModifiers); StoresPlayerResources.Killed
  (TakeResources(Stored)); Crate occupied cell / AddToMaps for runtime crates (carryall.debris'
  SpawnActorOnDeath); AffectsShroud.Tick's first update (cachedRange starts at WDist.Zero: a unit that
  starts moving before its first trait tick reveals its two-cell footprint).
- Found beyond the task's list: the AffectsShroud first tick (shroud diff at tick 4 of 03a), StoresPlayerResources
  losing stored spice when a silo dies, runtime crates missing from the ActorMap. Not needed: no Missile
  projectile is reachable (TowerMissile only on turrets not buildable here).
- Pack format: `world` WLD1 -> WLD2 (u8 IsInWorld per actor), `economy` ECO2 -> ECO3 (u8 no-IOccupySpace per
  actor record; load deliveries at the end), `script` flag 512 (ProductionProperties); old packs are refused.
  PackBuilder also accepts template actors without IOccupySpace (D2kCombat) and WithWallSpriteBody (cosmetic).
  Regenerate every pack: `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-<01a|01b|02a|02b|03a|03b>
  ~/d2k-content/base OUT[/01b|/02a|/02b|/03a|/03b]/mission.pack OUT[...]/mission.render mission ~/d2k-support`
  (needs mission.palette{,.map}). `~/d2k-out` was NOT regenerated: the game needs all six packs rebuilt.
- UI: SimWorld::HasPosition(a) -- false for upgrade actors (in the world, no position: do not draw them).
- Debug aids (additive): harness WORLDHARNESS_CELLS=1 writes "V" (visible cells) and "VS" (shroud sources)
  lines, the native writes "V" lines too (not on WarpOS); `--simworld` logs SimAbort reasons to $SIMWORLD_LOG.
- Fixtures (WITH Lua; build orders generated, PlaceBuilding repeated every 100 ticks): orders-03a-prod 20000
  (lost 18191), -win 7500 (won 7276), -lose 13800 (no orders, lost 13481), -debris 5000; orders-03b-prod 20000
  (won 16915), -win 6500 (won 6216), -lose 16500 (lost 16206). Gate 32 (7 runs).
- Not ported, Lua error when reached: player.GrantCondition (difficulty above easy: BaseBuilderBotModule),
  03b HarvesterDebris.Deploy (Transforms -> sandworm.script).
- Outside the repo: only `scratchpad/m03-agent/` (packs kept; traces / tools deleted). `bin/` build outputs.
  No processes left running.


## Session 37 — 2026-12-01 (worktree agent; Atreides 03a / 03b above easy; 04 / 05 analysed only)
- Worktree branch reset to `amiga` (fc6218d207), later fast-forwarded to 60559b4243 (gate 20 / CSHARP fix).
- Found: the harness never activated the map's bots (its client was not IsAdmin, so Game.IsHost was false and
  Player never called ModularBot.Activate). Now IsAdmin = true (HeadlessWorld), as in the real single-player
  game; with every bot module disabled (easy) nothing simulated changes (gates 27-32 identical).
- Bot randomness: the bot modules use World.LocalRandom, seeded from Environment.TickCount and shared with
  cosmetic code (sound variants, explosions, smoke). Harness BotTickSwap (DispatchProxy around each
  IBotTick module of an active ModularBot) swaps World.LocalRandom for a MersenneTwister(0) while a module
  ticks, and redoes a newly enabled module's TraitEnabled with it. Native: SimWorld::botRandom_ (same rule).
  Found by the trace: ResourceMapBotModule is no ConditionalTrait -- it ticks (and draws once) for every bot
  whatever its RequiresCondition; BaseBuilderBotModule then sees it as its ResourceMapModule.
- Ported (C# file per function in engine/bot.cpp): ModularBot.Tick (modules, then ceil(n/5) orders per tick;
  World.IssueOrder: an order issued during the tick that made WorldTick k runs at OrderTick(k), before the
  order file's orders of the same issue tick -- OrderFile::Apply now applies per issue tick),
  BaseBuilderBotModule (TraitEnabled, BotTick: rally points with LocomotorsForProducibles /
  IsRallyPointValid / ChooseRallyLocationNear, the best resource conyard, builder rotation,
  BuildingsBeingProduced), BaseBuilderQueueManager (Tick, TickQueue, ChooseBuildingToBuild with
  GetProducibleBuilding / lazy Shuffle of BuildingFractions, ChooseBuildLocation / FindPos for buildings and
  refineries), ActorIndex (.NET HashSet slot order), ProductionQueue CancelProduction,
  PlayerConditionProperties.GrantCondition, D2kBuilding.ConcretePrerequisites per owner, UnloadCargo's
  NotifyBlocker(BlockedExitCells) + Wait(10) (found by 03a hard: a carryall wave with every exit blocked),
  TransformProperties.Deploy / Transforms.DeployTransform / Activities/Transform.cs (Turn child, frame end
  Dispose + CreateActor with HealthInit), WithMakeAnimation's condition pausing Mobile (Move.Tick waits),
  World.Tick's effect pass in World.Add order (seq stamps on script effects, Bullets / FireProjectilesEffect,
  InstantHits, RevealShroudEffects; no fixture found where the old order was observable).
- Not ported (abort, logged): a bot placing a defense (03b lists DefenseTypes, never reached), plugs /
  building variants, a Transform that must turn a non-mobile actor. PackBuilder refuses naval production,
  refinery selling, BuildingDelays, Transforms into buildings / with make animations.
- Pack format: `economy` ECO3 -> ECO4 (D2kBuilding ConcretePrerequisites; Transforms; make animation pausing
  Mobile), new `bot` BOT1 (D2kBot.cs: bot players, ResourceMapBotModule interval, conditional
  BaseBuilderBotModules, building power sums). Every pack must be rebuilt:
  `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-<01a|01b|02a|02b|03a|03b> ~/d2k-content/base
  OUT[/01b|/02a|/02b|/03a|/03b]/mission.pack OUT[...]/mission.render mission ~/d2k-support` (needs
  mission.palette{,.map}). `~/d2k-out` was NOT regenerated.
- Fixtures (WITH Lua): orders-03a-normal 14000 (rally points; the Atreides attack-move at 9000 and lose
  their army), orders-03a-hard 16000 (Ordos win), orders-03b-normal 20000 (the bot builds light factories
  with auto concrete; Ordos win), orders-03b-debris 9000 (debris -> sandworm.script at 675). Gate 33 (4 runs).
- Debug aids: WORLDHARNESS_BOTLOG=1 (harness: the bot's queued orders and its stream's draw count),
  SIMWORLD_LOG now also gets "bot: tick ... order ..." lines and is flushed at exit.
- Atreides 04 / 05 (Part B): not started. PackBuilder stops at combat_tank_a (IOverrideAutoTarget: AttackFollow /
  AttackTurreted / Turreted) on 04 and at carryall (a player-owned Carryall with two RevealsShroud) on 05.
  Lua APIs the scripts use and the native world lacks: 04 Actor.Create, actor.Guard,
  Trigger.OnEnteredProximityTrigger / OnExitedProximityTrigger / RemoveProximityTrigger; 05 also
  DateTime.FormatTime (UI), HSLColor.FromHex, Trigger.OnCapture / OnEnteredFootprint / RemoveFootprintTrigger,
  actor.Sell. Systems: AttackFollow + Turreted (~850 C# lines), LineBuild + wall connections, sietch
  Production, frigate debris, Captures / Capturable / CaptureActor, RepairsUnits + Resupply,
  BulkProductionQueue + ProductionStarport, AutoCarryall.
- Outside the repo: only `scratchpad/m04-agent/` (packs kept; traces, logs and scripts deleted). `bin/` build
  outputs. No processes left running.

## Session 38 (main session) — merge of session 37, board parity of gates 32/33, PC out-of-memory hangs

- Merged session 37 (03a/03b difficulties, debris transform; gate 33). `bin/OpenRA.WorldHarness.dll` in the
  main tree was stale (it did not know `lobby` lines and aborted); rebuilt with
  `dotnet build -c Release native/tests/world/csharp/WorldHarness.csproj`. After merging an agent's harness
  changes, rebuild the harness in the main tree before running the gates.
- Game: the mission browser's difficulty is now passed to the world (`SetLobbyOption("difficulty", ...)`);
  before, every mission played on easy. (`--replay` still ignores a `lobby` line in the order file.)
- compare_world.py: fails on an empty or short trace (a crashed C# harness used to give "0 ticks identical"
  and pass), and streams both traces tick by tick. The old version held both traces in dicts, about 17x the
  trace size (470 MB for a 27 MB trace, ~2 GB for 20000 ticks); together with an agent's dotnet runs and
  `make -j8` this ran the 7.7 GB PC out of memory twice ("Under memory pressure" in the journal, then a
  hang; /tmp was wiped by the reboot). Now 11 MB. Rule: one heavy process at a time on this PC; keep
  traces that must survive a reboot outside /tmp (gzipped; compare_world reads .gz).
- WarpOS parity, gates 32 and 33 (11 runs: 03a prod/win/lose/debris/normal/hard, 03b
  prod/win/lose/normal/debris): all identical to OpenRA on the A4000, build 397bd9a597. Runs from `RAM:b`
  via an Execute script on the TF Pi share; traces copied to `PI0:openra/tr/` and fetched with scp. A 20000-tick
  trace is ~110 MB; the copy to PI0: takes minutes (do not mistake it for a hang).
- Outside the repo: `~/d2k-traces/` (empty, for reference traces), on the Pi share `openra/run32*`,
  `openra/p3a`, `openra/p3b`, `openra/orders-03*.txt`, `openra/oraN` (delete with `rm` on a314.local).

## Session 38 — 2026-12-01 (worktree agent; Atreides 04, strict parity)
- Worktree branch reset to `amiga` (2544e2845f); merged `amiga` twice (397bd9a597, 4c5441ce7d: streaming compare_world).
  Two PC hangs (out of memory) wiped /tmp; scratch moved to `~/d2k-agent04/`.
- Ported (C# file per function in the code): AttackFollow.cs (Tick, CanAimAtTarget, Requested / Opportunity target,
  IOverrideAutoTarget in AutoTarget.ScanForTarget / Damaged, GetAttackActivity's force HACK, OnResolveAttackOrder, the
  nested AttackActivity with RangeMargin), AttackTurreted.CanAttack, Turreted.cs (Tick / realign, FaceTarget,
  MoveTurret, WorldOrientation quantized by WithSpriteTurret's facings, Position), Armament: several per actor
  (AttackBase / Attack.cs / AutoTarget.ChooseTarget / HasAnyValidWeapons / FireWarheadsOnDeath over all of them),
  Recoil; BlocksProjectiles.AnyBlockingActorsBetween + WorldExtensions.FindActorsOnLine (Bullet.Blockable); PlaceBuilding
  "LineBuild" + BuildingUtils.GetLineBuildCells + IsCellBuildable; WithWallSpriteBody's mask (UI); Guard.GuardTarget +
  Follow.cs; ActorMap proximity triggers (bins mark them dirty; removed triggers stay in the dictionary) +
  TriggerGlobal On{Entered,Exited}ProximityTrigger / RemoveProximityTrigger; ActorGlobal.Create (Owner, Location;
  the type lowercased); Beacon.New (no-op), WVec.New, WPos + WVec, Player.Color (UI only).
- Found by the traces: Harvester.Created queues FindAndDeliverResources before LeaveProduction (a produced harvester);
  TraitContainer.ApplyToAllTimed iterates a span taken at the start of the trait phase, so actors created by the
  world actor's ITicks (proximity callbacks, LuaScript) or traits tick only from the next tick (SimWorld::Tick
  `tickable`); a spice bloom killed by damage bursts like a ripe one (SpiceBloom.Killed); map spice blooms carry
  their constructor's growTicks (ECO5).
- Harness (additive): "U <id> <turret local yaw>" trace lines; log channel "sound" (missing KILLGUY*.AUD crashed the
  harness); PlaceBuilding of a LineBuild type issues "LineBuild" (PlaceBuildingOrderGenerator). compare_world: 'U'.
- PackBuilder: voice clips missing from the content are left out; Reservable tick (no reservations without a Repair
  order); repair_pad and mcv not exported (ECO5 list; StartProduction of one aborts); spicebloom from a spawn point
  that is not on the map; Actor.Create literals become templates.
- Pack format: combat CMB5 -> CMB6 (attack kind 3 AttackTurreted, armaments: turret kind, recoil, Turreted record;
  Bullet.Blockable; LargestBlockingActorRadius; per actor BlocksProjectiles, HitShape outer radius, Guard, Guardable
  range), economy ECO4 -> ECO5 (bloom state, LineBuild / LineBuildNode / wall connector, unexported types), units UNT1
  -> UNT2 (SpawnActorOnDeath offset). Every pack must be rebuilt: `dotnet bin/OpenRA.PackBuilder.dll d2kmap
  mods/d2k/maps/atreides-<map> ~/d2k-content/base OUT[/<map>]/mission.pack OUT[...]/mission.render mission ~/d2k-support`.
  `~/d2k-out` was NOT regenerated.
- Fixtures (WITH Lua): orders-04-prod 20000 (base, walls via LineBuild, all three factories, attack at 12000; lost
  16158, sietch dies 19092 -> invisibleBlocker), -lose 16000 (lost 15713), -normal 16000, -hard 9500 (lost 8818).
  Gate 34. Final `run_host_tests.sh --csharp` (D2K_OUT=~/d2k-agent04/out): C# baseline PASS (509/0/2), gates 1-34 PASS
  (Linux parity); WarpOS parity NOT RUN.
- Not done: an 04 win fixture (scripted attacks never beat the Harkonnen and their waves); runtime turrets with their
  make animation (abort), Turreted / AttackFollow stance changes and owner changes (not reachable), repair pad and MCV.
  05 still needs carryall (player-owned, two RevealsShroud), Captures, RepairsUnits / Resupply, starport, footprint
  triggers, actor.Sell, DateTime.FormatTime, HSLColor.
- Outside the repo: `~/d2k-agent04/` (rebuilt packs in `out/` for gates 27-34, scripts run.sh / probe.sh / packs.sh /
  genprod.py, gate.log; traces deleted). Remove with `rm -rf ~/d2k-agent04`. `bin/` build outputs. No processes left running.

## Session 38 (main session, continued) — merge of the 04 agent, turrets / walls in the game, 04 on the board

- Merged the Atreides 04 agent (b590cad77c); `run_host_tests.sh --csharp` alone: gates 1-34 PASS, C# baseline
  509/0/2.
- Game: a replay's `lobby` lines override the browser's difficulty. Replayed orders-03a-hard through the game
  on Linux (SDL dummy drivers): bot orders, the Lose speech at ~tick 10400 (Ordos win, as in OpenRA), 0 late
  sim ticks, work ~1 ms per frame.
- PackBuilder D2kImages: `WithWallSpriteBody` images store the 16 frames (index = connection mask) instead of
  facings; `WithSpriteTurret` actors get "img.<image>^turret" and a typeimg entry "<type>^turret". The game
  draws walls by `SimWorld::WallConnections` and turrets by `TurretFacing` over the body. Turreted.Offset is
  ignored (shortcut; 0 for the 04 tanks). Walls not yet seen in a screenshot.
- Game data folder for Linux runs: `~/d2k-game/` (symlinks atreides-XX.pack/.render -> ~/d2k-out/XX/mission.*,
  ui.pack). Run: `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./openra_native --data ~/d2k-game/ --mission
  atreides-04 [--replay ORDERS] [--shot N FILE]`.
- WarpOS parity gate 34 (04 prod / lose / normal / hard): identical on the A4000. The 04-prod board trace is
  340 MB (turret lines): it fits the board's 395 MB fast RAM with 15 MB to spare; longer fixtures would need
  the trace split or written to PI0: directly.
- Board game run, mission 04 (`--mission atreides-04 --replay orders-04-prod.txt`, build aeb83945aa, CA0106
  16 bit sound): 13172 frames, 42 late, 0 late sim ticks; per frame work ~13 ms, present 2-3.5 ms, input
  1.4-3.8 ms; wait sometimes 0 (frame budget nearly used). Isolated ~85 ms frames: each carryall drop rebuilt
  both hierarchical path finders twice (landing and take-off; also building add / remove), ~4.6 ms per
  rebuild on Linux. Found by per-tick and per-phase timing in `--simworld` (temporary, not committed;
  `perf` is not allowed on this PC: perf_event_paranoid 4).
- d1de14a06f: the BlockedByActor.None finder is rebuilt only when cell costs changed (it ignores actors).
  Native traces of all 37 gate fixtures byte-identical before / after (A/B script: run old and new
  binaries, `cmp` the traces). 04-prod 20000 ticks: 12.4 s -> 11.4 s on Linux. The Immovable finder still
  rebuilds fully: porting OpenRA's RebuildDirtyGrids is handed to a worktree agent.
## Session 39 — 2026-12-01 (worktree agent; Atreides 04 win, Atreides 05, strict parity)
- Worktree branch fast-forwarded to `amiga` (aeb83945aa) before any work. Scratch: `~/d2k-agent05/`.
- 04 win (`orders-04-win.txt`, gate 34 now 5 runs): generated by a controller (`~/d2k-agent05/gen04c.py`) that steps
  the native world (fast, 12 MB) and issues orders from its state: the production fixture's base, light infantry /
  trikes / combat tanks; from 7000 the army attack-moves to one Harkonnen building after another (gun turret 105,
  barracks, heavy factory, refinery, ...) and Attacks it within 5 cells; from 10000 every unit attacks directly (the
  Harkonnen repair their buildings faster than a few attackers damage them); wind traps rebuilt. All Harkonnen buildings
  dead by ~13200, OnAllKilledOrCaptured -> IdleHunt, Atreides win 15244. Then compared with OpenRA (identical 15500).
  Found by it: husks were exported with static targetable positions (SpreadDamage used the spawn position while Drag
  moved the husk; PackBuilder D2kCombat: husks target CenterPosition); SpawnActorOnDeath of Crate / Immobile actors
  (frigate.debris' crates and debris) ignore CenterPositionInit: they sit at their cell's centre.
- 05 ported (C# file per function in the code; `engine/carryall.cpp`, hooks in harvest/aircraft/simworld/spatial/
  actormap/mission): AutoCarryall (OnBecomingIdle after Aircraft's, RequestTransportNotify, AutoReserveCarryable,
  FindCarryableForTransport, FerryUnit), Carryall (Tick, Reserve / Unreserve / Attach / Detach), AutoCarryable / Carryable
  (RequestTransport, MovementCancelled, AutoReserve, LockForPickup; CarriedCondition / LockedCondition "notmobile" pause
  Mobile, and Mobile.TraitPaused refreshes the locomotor cell cache at once -- found by a trike's Move waiting one tick
  too long), CarryableHarvester hooks (HarvestResource / MoveToDock), PickupUnit + AttachUnit (World.Remove without death:
  activities and dock reservations kept), Land on an actor with offset + facing, Fly to an actor, Aircraft.OnBecomingIdle,
  AssociateWithAirfieldActivity of a map aircraft, CanLand with a docking actor, Turn of an aircraft; the carryall's
  RevealsShroud pair (one source with the larger enabled range: same visibility); Building.TransitOnlyCells ('+', the
  repair pad: Locomotor IsBlockedBy / UpdateCellBlocking, Mobile.CanStayInCell, HPF ActorCellIsBlocking; a unit idle on
  one aborts); ActorMap cell triggers (Trigger.OnEnteredFootprint / RemoveFootprintTrigger, ids shared with the proximity
  triggers); the frigate (Fly's non-sliding turn circle, CanHover's cancel climb; a disposing aircraft's idle queues
  nothing); a script transport without a next cell faces InitialFacing; Lua CVec.New + CPos+CVec, Utils.FormatTime,
  HSLColor.FromHex (presentation only), Trigger.OnCapture (registered; can never fire). A fatal Lua error, a Lua
  Build / Produce / ReinforceWithTransport / actor of an unexported type, and actor.Sell now SimAbort.
- PackBuilder: shroud v4 -> v5 (variant 2: the carryall's !airborne / !cruising pair); economy ECO5 -> ECO6 (aircraft:
  CanHover, IdleBehavior, TakeOffOnCreation, carrier kind, BeforeLoadDelay, DropRange; AutoCarryable MinDistance with
  the notmobile conditions asserted; Cargo transports without Carryall (frigate) allowed; aircraft InitialFacing 0
  asserted); queue reachability needs a producer and honours ProvidesPrerequisite.Factions (05's Creeps / Smugglers no
  longer "reach" Ordos units); Unexported += missile_tank, high_tech_factory, research_centre; script literals of an
  unexported type (05's contraband mcv) are left out; ProductionBulkAirdrop (starport) exported without production;
  ParaDrop tick allowed; template turrets paused by build-incomplete allowed (runtime turrets still abort); transit-only
  footprints allowed. Every pack must be rebuilt: `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-<map>
  ~/d2k-content/base OUT[/<map>]/mission.pack OUT[...]/mission.render mission ~/d2k-support` (`~/d2k-agent05/packs.sh`).
  `~/d2k-out` was NOT regenerated.
- Fixtures (WITH Lua): orders-05-prod 20000 (barracks + light factory production, rally points; lost 14236; the frigate
  lands at 15000), -lose 8500 (no orders, lost 8177), -normal 20000, -hard 20000 (lobby difficulty). Gate 35.
- Not ported for 05 (abort or never reachable without them): Captures / CaptureManager / CaptureActor + ChangeOwner (the
  primary objective "capture the barracks": no 05 win fixture), RepairsUnits / Resupply (no Repair order), BulkProductionQueue
  / ProductionStarport, actor.Sell, actor.Patrol (SendPatrol: not reached by these fixtures; 06a / 06b set PatrolPoints).
- SimWorld API (simworld.h): CargoOf(carrier), CarrierOf(actor); the header lists the orders the game must not offer.
- Outside the repo: `~/d2k-agent05/` (rebuilt packs in `out/` for gates 15-35, scripts packs.sh / runn.sh / ana.py /
  cmp.sh / gen04.py / gen04c.py, gate.log; traces in `tr/` deleted). Remove with `rm -rf ~/d2k-agent05`. `bin/` outputs.
- Final `D2K_OUT=~/d2k-agent05/out native/tests/run_host_tests.sh --csharp` (build 68d81bc812): C# NUnit baseline PASS
  (509/0/2), gates 1-35 PASS incl. gate 3 (WarpOS build) -- Linux parity; WarpOS parity NOT RUN (gate 34's win run, gate 35).
- 06a / 06b (PackBuilder probe only): stop at siege_tank (AttackFrontal settings) and large_gun_turret (AttackTurreted
  settings); their AI scripts set PatrolPoints (campaign.lua SendPatrol -> actor.Patrol, not ported).

## Session 39 (worktree agent) — HierarchicalPathFinder incremental update (RebuildDirtyGrids)

- Ported OpenRA's incremental HPF update (`OpenRA.Mods.Common/Pathfinder/HierarchicalPathFinder.cs`):
  `SetCellBlocking` (RequireBlockingRefreshInCell's set update), `RequireCostRefreshInCell` (reachability
  flip), dirty grid list in insertion order, lazy `RebuildDirtyGrids` at the next FindPath / PathExists in the
  C# places (BuildGrid of the dirty grid, `RebuildCostTable`: drop old nodes, add the grid's edges, recompute
  the 8 neighbours' edges and drop nodes left without edges), then the domains. Edge lists reuse freed slots.
- SimWorld: `RebuildPathFinders` replaced by `BuildPathFinders` (load only) + `PathCellUpdated(cell)` after
  every immovable ActorMap influence change (building / husk / immobile add, RemoveFromWorld, carryall
  landing add / remove) with `CellBlocksPath` (the old blocking rule: not Mobile, crushable rule,
  sharesCell + HasFreeSubCell) evaluated from the ActorMap cell as ActorMap.CellUpdated does. Mobile moves do
  not notify (every immovable blocker holds FullCell, so they cannot change a cell's answer). Cost changes:
  `SetCustomTerrain` notifies both finders; the concrete / spice full rebuilds are gone.
- Behaviour fix as a side effect: a landed aircraft now blocks its cell in the Immovable finder (as in C#;
  the old rebuild only looked at `occupied`, empty for aircraft). All traces unchanged.
- Verification: a temporary self-check (not committed) compared the incremental state after every rebuild
  with a fresh build (grids, local->abstract map, every edge list in order, domain partition): 87 rebuilds
  on orders-04-prod 20000, 0 differences; the 04-prod native trace was byte-identical to d1de14a06f.
- Timing on Linux (temporary per-tick timing, not committed), orders-04-prod `--simworld --lua`: carryall
  landing ticks 128 / 191: 2477 / 2367 us -> 189 / 113 us; ticks over 1.5 ms: 81 -> 10; total user time
  20000 ticks ~11.5 s -> ~10.45 s (two runs each, noisy machine).
- Final `run_host_tests.sh --csharp` (D2K_OUT=~/d2k-out): C# baseline PASS (509/0/2), gates 1-34 PASS incl.
  gate 3 (Linux parity); WarpOS parity NOT RUN. No C# fixture for incremental updates (gate 26's format has no
  world changes); gates 28-34 place / remove buildings and land carryalls against OpenRA.
- Outside the repo: `~/d2k-hpf/` (baseline source export + build, gate.log, timing.py). Remove with
  `rm -rf ~/d2k-hpf`. `bin/` in the worktree (WorldHarness build). No processes left running.
- `run_all_tests.sh` on a second Linux PC (the user's, with the WarpOS cross toolchain), build 49e03fe60b: OpenRA,
  harness, PackBuilder and the eight mission packs built from scratch; 35 PASS, 0 FAIL, 0 NOT RUN (gate 3
  included; C# baseline 509/0/2). The bundle-unpack step was not exercised (data already in place).

## Session 40 — 2026-12-01 (worktree agent; Atreides 05 win + the rest of 05, strict parity)
- Worktree branch reset to `amiga` (027fcf55c7); `amiga` 54a294713e (incremental path finders) merged in before the final run.
  Scratch: `~/d2k-agent06/` (packs in `out/`, `tt/05` = 05 pack used during generation, scripts packs.sh / cmp.sh /
  runn.sh / ana.py / gen05.py / gen05s.py (controllers that step the native world), strategies s1.txt / s2.txt, logs).
- Ported (engine/capture.cpp; C# file cited per function): Captures / CaptureManager / Capturable (CanTarget,
  ValidCapturesWithLowestSabotageThreshold, StartCapture / CancelCapture, currentCaptors + IDisableEnemyAutoTarget in
  AutoTarget.ChooseTarget, BeingCaptured), Activities/CaptureActor.cs + Enter.cs, Move/MoveAdjacentTo.cs (general, actor /
  frozen targets), Move/LocalMoveIntoTarget.cs, Actor.ChangeOwnerSync (World.Remove/Add without disposing, Generation++:
  SimTarget gained `gen`, SimWorld::ActorTarget stamps it, TargetValid checks it; RallyPoint.ResetPath; FrozenUnderFog
  .OnOwnerChanged; D2kBuilding keeps its creation owner's tech tree), INotifyCapture (ScriptTriggers.OnCapture +
  OnCapturedInternal for Trigger.OnAllKilledOrCaptured), the "CaptureActor" order. Sellable.Sell + Activities/Sell.cs
  (refund, SpawnActorsOnSell.Emit with its SharedRandom picks), WithMakeAnimation of runtime buildings (build-incomplete
  while the make animation plays forward on creation / backwards on a sale: Capturable and Sellable off), Lua actor.Sell,
  the "Sell" order. Repairable "Repair" order + Activities/Resupply.cs for ground units (MoveOnto the pad, RepairTick paid in
  cash, AutoCarryable RequestTransport / MovementCancelled, leave by the pad's RallyPoint), RepairsUnits. Lua actor.Patrol
  (CombatProperties.Patrol incl. loop) -- NOT exercised by any fixture (SendPatrol not reached in 05).
- Found by the traces: a MAP aircraft (05's Harkonnen carryall) switched to the landed target types of the wrong combat
  record (templateCombatBase_ + tmpl with tmpl -1) when it descended below MinAirborneAltitude: troopers could not shoot it
  while it landed to ferry a harvester (CombatInfo::landedTargetTypes now).
- Not ported (SimAbort with a log line): capturing husks (TransformOnCapture), refineries / silos / docks / transports
  (StoresPlayerResources, DockHost, Cargo, Carryall), the owner change of an actor with AutoTarget (stance), selling an actor
  with another INotifySold (refinery DockHost, repair pad Reservable), aircraft repair, BulkProductionQueue /
  ProductionStarport purchases (the starport is captured but buys nothing), an mcv's Deploy into a construction yard.
- Pack format: `units` UNT2 -> UNT3 (CaptureManager / Captures / Capturable per record), `economy` ECO6 -> ECO7 (make
  animation kind 2 for buildings, Sellable + SpawnActorsOnSell, RepairsUnits, Repairable); the mcv is exported (Transforms
  into a building -> template 255). Old packs are refused; every pack must be rebuilt:
  `dotnet bin/OpenRA.PackBuilder.dll d2kmap mods/d2k/maps/atreides-<map> ~/d2k-content/base OUT[/<map>]/mission.pack
  OUT[...]/mission.render mission ~/d2k-support` (`~/d2k-agent06/packs.sh`). `~/d2k-out` was NOT regenerated.
- Harness (additive): orders `CaptureActor <target>`, `Repair <target>`, `Sell`; Sellable.ShowTicks off (FloatingText
  needs fonts). Native orderfile.cpp: the same three.
- Fixtures (WITH Lua, easy): orders-05-win 10500 (barracks captured 10371, Atreides win 10446), -starport 9500 (starport
  captured, contraband frigate, Lua Sell of the Smugglers' wind traps), -sell 1200, -repair 1500. Gate 35 now 8 runs.
- 06a / 06b / 07 (PackBuilder probe): 06a stops at siege_tank (AttackFrontal TargetFrozenActors + ForceFireIgnoresActors:
  AutoTarget on frozen actors when not allowed to move, artillery), 06b at large_gun_turret (AttackTurreted PauseOnCondition
  `disabled || build-incomplete`: paused at low power), 07 at missile_tank (AttackFrontal settings). Lua beyond the native
  API: Map.ClosestEdgeCell (06a, 06b, 07), Map.CenterOfCell (07). Their AI scripts use SendPatrol (actor.Patrol, now ported).
- Final checks (procedure change from the user: the full run_host_tests.sh runs on the user's faster machine, not here):
  gate 2 (`make -B -f Makefile.linux`: 0 warnings) PASS, gate 3 (`make -f Makefile.wos`, ET_REL / elf2warpos OK) PASS.
  Fixture comparisons, each one fresh C# harness run + native run + compare_world, packs rebuilt into ~/d2k-agent06/out,
  all identical: orders-05-win 10500, -starport 9500, -sell 1200, -repair 1500, -lose 8500, -prod 20000, -normal 20000,
  -hard 20000; orders-04-prod 20000, -04-win 15500; orders-03a-hard 16000; orders-03b-normal 20000; orders-02a-prod 20000;
  orders-01a-win 4990. C# NUnit baseline: NOT RUN here. WarpOS parity: NOT RUN.
- Outside the repo: `~/d2k-agent06/` (packs, scripts, logs; traces deleted). Remove with `rm -rf ~/d2k-agent06`. `bin/` in
  the worktree (PackBuilder / WorldHarness builds). No processes left running.
- User's fast PC, build 6c5f7dd08c (incremental path finder + 05 merge): 35 PASS, 0 FAIL, 0 NOT RUN.
- Board game run, mission 04 replay (orders-04-prod), build fc476039b3 (incremental path finder): the ~85 ms
  frames at carryall drops are gone; slowest frame 20-36 ms (was 82-89 ms), late frames 6 in ~13750 (3 at
  load; was 42 in 13172), late sim 0; work ~12.5 ms. Between frames ~1000 and ~9750 input rose to 3.5-5.5 ms
  and present to 3-5 ms (wait 0) and then dropped back to 1.4 / 2.0 ms without a sim event: outside load
  on the board suspected (not identified).
- User's fast PC, build 782182d2b6 (05 win merged; gate 35 with 8 runs incl. win / starport / sell / repair):
  35 PASS, 0 FAIL, 0 NOT RUN.

## Session 41 (main session, 2026-12-02): 06a work committed for the fast PC

- Merged the stopped 06a agent branch (`worktree-agent-a8b6a1f16c6312b77`) into `amiga` after removing its temporary
  debug prints (creeps.cpp `// TEMP`, WorldHarness `BUL` dump). Kept the ForceAttack guard (IssueAttackAt aborts on a
  force-fire by a ForceFireIgnoresActors actor -- OpenRA turns it into a ground attack, not ported).
- Gate 36: 06a lose (12000 ticks), normal (9000), hard (6000) -- identical to OpenRA in the agent's runs before its last
  two commits; to be confirmed by the fast PC. 06a prod diverges at tick 12086 (hp of a siege-tank target; open),
  06a win and 06b not started.
- `run_all_tests.sh`: packs 06a too; the bundle unpacks with `tar --skip-old-files` (new palettes are added to an
  existing ~/d2k-out). The bundle was rebuilt with 06a's palette.
- Nothing left running; no changes outside the repo besides ~/openra-amiga-testdata.tar.gz (rebuilt).
- 06a prod (16000 ticks) now identical; added to gate 36 (4 runs). Two fixes:
  * FireProjectilesOnDeath Bullets (Debris*) carry the dead actor's rank InaccuracyMultiplier / FirepowerMultiplier
    (ProjectileArgs.InaccuracyModifiers / DamageModifiers) like the DebrisMissile branch already did -- a rank-1 siege
    tank's debris landed short (first diff tick 12086).
  * Carryall activities: Actor.IsDead includes Disposed, so a cargo swallowed by a sandworm (Dispose, no Kill) cancels
    PickupUnit / AttachUnit / FerryUnit and Carryall.Tick's detach (was: SimAbort "AttachUnit's cargo gone", tick 15181;
    the abort line now names carrier / cargo / state).
  Re-checked 06a lose / normal / hard after both fixes: identical. Older gates not rerun here (fast PC).

## Session 42 (main session, 2026-12-07): 06b at parity (no-order runs), 06a win parked

- `--trace-from T` (simworld) for the order generators (commit 51ffd95b02).
- 06a win: two generator attempts (scratch `~/d2k-agent07/gen06.py` / `gen06w.py`) failed -- the scripted base loses its
  barracks to the Ordos waves around tick 6400 (outpost cancelled), the army is worn down before the Ordos bases fall.
  Parked; needs a stronger build / attack generator.
- 06b hard / normal / easy without orders: 15000 ticks identical to OpenRA after two fixes:
  * RevealsShroud@lowpower at load: GrantConditionOnPowerState.Created of a map actor sees only the power of the actors
    added before it (PowerManager.UpdateActor skips actors not in the world), so an early outpost starts "disabled"
    (4c0 reveal); its 11c0 source only comes in its first Tick, after Shroud.Tick resolved the cells. The map
    actors' initial shroud sources moved from LoadShroud to LoadEconomy (`ShroudAddMapActors`), after the per-actor
    power prefix sets `altActive`.
  * Carryall release (`ReleaseCargo`): Mobile.SetPosition -> SetLocation clears IsBlocking; native kept the flag of a
    harvester notified as a blocker before its pickup, so its MoveCooldownHelper resumed at once instead of waiting.
- Gate 36 gets 06b hard (6000, lost at 4586), normal (13500, lost at 13054), easy (9000), prod (12000, base +
  units; 06a lose / normal / hard / prod rechecked identical after the shroud change); run_all_tests packs 06b
  (its palette is already in the bundle). Older gates not rerun here (fast PC).

## Session 43 (main session, 2026-12-07): Atreides 07 at parity

- 06b prod (12000 ticks) added to gate 36 and pushed (2157da3e66).
- Atreides 07 pack: PackBuilder exports the SonicBlast projectile (weapon `Sound`, projectile code 4: speeds, DamageInterval,
  MinDistance, Width, inaccuracy, Blockable, Falloff/Range steps); the devastator's `overload` / `meltdown` conditions are
  treated as never granted (GrantConditionOnDeploy@REACTOR not ported, no deploy order reaches it: `D2kUnits.Unconditional`,
  TruthTable, KillsSelf@MELTDOWN skipped, its IDelayCarryallPickup accepted).
- Native: SonicBlast effect (kind 3, `MakeSonicBlast` / `TickSonicBlast` in creeps.cpp, the inaccuracy shared with Bullet
  as `ProjectileInaccuracy`); `Map.CenterOfCell`; pack entry names up to 63 bytes (`voice.combat_tank_h.HarkonnenSmall`;
  +32 bytes per directory entry, ~55 KB for 07's 1720 entries). SonicBlast is not exercised by a fixture yet (07's
  Atreides cannot reach a research centre in the fixtures).
- 07 easy / normal / hard without orders (15000 ticks) and an attack fixture (12000) identical to OpenRA; gate 37 (4 runs).
  06a hard / prod and 06b prod / normal rechecked identical; 06a / 06b packs byte-identical with the new PackBuilder.
- run_all_tests: packs 07; a map without its own palette gets a copy of the 01a palette (all per-map palettes are
  copies of it), so the bundle needs no rebuild for new missions.

## Session 43 (cont.): Atreides 08 without orders at parity

- Pack: stealth_raider and saboteur unexported (Cloak not ported; 08's script creates saboteurs only once Atreides owns
  sellable buildings -- not reached without orders, Actor.Create of the unexported type aborts); ChangeOwner /
  GrantExternalCondition warheads exported (the deviator; native aborts on their impact: not ported, not reached).
- Native: ChangeOwnerSync for AutoTarget units (stance + priorities from the type's template for the new owner;
  AttackFollow targets reset), the Lua Owner setter (frame end ChangeOwner), Player.GetActors, Actor.Attack,
  HasProperty("Sell"/"Attack"), Utils.Concat. SpreadDamage's circle HitShape distance uses the vertical offsets
  (a SonicBlast flies above the ground). HierarchicalPathFinder: a mobile actor whose Mobile is paused ("notmobile":
  locked for a carryall pickup) is an immovable blocker, re-evaluated on every ActorMap CellUpdated (mobile influence
  add / remove, pause changes) -- found by replaying FindPathToTargetCell in both engines at the diverging tick.
- WorldHarness (additive): an uninitialised SonicBlastRenderer stands in on the world actor (SonicBlast's constructor
  looks it up; the real one needs Game.Renderer).
- 08 easy / normal / hard 15000 ticks identical; gate 38 (3 runs). Rechecked 06a, 06b, 07 cached traces: identical.

## Session 43 (cont.): Atreides 09a / 09b to tick 9900

- Pack formats: SCR4 (+ the Valued cost table: Actor.Cost), BOT2 (+ resources valuable: OpenRA's ResourceMapModule is
  always enabled and values "spice" while the resource type is "Spice", so the bot never places refineries by
  resources -- the base-centre FindPos instead), ECO8 (+ per producer the locomotors of its BulkProductionQueue items:
  the starport; LocomotorsForProducibles for the bot's rally points). Every mission pack must be rebuilt (run_all_tests
  does). PrimaryBuilding on the palace (disabled / no Production) is exported as absent.
- Lua: Player.GetActorsByTypes, Actor.Cost; ActivateNukePower aborts (the Death Hand: NukePower / NukeLaunch / FireCluster
  not ported; fires from tick 10000 in 09a / 09b).
- 09a / 09b easy / normal / hard identical to tick 9900; gate 39 (6 runs). Rechecked 03a hard, 05 hard, 06a prod,
  06b prod, 07 attack, 08 normal: identical.
- The Death Hand ported (CMB8 combat entry): NukePower per actor (launch offset, delays, velocity, detonation
  altitude, trail, camera), NukeLaunch effect (creeps.cpp TickNukeLaunch; the trail's sequence draw), the camera's
  delayed RevealShroudEffect (FT_NUKE_CAMERA), the FireCluster warhead (X cells, then each random x cell picked right
  before its Bullet -- the draws interleave), ShakeScreen / FlashEffect as no-ops. Its SourceActor is the player actor:
  firedBy = -2 - player (SourceOwner), never retaliated against; Lua sees a player-actor stand-in (Owner, Type
  "player"). PackBuilder checks every terrain type's TargetTypes is Ground (FireCluster's terrain target check).
- WorldHarness (additive): ScreenShaker's effects are dropped before each tick (it scrolls the missing viewport).
- 09a / 09b normal identical to tick 12500 (the nuke at 10000 / 11000); gate 39 runs them to 12500. Rechecked 05 hard,
  06a prod, 06b prod, 07 attack, 08 normal, 09a hard: identical.
- Disk: ~/d2k-agent07/tr keeps only a few cached C# traces (each 100-180 MB); the disk was full at one point.

## Session 43 (cont.): the Ordos and Harkonnen campaigns, first batch

- Lua: Trigger.OnAnyKilled / OnKilledOrCaptured (KillGroup mode 1), Actor.Destroy (RemoveSelf), Actor.GrantCondition
  for ExternalConditions read only by render traits (SCR5 list: harkonnen-05's "modified" outpost) and for the
  RevealsShroud-gating one (SHR2: campaign vision_provider "activate", timed tokens expiring at WorldTick + duration).
- PackBuilder: OpenRA's customtiles.r16 (mods/d2k/bits) mapped to PALETTE.BIN indices when the CD has no .R8;
  GrantExternalConditionCrateAction skipped when no actor type accepts its condition (zero shares); thumper unexported.
- compare_world.py: player names with spaces (harkonnen-05 "Ordos Main Base") are learnt from the P lines.
- Identical to OpenRA (no orders): ordos-01a easy 5000 (hard ends with the map script's own Lua error at 3026, as
  in OpenRA), 01b / 02a / 02b / 03a / 03b / 04 / 05 / 06a / 06b hard, 06b easy; harkonnen-01a / 01b / 02a / 02b / 03a /
  05 hard. Gate 40 (17 runs); run_all_tests packs them under their full names.
- Not packed yet: Cloak (fremen, saboteur, stealth raider), starport purchases (BulkProductionQueue +
  ProductionBulkAirdrop: harkonnen-06a / 06b / 08), and what probes show for ordos-07 / harkonnen-03b / 07.
- ordos-07 (vision_provider, Player.UnitsLost: PlayerStatistics.UnitsDead counted in UpdatesPlayerStatistics.Killed,
  script flag 1024; thumper unexported) and harkonnen-03b (crate_script: its zero-share crate action left out -- the
  crate-action count is now written after filtering) identical; gate 40 has 20 runs. Rechecked 05 hard, 09a hard.
- Starport: OpenRA's Lua Build uses only ClassicProductionQueues, so the AI's starport purchases return false (native
  too); the BulkProductionQueue is left out (no native order reaches it). Trigger.OnExitedFootprint.
- The deviator ported (CMB9): ChangeOwnerWarhead (TemporaryOwnerManager: owner back after Duration, activities
  cancelled; original-owner bookkeeping in ChangeOwnerSync), GrantExternalConditionWarhead "unit-captured" (timed
  tokens; the Targetable mask switches while held -- PackBuilder grants the condition to read it).
- Bot: several BaseBuilderBotModules enabled per player (harkonnen-06b's OrdosMain: two conditions) -- per (player,
  module) state, the order queue per player, each module its own ActorIndexes.
- Cloak (CMB10, combat entry): Cloak (InitialDelay, CloakDelay, UncloakOn Attack/Damage/Heal, paused by its damage-state
  condition) and DetectCloaked (range; the outpost's gated by low power) -> CanBeViewedByPlayer. Fremen and the stealth
  raider are exported now (the saboteur stays unexported: Demolition). Pack directory limit 2048 -> 8192 entries.
- Identical (gate 40 now 27 runs): harkonnen-04 / 06a (deviator) / 06b / 07 / 08 (deviator) / 09b, ordos-08 easy to
  7900; every cached trace rechecked. Open: ordos-09a / 09b (an extra queued AttackMove in OpenRA at a Lua CheckArea),
  harkonnen-09a (compare_world parse error), the AirstrikePower (ordos-08 / 09a / 09b from ~8000).
- Trigger Self (ScriptTriggers.Triggerable.Self = self.ToLuaValue: a new Lua value per trigger, so a table keyed by the
  script's actor value misses it): ordos-09a / 09b SendPatrol's Defending[owner][self] check -- identical now.
- KillsSelf: Kill / Dispose's World.Remove runs in a further frame end task (the spawned bloom now follows the husks
  queued in the same frame): harkonnen-09a identical. compare_world.py: player names with spaces learnt from the whole
  first tick ("Atreides Small Base 1" before "Atreides Small Base").
- AirstrikePower (CMB11 'CMBB'): Lua TargetAirstrike -> SendAirstrike (random QuantizedFacings facing, Map.DistanceToEdge
  + Cordon, the squad created now and added at the frame end with Fly / Fly / RemoveSelf), AttackBomber (tick before
  Aircraft and Armament; OnEnteredAttackRange spawns the CameraActor at the frame end, the last plane leaving or all
  removed queue Wait(CameraRemoveDelay) + RemoveSelf on it), GravityBomb projectile, terrain targets in
  WeaponInfo.IsValidAgainst (AirThreshold, "Ground"). PackBuilder: the airstrike's UnitType / CameraActor become
  templates; planes only as AttackBomber (no VTOL / hover / slide). A shot-down ornithopter aborts (FallsToEarth husk
  not ported). ordos-08 / 09a / 09b identical to 10000 (past the first strike); gate 40 extended.
- SpreadDamage with DamageCalculationType HitShape: the closest of all the victim's HitShapes (circles and LocalYaw-0
  rectangles, Rectangle.DistanceFromEdge; a rectangle on a facing actor aborts) -- harkonnen-09b stopped at 12511 on a
  building's rectangle; identical to 16000 now (gate 40). ordos-07 / harkonnen-07 / 08 / 09a / 09b launch no airstrike
  before 16000 with the probe orders.
- 20000-tick sweep (every Ordos / Harkonnen mission, probe orders; script `~/d2k-agent07/sweep.sh`, C# streamed
  through gzip, traces kept only on a divergence): 24 of 28 identical. harkonnen-06b (9093): CellTrigger.Tick counts
  every actor in the cells' influence -- dead ones too until World.Remove -- native skipped them, so an exit fired a
  tick early, before the script's HasNoRequiredUnits saw the actor gone (the footprint trigger then stayed); fixed,
  06b identical to 20000.
- harkonnen-09a: Target.IsValidFor(targeter) now asks Targetable.TargetableBy -- a cloaked actor is valid only for a
  viewer whose owner sees it (Cloak.IsVisible), unless the viewer IgnoresCloak (only the sandworm; PackBuilder
  asserts IgnoresCloak <=> AttackSwallow and native reads the swallow flag); null targeter (firedBy < 0) -> invalid.
  `TargetValidFor` takes the targeter at all 24 call sites (the missile's guidance stopped on a cloaking fremen).
  Mobile.AddInfluence / RemoveInfluence only while IsInWorld (SetPosition of an unloaded passenger before World.Add
  put it twice into the cell: two crush warnings, two draws); OccupiedCells still follow the location.
- ordos-09b: MoveOnto's host target carries its generation (an owner change of the refinery invalidates it: the last
  visible terrain target makes ShouldStop cancel it, MoveToDock re-reserves and queues a new MoveOntoAndTurn).
  Map.CustomTerrain under the map buildings' concrete also where the tile is concrete already (D2kBuilding skips
  those cells when re-added -- an owner change reset a damaged cell to full strength).
- ordos-08: PackBuilder's airborne TargetTypes include unconditional Targetables (the ornithopter's Air: it was
  untargetable once airborne); Hunt's targets use IsTargetableBy (cloak). Pack contents change, format unchanged;
  every pack rebuilt.
- All four sweep divergences identical to 20000 now. Harness debug aids (env, not compared): WORLDHARNESS_MISSILES
  (Missile state per tick), WORLDHARNESS_WATCH=ID:FROM-TO (activity tree, MoveResult, Move / MoveOnto internals).
- Atreides 01a-09b swept to 20000 (hard, probe orders): all identical -- every campaign mission (42) now matches OpenRA
  to tick 20000 with the probe orders.
- FallsToEarth (CMB12 'CMBC'): aircraft husks are exported (not the carryall's: its death still aborts); FallToEarth
  (FallsToEarth.Created queues it, its SharedRandom +-1 spin draw, MaximumSpinSpeed, Moves: FlyStep, Velocity), on the
  ground the Explosion weapon and self.Kill (the husk's debris); a husk exactly at cruise altitude aborts (repulsion not
  ported). CreateEffect with an Inaccuracy (warhead kind 8: ActorTypeAtImpact / terrain checks, then WVec.FromPDF's 4
  draws). Fixture map native/tests/world/maps/ordos-08-orni (ornithopter HP 1000): identical to 19800, the plane shot
  down at 19162 (orders-ordos-08-orni-easy.txt).
- Saboteur exported: Demolition (CMB12 record; the Demolish activity on a new EnterActivity base shared with
  CaptureActor), Demolishable (flags; the actor's pending demolitions = the "being-demolished" token: death-trait truth
  tables now 8 entries -- bit 2 --, Sellable off, the devastator's Mobile pause; its tick after D2kBuilding / Mobile),
  Cloak's Uncloak on Demolish, EnterBehaviour Suicide; Lua Actor.Demolish. The saboteur's "triggered" (deploy, script
  ExternalCondition) is not ported: TakeCover / KillsSelf@SuicideKillCount / kamikadze are exported as never granted and
  GrantCondition("triggered") is a script error. PlasmaExplosion: DestroyResource (warhead kind 9), delayed LeaveSmudge
  allowed, Versus keys that name no Armor type dropped (they never apply; the 32-name table overflowed). Fixture map
  native/tests/world/maps/atreides-08-sab (EarlyGameStage 1000): the mcv deploys, the saboteur enters siege tank 28 at
  4189, it blows at 4241 -- identical to 6000 (orders-atreides-08-sab-hard.txt). Gate 40 takes fixture maps from
  native/tests/world/maps; run_all_tests.sh packs them. A Demolishable without a Condition (the sietch) grants nothing
  (flag 8). Every pack rebuilt; the cached traces and both fixtures rechecked identical.
- The thumper stays unexported: every campaign map that reaches its tech level disables it (Prerequisites ~disabled);
  only a GiveUnit crate could hand one out (native aborts).
- The starport for human players (economy ECO9 'ECO9'; engine/starport.cpp): BulkProductionQueue among the player's
  queues in trait order (PayUpFront at BeginProduction, MaxCapacity, the items move to ActorsReadyForDelivery when
  done, "PurchaseOrder" clears the queue and starts the DeliveryDelay countdown, DeliverFinished refunds what was not
  delivered), ProductionBulkAirdrop (the frigate from Map.ChooseClosestEdgeCell, facing the starport, at the frame end;
  its RandomExitOrDefault draw), DeliverBulkOrder (Land on the starport with LandOffset, BeforeUnloadDelay, one item per
  BetweenUnloadDelay through Production.SelectExit -- now shared with Produce --, then AfterUnloadDelay, FlyOffMap,
  RemoveSelf; OnActorDispose via the transport's bulk fields), FlyOffMap / FlyForward. Templates: the *.starport items
  and the frigate (carryall.starport unexported: an aircraft flies in by itself). Order files / the harness:
  "@<player> PurchaseOrder <queue>". UI: a seventh production tab (27 px apart to fit 480 lines), the ordered
  counts on the icons, Purchase button / "DELIVERY IN: m:ss" in the fourth row (not yet seen on screen). Fixture map
  native/tests/world/maps/atreides-08-port (a player starport at 91,8): two trikes and a quad bought and delivered,
  identical to 2600 (orders-atreides-08-port-hard.txt). Lua Build skips the bulk queue (ClassicProductionQueueProperties:
  the Ordos AI's starport items return false). Every pack rebuilt; all cached traces and the three fixtures identical.
- Disk: cmp.sh writes the C# trace uncompressed first (2+ GB at 20000 ticks on big maps); new ~/d2k-agent07/fix.sh
  streams it through a FIFO into gzip like sweep.sh.
- research_centre exported (a plain building; it unlocks the palace for players in 08 / 09). Every pack rebuilt, all
  cached traces and the three fixtures identical. Still not for human players: the palace's support powers (NukePower,
  ProduceActorPower Fremen / saboteur: no charging, no UI -- they are simply absent, nothing aborts), high_tech_factory
  and repair_pad (unexported: never offered in the palette), the saboteur's deploy.
- A player's support powers (economy ECO10 'ECOA'; engine/supportpower.cpp): SupportPowerManager per player (ActorAdded /
  ActorRemoved on World.Add / Remove and the map's actors at load; SupportPowerInstance charging, paused by low power,
  the TechTree watcher that only blocks once prerequisites were met and lost; Activate: NukePower -> NukeActivate,
  ProduceActorPower -> Production.Produce of each actor at the owner's producers of Type). PackBuilder: NukePower /
  ProduceActorPower records per actor (OneShot / AllowMultiple refused), their actors become templates. Orders:
  "@<player> SupportPower <key> [x y]" (order files, harness). UI: text buttons at the map's top left (charge %, READY;
  the Death Hand waits for a map click, right click cancels) -- not yet seen on screen. Fixtures: atreides-08-port gets a
  palace + wind traps (Fremen at 2304, identical to 2600); new harkonnen-08-nuke (a player palace, the Death Hand fired at
  7600 hits the Ordos palace at 8073): identical to 8105, gate 40 runs 8100.
- Land on an actor (LandOnActorActivity) checks the target's generation (Target.FromActor: an owner change invalidates
  it -- a carryall picking up a harvester when the script hands both to another player climbs away).
- Open: harkonnen-08-nuke after 8105 -- harvester 38, dropped by its carryall at (12,19) beside a refinery that changed
  owner, ends its Move "blocked" in OpenRA (Mobile.CanStayInCell false there?) but not natively; not yet understood.
- Resolved (harkonnen-08-nuke after 8105): the actor map kept a unit's owner from its creation, so after the script's
  hand-over a harvester of the new (hostile) owner still counted as an ally that moves aside (Locomotor.IsBlockedBy,
  BlockedByActor.Immovable). ChangeOwnerSync now updates the actor map entry's owner (ActorMap::SetOwner).
- Player actors change owner: Player.GetActors lists the player actor first (OpenRA's player actors are in the world),
  so the campaign scripts' ChangeOwner hands it over with the units. Native: EcoPlayer.actorOwner, the Lua Owner setter on
  a player actor handle (frame end task FT_PLAYER_ACTOR_OWNER: ProductionQueue.OnOwnerChanged clears the queues, refunded
  to the old owner), IsInWorld true, HasProperty (General group only), triggers on it accepted (never fire). Effects
  modelled: ClassicProductionQueue.Enabled counts the owner's producers; AIUtils.FindQueuesByCategory gives a bot the
  queues of every player actor its player owns (ActorID order) -- the bot of the player that lost its player actor sees
  none, the new owner's bot ticks both sets (draws from the shared bot stream); the player actor's ProvidesPrerequisites
  leave the old player. Not modelled (aborts): production in a handed-over queue.
- high_tech_factory exported (harkonnen-08's Ordos bot builds one at 8583); its ProductionFromMapEdge stays out (the
  Aircraft it produces are edge-only and unexported; an Upgrade finds no spawn cell there and the next producer builds it).
- harkonnen-08-nuke identical to 12000 (gate 40 runs 12000). Debugging aids used and removed again: temporary prints in a
  local copy of OpenRA.Mods.Common (Move / MoveAdjacentTo / MoveToDock), reverted with git checkout and rebuilt.
- PackBuilder: an AirstrikePower's UnitType / CameraActor join the templates (MoreTemplates) -- a buildable high tech
  factory carries the ornithopter strike (atreides-05, ordos-05, ordos-06a refused the pack without them).
- repair_pad exported (buildable): Resupply, transit-only cells and the Repair order already worked for map pads; a pad
  built in the game gets its transit cells at creation. UI: right click with damaged units on an own repair pad issues
  Repair (ORDER_REPAIR -> IssueRepairAt). Fixture atreides-08-port: a construction yard and a heavy factory added; the
  player builds a repair pad (placed at 504, actor 260), a combat tank damaged by force fire is repaired on it -- identical
  to 2600.
- Not ported (decided): the saboteur's own deploy (GrantConditionOnDeploy "triggered": Mobile paused, cloak off, TakeCover
  on, KillsSelf after 45 ticks granting "kamikadze" for FireWarheadsOnDeath@Selfkill). Only a human player issues it (no
  campaign script or bot does); it needs a "kamikadze" bit in the death-trait truth tables and conditional KillsSelf /
  TakeCover / WithInfantryBody records (units, economy and combat pack versions). The UI offers no deploy for it; its
  Demolish (enter a building) works.
- UI deploy: a right click on a selected unit with Transforms (the mcv) deploys it (Transforms' DeployOrderTargeter),
  sent only when CanDeployTransform (a blocked deploy's ClearBlockersOrders is not ported). Without it a human player
  could not deploy the starting mcv.
- WarpOS build fix: ActorMap::SetOwner clashed with an Amiga header macro (SetOwner) -- renamed SetActorOwner. Built
  with ~/amiga/env.sh's WOS_TOOLCHAIN_BIN / MOS2WOS_ROOT (make -f Makefile.wos WOS_TOOLCHAIN_BIN=... MOS2WOS_ROOT=...).
- UI seen (Linux, SDL dummy driver, --replay orders-atreides-08-port-hard.txt, --input clicks, --shot): the support power
  button ("Fremen 33%" at frame 1500, 88% at 4000) at the map's top left; the starport tab is disabled while a delivery
  is under way (BulkProductionQueue.BuildableItems: none), afterwards it lists the starport items with the Purchase
  button; the repair pad built in the game is drawn; the power readout 0 (550 / 550) is right.
- Atreides 06a win fixture (native/tests/world/maps/atreides-06a-win, orders-atreides-06a-win-easy.txt; replaces the
  parked generator attempts): the script's Ordos factories, starport, wind traps, refineries and repair pad at 1% health,
  the Ordos walls / construction yard / gun turrets / units the script does not name removed, four Atreides groups next
  to the targets (Attack orders at 5 and 150). Atreides wins at 785 (KillOrdos, KillOrdosStarport); identical to 1200,
  gate 40.
- Found on the way: (1) a carryall's death (a reinforcement carryall.reinforce shot down in flight): its husks
  (carryall.husk / carryall.huskVTOL, FallsToEarth) are exported now (PackBuilder accepted VTOL / CanSlide for a falling
  husk: FallToEarth ignores both); Carryall.Killed (a carried unit is put at the carryall's cell and killed) and
  Cargo.Killed (the passengers are killed; EjectOnDeath aborts) after the SpawnActorOnDeaths, then UnreserveCarryable.
  (2) FireProjectilesOnDeath of an actor below the ground (a husk that hit it, z < 0): the source is lifted to the
  ground (CenterPosition - DistanceAboveTerrain); native launched the debris below ground, so it burst at once.
- Debugging aid used and removed: a temporary print in a local copy of OpenRA.Mods.Common/Traits/Health.cs (reverted).
- Board attempt (2026-12-08 ~14:40 board time): the atreides-06a-win fixture (WarpOS build 108575e979, files in RAM:ob/
  via wget: oraw, w06.pack, w06.txt) started through a314sh (`--simworld --lua ... --ticks 1200 --trace RAM:ob/t.txt`);
  the link to the TF Pi dropped at once and the Pi stayed unreachable (screen black): the machine hung or reset. No
  result. Needs a power cycle (user approval) and a look at why the run took the board down.
- Native smoke after today's exports (high_tech_factory, repair_pad, carryall husks): all 42 campaign missions with
  pany-hard to 20000 ticks run through natively (scratch ~/d2k-agent07/nsmoke.sh), except ordos-01a hard, which ends with
  the map script's own Lua error at 3026 (MarkCompletedObjective(nil), as in OpenRA). Not a parity check: the C# sweep
  to 20000 is left to the fast PC's run_all_tests (gate 40 lengths).

### 2026-12-08 — board run: atreides-06a-win fixture identical on the A4000

- After the power cycle (by the user) the WarpOS build of `108575e979` ran the 06a win fixture on the
  board: `oraw --simworld --lua --pack w06.pack --orders w06.txt --ticks 1200 --trace t.txt` from `RAM:oc`,
  started through the agent (`C:InitPPC`, then `Run >RAM:oc/log.txt ...`, stack 2000000). It finished in under 2 minutes.
  `compare_world.py` against `tr/fx-w06a.1200.gz` (C#): **1200 ticks identical**. C# PASS / Linux PASS / WarpOS PASS.
- Transfer: Amiga `wget` of the 8 MB pack stalled at 1.6 MB and A314shd lost its connection (it stays busy on that
  wget). Worked instead: `scp` to `mirek@a314.local:/home/mirek/a314shared/ob/`, then on the Amiga `Copy PI0:ob/#? RAM:oc/`;
  the trace came back the same way. `PI0:ob` deleted afterwards; `RAM:ob` (partial files, held by the stuck wget) and
  `RAM:oc` are left on the Amiga until the next reboot. A314shd needs a reboot to reconnect.

### 2026-12-08 — board: starport fixture (2600) and NUL words in RAM: trace files

- atreides-08-port to 2600 on the A4000 (same WarpOS build, pack and trace copied through `scp` to the Pi share +
  `Copy` to `RAM:oc`): the trace is identical to the Linux native trace (= C#) **except for zeroed 16-bit words**:
  run 1 had 1 (`A 80 wall` -> `A \0\0 0`, file offset 24648988), run 2 had 5 at other offsets, all at file offsets
  divisible by 4. The text around them is correct, so the sim produced the right values; the bytes were zeroed in
  the file. A 122 MB RAM -> RAM -> PI0: copy with the PPC idle came through bit-identical and the stored trace did not
  change in RAM, so the zeroing happens only while the PPC program runs. Open: is it our program (no ASan/UBSan
  memory error on Linux for the same run; UBSan only flagged an uninitialised bool copied by `Trigger.ClearAll`'s
  task, now value-initialised in `script/mission.cpp`, harmless) or WarpOS/newlib/the machine state (A314shd and a
  stuck `wget` were still hanging since the failed download).
- New `--writetest FILE` mode (`main.cpp`): 2 million known lines (122 MB) through stdio with the trace's 64 KB
  buffer, no sim; separates the write path from the sim on the board. Not run yet: while starting it (Delete of the
  old traces, Copy of the new binary from PI0:) the agent stopped answering; Workbench shows, no requester. The
  board needs a power cycle (user approval).
- Board results so far: 06a win 1200 identical; port 2600 identical apart from the zeroed words (WarpOS: FAIL until
  the cause is known).

### 2026-12-08 — board: all five world fixtures identical (simulation); zeroed words are a write-path fault

Power cycle by phonecam (user: "You can switch Amiga on and off whenever you need"). Transfers: `scp` to the Pi share
(`/home/mirek/a314shared/ob`, deleted afterwards) + `Copy PI0:ob/... RAM:oc/`. Reference = the Linux native trace of
the same build (identical to C# per `rebuild-fx.sh`). Board results (WarpOS build of this commit's sources):
- atreides-06a-win 1200: identical (earlier today).
- atreides-08-port 2600: one run byte-identical (md5 = Linux); 6 other runs identical except 1-5 zeroed 16-bit words each
  (2-10 bytes, at file offsets divisible by 4, always NUL; no non-zero mismatch in any run). Sim PASS.
- atreides-08-sab 6000, `--trace-from 5000`: identical. harkonnen-08-nuke 12000, `--trace-from 11000`: identical.
  ordos-08-orni 19800, `--trace-from 19000`: identical. (Full traces of these do not fit in the A4000's RAM.)
- Zeroed words, what is known: not the waker (corrupt runs with `--nowaker` and with a 64 KB waker stack; both
  experiments reverted), not ASan-visible on Linux (also with a 4 GB quarantine), not polling (`List` during the run),
  not the copy (RAM -> RAM -> PI0: bit-identical with the PPC idle; a 122 MB file sitting in RAM during a sim run was
  untouched); the new `--writetest FILE [waker]` (122 MB of known lines through the same 64 KB stdio buffer, ~1 min)
  came out clean twice. They hit only trace data being written during a long PPC run, at random places per run
  (so not the deterministic sim). Open: WarpOS / newlib Write path or hardware. `getenv` of an ENV: variable
  (`OPENRA_WAKER=0`) showed no effect on the board (unconfirmed whether it is read at all).

### 2026-12-08 — board: all 38 regression missions at parity on the A4000

One AmigaDOS script (`Execute`, generated from `~/d2k-agent07/tr/cs-*.gz` names) ran every regression mission on the board
(WarpOS build of `b697533b78`) to its full tick count with `--trace-from N-300`; each window was compared on the TF Pi
with the Linux native window of the same build (Linux = the cached C# traces, `regress.sh`). Result: **37 of 38
byte-identical**, harkonnen-05 (7400) identical except one zeroed 16-bit word (the known trace write fault, 0 non-zero
differences). Covered: Atreides 05, 06a, 06b, 07, 08, 09a (normal, hard), 09b; Harkonnen 01a-09b (14); Ordos 01a-09b
(16, easy/hard variants). With the five fixtures: WarpOS parity PASS for every cached mission trace (windows, not every
tick; the write fault is still open). Scratch files on the Pi share and here deleted; `RAM:oc` left on the Amiga.

### 2026-12-08 — board game run: Atreides 01a win and loss replays (P9 replay sign-off)

Full game (not --simworld) on the A4000, WarpOS build of `b697533b78` sources, data in `RAM:og/` (atreides-01a.pack/.render,
ui.pack from `~/d2k-agent07/out`), started through **a314sh** (`Stack 2000000`, `Run >NIL: ... --data RAM:og/ --mission
atreides-01a --replay ... --ticks N`). An agent-started run of the same command failed at once with a Software Failure
"#8000000B" (Suspend clicked; matches the known agent-start trap).
- `--replay orders-01a-win.txt --ticks 11000`: "Accomplished" screen at 2950/2500 harvested, speech Win; 11000 frames
  (10 late), 5508 sim ticks, **0 late sim ticks**, work ~11-12.6 ms, present 2-6 ms per frame.
- `--replay orders-01a-lose.txt --ticks 3200`: "Failed" screen, speech Lose; 3200 frames (2 late), 1602 sim ticks, 0 late.
Screenshots sent to the user. Not done: a hand-played session (needs a person at the board).

### 2026-12-09 — board: full-game win replays of the Atreides campaign; random board crashes

Full game on the A4000 (packs from `~/d2k-agent07/out`, `RAM:oh/`), recorded win orders, started through a314sh after a
clean boot (power cycles by phonecam, user-approved):
- 02a: Win speech + "Accomplished" screen; 12659 sim ticks, 1 late. 02b: Win; 11655 ticks, 0 late. 03a: Win; 7658, 0 late.
- 03b: first run crashed at frame ~6000 (#80000008), the re-run after a power cycle won (6653 ticks, 0 late): not
  deterministic.
- 04: the recorded `orders-04-win.txt` does **not** win any more, in the game, in --simworld, and in C# (OpenRA harness:
  objective 0 "Incomplete" at 15500, RNG count 184737 = native): the order file is outdated, parity holds. The game's
  9 "no map actor" lines are orders after tick 15500. New `OPENRA_GAMETRACE=FILE` (game.cpp): the game writes the
  --simworld trace of its own world; the 04 game trace was identical to --simworld for all 15500 ticks.
- 05: first run stopped at frame ~2750 with the powerpc.library requester "68K mirror task received illegal command
  packet"; another start crashed at once (#80000008). Together with the zeroed 16-bit words in board traces and the
  startup crashes #8000000B/#80000006: something corrupts memory shared by the PPC and the 68k side at random times
  (not our deterministic sim; the corrupted mirror-task packet points at WarpOS/the PPC-68k path or hardware). Open.
- 05 re-run after a power cycle (a314sh): Win speech; 21300 frames (255 late), 10802 sim ticks, **0 late**.
  Atreides 01a, 02a, 02b, 03a, 03b, 05 now won in the full game on the board; 04 needs a new win order file.

### 2026-12-09 — board crashes: not in the game code; pattern "first run after boot is clean"

- `--writetest` (only fopen/fprintf/fclose, no sim, no audio, no waker) run three times in one script: run 1 clean
  (122 MB, 0 bad lines), run 2 **crashed at start with #80000008**. So the random crashes / zeroed words do not need any
  game or sim code.
- Every run that was the first PPC program after a power cycle was clean (06a fixture, 02a, 03b re-run, 04 under the
  agent, 05 re-run, writetest); the corruptions and crashes all came in runs after an earlier run of the binary. Suspects:
  something a finished run leaves behind (waker task exit, WarpOS mirror task state, runtime exit), or WarpOS itself.
  Audio shutdown checked: effect cancelled, playback stopped, AHI freed before FreeVec (looks right). Not yet debugged
  live (wosdbg on the board).
- Atreides 04 win orders: with the current build the Atreides base is gone by 15500 and they lose at 19722 (native and
  C# agree to 15500); sending the 5 remaining tanks at the last Harkonnen units fails. A new win needs a new controller.
- Workaround for board tests until fixed: power-cycle before each long run (phonecam, allowed by the user).
- Clean boot, `Execute` script via a314sh (`Stack 2000000`, 5x `--writetest` + `Delete`): runs 1-4 rc 0, run 5
  crashed at start (#80000008). Reproduces with the trivial program after a clean boot.
- Clean boot, 10x `--writetest` started by the agent (`amiga_start mode=exec catch_crashes`): all rc 0, no crash
  caught. Not reproduced that way; open whether the shell/a314sh path, the Execute script or chance makes the
  difference. Suspects still open: the runtime start/exit path (elf2warpos stub, startupwos, wos_malloc exit),
  WarpOS, or memory writes from the TF Pi side (a314sh / tfdbgd / PI0: traffic all go through A314).
  `RAM:ow` and `PI0:ow` removed.

### 2026-12-09 — Harkonnen / Ordos 01a / 01b win orders (C# verified), board full-game runs

- New `native/tests/world/orders-{harkonnen,ordos}-01{a,b}-win.txt` (generated by a scratch controller: wind trap,
  refinery, silo placed at the first free cell around the construction yard, then the harvest goal). C# OpenRA
  (WorldHarness) vs native --simworld: harkonnen-01a 6000, harkonnen-01b 5000, ordos-01a 5000, ordos-01b 6000 ticks
  identical; C# records "W <player> Won" in each. Added to gate 40 (`<map>:win:<ticks>`).
- Deploy: `scp` to the TF Pi (now `mirek@192.168.100.50`) share `a314shared/o1`, then `Copy PI0:o1/#? Work:o1/` and
  run from Work: (user's rule: no programs run from PI0:). `Work:o1` left on the Amiga (25 MB; delete with
  `Delete Work:o1 ALL`), `a314shared/o1` on the Pi (`rm -r`).
- Board full game (a314sh start, power cycle before each run): harkonnen-01a **Win** (6190 sim ticks, 0 late);
  harkonnen-01b crashed three times with #80000003 (once at frame 7750 from Work:, twice at startup, once of those from
  RAM:), all first runs after a power cycle -> the "first run after boot is clean" pattern does not hold; the fourth
  run **won** (Win at 189 s, 0 late sim ticks to frame 10250) and the machine hung at program exit.
- The `oraw` used for the board runs above reported `build 0b17bf30b9-dirty`: built while the reverted waker/stack
  experiments were in `platform_wos.cpp` (a rebuild recompiled `platform_wos.o`). Rebuilt from `bdaaac7e2f`
  (`. ~/amiga/env.sh; make -f Makefile.wos`). With the clean build: ordos-01a **Win** (5163 sim ticks, 0 late, clean
  exit), ordos-01b **Win** (6164 sim ticks, 0 late, clean exit). All four Harkonnen/Ordos 01 missions won in the full game.
- harkonnen-02a win orders (scratch controller genbase.py: base by trial, 10 infantry + 10 trikes, every 200 ticks all
  units attack the nearest enemy actor): C# vs native 10700 ticks identical, C# "W Harkonnen Won". Gate 40 entry.

### 2026-12-10 — `--fast N`: uncapped full-game replays on the board

- `native/main.cpp`: `--fast [N]` (default 25) runs N sim ticks back to back per drawn frame, no frame pacing, no
  audio device (speech is still logged: "speech Win"); `--ticks` then counts sim ticks. Same Game::SimTick path as the
  paced game: Linux (SDL dummy driver) OPENRA_GAMETRACE of a fast and a paced harkonnen-01a replay, 1000 ticks,
  byte-identical. Linux: 6200 ticks in 0.46 s.
- Board (WarpOS, `Work:o1/orafast`, build 8907199c2a + this change), Execute script `Work:o1/fastall`, logs in
  `Work:o1/fast/`: harkonnen-01a Win 6200 ticks in 7.49 s wall (paced ~248 s), harkonnen-01b Win 5.97 s,
  ordos-01a Win 5.80 s, ordos-01b Win 7.05 s, harkonnen-02a Win 10800 ticks in 26.29 s. harkonnen-02b: Software
  Failure #80000004 at ~tick 13000 (the paced 02b runs: froze at ~tick 11900, crashed at startup twice) -- open.
- Paced runs earlier: harkonnen-02a Win on the board (11099 ticks, 0 late; the first try froze at tick ~9500).
- `Makefile.wos WOSDBG=1`: a debuggable build in `build/wosdbg/` (-g, `$(WOSDBG_DIR)/build/libwosdbg.a` linked,
  `wosdbg_init(WOSDBG_MODE_AUTO)` first in main() under OPENRA_WOSDBG); the release build is unchanged. Deployed as
  `Work:o1/oradbg`, run with `SetEnv WOSDBG log`, `SetEnv WOSDBG_LOG Work:o1/crash.txt`.
- **All 14 verified win orders replayed in the full game with `--fast 25` on the A4000, each "speech Win", 0 late sim
  ticks** (logs `Work:o1/fast/*.log`): harkonnen-01a 7.5 s, 01b 6.0 s, 02a 26.3 s, 02b 57.5 s (oradbg; the release
  build crashed once #80000004 at ~tick 13000, not repeated: no crash report in the debug run), ordos-01a 5.8 s,
  01b 7.1 s, 02b 34.1 s, 03b 98.1 s (oradbg), atreides-01a 6.6 s, 02a 26.7 s, 02b 24.4 s, 03a 20.7 s, 03b 17.4 s,
  05 51.2 s (all oradbg). Board faults still seen in this series: one spontaneous reset (ordos-03b, release build),
  one #80000008 Software Failure at program exit after ordos-03b's "done:" line (68k side: wosdbg cannot report
  it). An `Execute` script started with `Run >NIL: Execute ...` did not start its first program; runs were started
  one by one through a314sh instead.

## 2026-12-10 — user test package

- Built a clean release exe from HEAD (e339fbbd01) and packed `~/amiga/pkg/OpenRA-D2k.lha`
  (214 MB, 308 MB unpacked): `OpenRA` exe, `ui.pack`, all 42 campaign mission packs
  (from `~/d2k-agent07/out`, Atreides 01a = top-level `mission.pack`), `Start` script
  (`Stack 2000000`, `C:InitPPC`, `OpenRA --data PROGDIR:`) and `ReadMe.txt`.
  Not in the repo (packs are generated data). Revert: `rm -r ~/amiga/pkg`.
- Copied the .lha to the TF Pi share (`a314shared/OpenRA-D2k.lha`) and unpacked it on the
  A4000 to `Work:OpenRA-D2k/`. Revert: delete both.
- Trap: the first unpack failed (lha I/O error in ordos-08.pack) because the power cycle right
  after the scp cut the TF Pi's power before the archive reached its SD card (md5 differed).
  Re-sent, `sync` on the Pi, md5 matched, the missing files extracted. Board check:
  `Execute Start` in `Work:OpenRA-D2k` → main menu, "42 campaign missions", AHI open,
  0 late sim; Esc quit, rc 0.

## 2026-12-11 — combat sounds (weapon Report, impact, death voices)

- Reference (cited in the code): `OpenRA.Mods.Common/Traits/Armament.cs` (FireBarrel: `Game.Sound.Play(World, Weapon.Report,
  self.World, self.CenterPosition)` once the projectile exists), `Warheads/CreateEffectWarhead.cs` (DoImpact: `ImpactSounds`
  random clip, then `LocalRandom.Next(0,100) < ImpactSoundChance`), `Traits/Sound/DeathSounds.cs` (Voice "Die" via
  `PlayVoiceLocal`, only if the killing blow's damage types overlap `DeathTypes`), `OpenRA.Game/Sound/Sound.cs` +
  `OpenRA.Platforms.Default/OpenAlSoundEngine.cs` (Play2D: max 3 instances of one sound within 2730 units in 5 ticks,
  `0.66 * (256 - active/2) / 256` volume, OpenAL inverse-distance-clamped model with reference 6826 / max 136533, listener at
  the viewport centre + 2133 in Z). **No fog or visibility gating exists in any of them** (there is no AudibleThroughFog in this
  tree): world sounds are only attenuated by distance. The native game does the same.
- PackBuilder: `D2kSounds.cs` writes, besides the old entries (unchanged layouts): `wsnd.<weapon>` (`WSN1`: u8 n + n str Report
  files; u8 w + per CreateEffect warhead with ImpactSounds: u8 chance, u8 n, n str files) for every weapon of the native combat
  table (`D2kCombat.LastWeapons`, set by `D2kCombat.Export`: the weapons the actors, templates, husks, death weapons, crates and
  clusters reach; the entry name is the table's weapon name); `dsnd.<type>` (`DSN1`: str voice, u8 volume percent, u8 n,
  n str death types) for every tick-0 and runtime type with a `DeathSounds` trait; `voice.<type>.<owner>` entries now also for the
  runtime types (`D2kWorld.LastTemplateNames`: production, husks, script and airstrike actors) x every combatant player
  (before only the tick-0 actors had voices: a produced unit was mute; its Select / Action voices now play too). New `snd.*`
  files are the weapon / impact / other factions' voice clips (deduplicated). Additive one-line statics in `D2kCombat.cs` and
  `D2kWorld.cs` publish those two lists (nothing else touched). A weapon with `StartBurstReport` aborts the build (none in d2k).
  **Every mission pack must be rebuilt**; an old pack loads and is silent in combat.
- Sim: `SimWorld::SoundEvents()` (`engine/simworld.{h,cpp}`, `creeps.cpp`): a per-tick list (cleared at the start of `Tick`, capped
  at 256, reserved once) of `SOUND_FIRED` (FireBarrel, after the no-projectile early return) and `SOUND_IMPACT` (WeaponImpact and
  TickInstantHit, i.e. every WeaponInfo.Impact) with weapon index and WPos. Write-only: no draw, no state read back.
  `WeaponCount()` / `WeaponName()` give the pack's names to the game. Deaths need no event: the game already sees
  `inWorld -> isDead` in `SpawnDeaths`.
- Audio: `native/audio/sounds.{h,cpp}`: 16 channels (was 8), a free one else the oldest world sound else the oldest, never
  blocks; per-channel start order / tick / position; `PlayFire / PlayImpact / PlayDeath` -> `PlayAt` (distance gain in Q10 with a
  dB table, pan by the offset, volume = settings volume + dB); no new OS calls, no heap use at play time (the weapon / death
  lookups are linear scans of small vectors; a `std::string` temporary is built per death only). Clips are picked with
  `Sounds`' own LCG (OpenRA: LocalRandom).
- Game: `Game::PlayCombatSounds` (after `world_->Tick()`, before `SpawnDeaths`): sets the listener (camera centre), drains the
  events through `weaponSound_` (sim weapon index -> set, built at mission start), logs one counter line every 500 sim ticks
  (`sound: world sounds fired N impact N death N (not started: ...)`); the death sound is played in `SpawnDeaths`. `--fast`
  works unchanged (no audio device: the mixer never renders, channels simply fill and are stolen).
- Shortcuts: impact sounds play for every impact of the weapon (no CreateEffectWarhead valid actor / terrain check: the
  sim's kind-2 warheads do not carry it, the combat entry layout is not changed); a sound whose gain would be under ~6 %
  (beyond ~70 cells) is not started (OpenAL plays it at -26 dB); the active-sound attenuation counts this mixer's
  channels, not OpenRA's 256-source pool; pan is a simplification of OpenAL's stereo law; the pool shuffle of SoundPool is a
  plain random pick. Left out: StartBurstReport, `FireWarheadsOnDeath` already goes through the weapon impact (covered),
  the "Guard" / unit "Select" voices of runtime types are now present but only the existing call sites use them,
  buildings' death sounds (no building has DeathSounds in d2k; their explosion is the death weapon's impact sound),
  crush sounds (no Crushable sound in the rules checked), support-power / worm / carryall engine loops.
- Changed outside the repo: packs in `~/d2k-out` rebuilt (all atreides-*, ordos-*, harkonnen-*, fixture maps; backups of the two
  first ones were in the agent scratchpad only); a scratch game folder with symlinks in the scratchpad. Revert: rebuild the packs
  with the old PackBuilder (git stash) if needed.
- Results (Linux): `run_host_tests.sh` all 40 gates PASS after the change (trace identical to C# in every world gate incl. 40's
  45 runs; gate 2 Linux build 0 warnings, gate 3 WarpOS build + ET_REL PASS, 25 audio mixer test PASS). Trap: the first full run
  showed gates 36 / 38 / 39 / 40 FAIL with "Aborted" and a C# trace that stopped early: `bin/OpenRA.WorldHarness.dll` was stale
  (1 Dec, built before the harness' SonicBlastRenderer stand-in), not a result of this change; after
  `dotnet build -c Release native/tests/world/csharp/WorldHarness.csproj` those four gates PASS. Packs rebuilt for every map
  (`~/d2k-out`, gate 40's ordos-/harkonnen- ones are new there). WarpOS parity / board run: NOT RUN.
- Replay, Linux (SDL dummy), `--data <dir with ui.pack + harkonnen-02a.pack> --mission harkonnen-02a --replay
  native/tests/world/orders-harkonnen-02a-win.txt --fast 25 --ticks 11000`: 0.8 s, "speech Win", final counter line
  `sound: world sounds fired 1342 impact 7 death 47 (not started: instance limit 1, too far 0)`.
  Pack entries (harkonnen-02a): 10 `wsnd.*`, 1 `dsnd.*` (light_inf), 6 voice sets (2 runtime), 88 snd files, 5095 KB PCM;
  atreides-01a: 9 `wsnd.*`, 1 `dsnd.*`, 6 voice sets (3 runtime), 88 files, 6374 KB PCM (mission.pack 6.93 -> 7.69 MB).

## 2026-12-11 — lead: building bibs, idle overlays, emulated --fast harness, campaign win agents

- **Bibs** (`WithBuildingBib`, OpenRA.Mods.Cnc/Traits/Render/WithBuildingBib.cs): PackBuilder `D2kImages.BibArt` writes
  `bib.<type>` (`BIB1`: cells with footprint offset + offset from the actor centre, variants "" / "Concrete" with a
  sprite per cell); `Game::LoadBibArt` / `DrawBibs` (`native/game/game.cpp`) pick the variant per cell from
  `TerrainTypeAt` once the building is first seen in the world and draw all bibs before all actors (exact for D2k:
  the bib z key is below every actor's, see the review).
- **Idle overlays** (`WithIdleOverlay`, OpenRA.Mods.Common/Traits/Render/WithIdleOverlay.cs): the user saw buildings
  "sunk into the sand" -- the refinery / factories draw their upper part as `idle-top` overlays, which were never
  drawn. `D2kImages.OverlayArt` writes `ovl.<type>` (`OVL1`: flags !build-incomplete / !severe-damaged / pause on
  low power, tick, damage-prefix variants as RenderSprites.NormalizeSequence); `Game::DrawOverlays` draws them over
  the body. Overlays with other conditions (husk fire, thumper, saboteur, devastator) are left out with a note.
  Shortcuts: phase from mission start, a paused overlay shows frame 0, powerdown ignored.
- Review (amiga-code-reviewer): no blockers/majors; minors fixed (writer range guard, loaders all-or-nothing).
- Linux: harkonnen-02a / atreides-02a replay screenshots show bibs, refinery domes, factory tops.
- **Emulated WarpOS --fast harness**: drawer `Dev:ora-fast` (host `/home/mirek/Amiberry/share/Dev/ora-fast`: symlinks to
  the packs in `Dev:OpenRA-D2k`, own `OpenRA` exe, `o/<map>.txt` orders, `log/<map>.log`, script `fastall`, `done.flag`),
  run in the rig (`native/tools/emu/emu.sh start; shell; type "execute Dev:ora-fast/fastall"`). Revert: `rm -r` the drawer.
- Outside the repo: `Dev:OpenRA-D2k` (user's Amiberry install) got a new `OpenRA` exe and all 42 rebuilt packs (bibs,
  overlays, combat sounds); `~/d2k-out` packs rebuilt; rig Amiberry on Xephyr :7 left running (`emu.sh stop`).
- Campaign wins: three mid agents in worktrees `~/.local/share/opencode/worktree/5afb1a/wins-{atreides,harkonnen,ordos}`
  (branches `wins-*`, packs in `~/d2k-out-{atreides,harkonnen,ordos}`) generate and C#-verify the 27 missing win orders.
- Combat-sound review (amiga-code-reviewer): no blockers/majors; minors fixed (pack-name length guards before `substr`
  in `Sounds::Load` -- `-fno-exceptions` would abort; PackBuilder throws on a second DeathSounds trait).
- Host gates on this tree (`run_host_tests.sh --csharp`, before the two review fixes): 1-37 PASS at commit time,
  38-40 still running (the sound agent's own full run: 40/40 PASS).
- **Emulated WarpOS, full game `--fast 25`** (`Dev:ora-fast`, this tree's exe): 14 of 15 recorded wins won, 0 late
  sim ticks, no crash: atreides-01a 8.8 s, 02a 28.6, 02b 25.2, 03a 19.0, 03b 19.6, 05 47.4; harkonnen-01a 12.5, 01b 9.9,
  02a 32.0, 02b 75.4; ordos-01a 10.2, 01b 12.2, 02b 43.6, 03b 89.5. atreides-04: no win (the stale orders-04-win, known
  since the log entries above; handed to the Atreides worktree agent). Board: NOT RUN.

## 2026-12-11 — package B: combat effects (projectiles, impacts, smoke, fire, sand trail)

- Reference (cited in the code): `OpenRA.Mods.Common/Projectiles/Bullet.cs` (Image looped, Shadow, TrailImage every TrailInterval
  ticks after TrailDelay at the position of `ticks - TrailDelay`, ContrailLength), `Missile.cs` (image facing = Yaw(move.X,
  move.Y - move.Z), trail at `pos - 3 * move / 2`), `GravityBomb.cs`, `Warheads/CreateEffectWarhead.cs` (one of Explosions with
  LocalRandom at the impact, ExplosionPalette / UsePlayerPalette, ForceDisplayAtGroundLevel), `Traits/Render/FloatingSpriteEmitter.cs` +
  `Effects/FloatingSprite.cs` (Duration / ResetOnDamaged / SpawnFrequency / Lifetime / Speed / Gravity / TurnRate / RandomRate),
  `WithDamageOverlay.cs` (the sim already runs its state machine), `LeavesTrails.cs`, `mods/d2k/rules/defaults.yaml ^VehicleHusk`
  (`WithIdleOverlay@Burns`, `GrantRandomCondition decoration1..3`), `Effects/SpriteEffect.cs`.
- Sim (additive, cosmetic only; `engine/simworld.h` block "package B"): `ProjectileViews()` (read-only copy of the Bullet / Missile /
  GravityBomb effects: id, kind, weapon, owner, pos / lastPos / source / target), `ImpactEvents()` (weapon, owner, position per
  WeaponInfo.Impact, capped at 256, reserved once, cleared in Tick; one added call each in `WeaponImpact` and `TickInstantHit`),
  `FxDamageState()`, and `Actor::randomCondition` (GrantRandomCondition's pick, which was drawn and thrown away; write-only).
  No random draw, no state read back: all trace gates unchanged.
- PackBuilder `D2kEffectArt.cs` (one call after `AddSpice` in `D2kMap.cs`, before the sprites are written): `fxw.<weapon>` for every
  weapon reachable from the mission's actor types / templates / husks / player actors (string fields of trait infos, then the
  warheads' weapons) that has a projectile image or a CreateEffect explosion; `fxa.<type>` for emitters (RequiresCondition parsed:
  `heavy-damage`, `<faction>VFX`, `decorationN || ...`, `!build-incomplete`), WithDamageOverlay (faction-gated), husk burns, LeavesTrails;
  `fxf` (player -> faction group). Format in the file header. Sprites: RGBA frames go to the nearest base slot (as the death art),
  Additive art leaves dark pixels transparent, Subtractive (smoke) is stored as a darkening level 0..7, so the 8-bit screen darkens
  through a LUT. A projectile / trail with several Sequences (a SharedRandom draw) aborts the build (d2k has none). Pack growth: about
  +4 KB of entries and 10-200 sprites per mission (harkonnen-02a 6.82 -> 7.12 MB, atreides-05 11.5 MB).
- Game `game/render_effects.cpp` (new; hooks in `game.cpp`: `FxLoad` at mission start, `FxTick` after `SpawnDeaths`, `FxDraw(false)` before
  and `FxDraw(true)` after the actors; one `continue` in `SpawnDeaths`): fixed pool of 384 effects, 64 tracked projectiles (trail
  countdown and contrail history), per actor emitter state in a vector grown with the actor list. Explosions come from the sim's impact
  events (all CreateEffect warheads; FireWarheadsOnDeath's explosion now comes from there too, so the death art's kind-2 effect is skipped
  when the effect art is loaded). Particles are only spawned near the screen; everything is drawn only where the local player sees the
  cell (FogObscures). Own xorshift LCG stands in for LocalRandom.
- Shortcuts (written reasons): no ImpactActors / terrain validity check for explosions (the sim's kind-2 warheads do not carry it; same as the
  impact sounds); ZOffset only splits "under the actors" (sand trail, shadows) from "over"; Additive art drawn opaque (Additive with Alpha:
  stippled), Alpha art stippled by alpha, no real colour blending on the 8-bit screen; a Missile's trail also spawns in its Freefall
  state; contrail = fading dotted line, not removed-projectile ContrailFader; WithDamageOverlay needs the actor's creation faction (taken
  from the owner at first sight); emitter phase from first sight. Left out: WithMuzzleOverlay (no d2k rule has one), WithAttackOverlay
  (worm mouth / sand), SonicBlast and NukeLaunch art, research_centre's `heavy-damage` damage overlay (condition not parsed).
- Verification (Linux, SDL dummy, replays with `--fast 1 --shot`): harkonnen-02a, ordos-03b, atreides-05 -- rocket / cannon shells in flight with
  trails, hit explosions, building explosions, flames on the damaged barracks, husk fire and smoke, sand trail; screenshots in the lead's
  hand-over. Cost: `--fast 1` 12000 ticks of ordos-03b 8.32 s without effect art vs 8.20 s with (draw ~0.7 ms avg per frame either way),
  peak 80 live effects (pool 384). Per-frame work on PPC is the pool loop + the tracked projectiles; no OS calls added.
- Outside the repo: `/home/mirek/OpenRA/gamedata/d2k-out-ui-effects` (rebuilt packs + `run/` symlink dir used for the screenshots); scratch
  scripts only in the session scratchpad. Revert: `rm -r` the directory.


### 2026-12-11 — game data moved into the project (`gamedata/`)

- The user removed `~/d2k-content`, `~/d2k-support`, `~/d2k-out*` and wants the game data in the project root, not
  in the home directory. Restored from `~/openra-amiga-testdata.tar.gz` into `/home/mirek/OpenRA/gamedata/`
  (`/gamedata/` added to `.git/info/exclude`: never committed; worktrees share it). The bundle's
  `d2k-support/Content/d2k/v3` held 1160 absolute symlinks into `/home/maria/d2k-content/base` (the PC that made the
  bundle): every PackBuilder run failed with "BLOXBASE.R16 not found"; relinked relative
  (`../../../../d2k-content/base/<file>`), also in the agents' `d2k-support-atreides` / `-ordos` copies.
- Scripts: `run_host_tests.sh`, `run_all_tests.sh`, `make_test_bundle.sh` take the data from `$D2K_DATA`
  (default: `<main checkout>/gamedata`, found through `git rev-parse --git-common-dir`); logs of run_all_tests go there too.
- Rebuilt `gamedata/d2k-out`: 47 mission packs (atreides 01a..09b, ordos/harkonnen 01a..09b, the 5 fixture maps) and
  `ui.pack`, all rc 0. All 7 worktree agents told the new paths (their pack dirs: `gamedata/d2k-out-<name>`).
- Disk is 95 % full: gate 40 run 6-wide filled it (C# traces of 20000 ticks are GBs each; "No space left on device"
  aborted 5 C# runs). Run long C# traces one at a time. Host gates 1-39 PASS on c2d5f52ce0; gate 40: 37/42 identical,
  the 5 aborted runs re-run sequentially.
- Revert: `rm -r /home/mirek/OpenRA/gamedata` (the bundle stays in ~).

### 2026-12-11 — cached C# reference runs (`native/tests/world/csref.sh`)

- Measured (gate 40, harkonnen-02a win, 10700 ticks, machine under load): C# WorldHarness 15.4 s, native 2.1 s,
  compare_world 1.9 s, 47 MB trace per side -> the C# reference was ~80 % of the world gates' time.
- `csref.sh` is a drop-in for `dotnet bin/OpenRA.WorldHarness.dll` (same args / output / exit code). The C# side is
  frozen, so its trace is a pure function of: the engine + harness assemblies (content hash), mods/d2k + mods/common
  (content), the support dir (names + sizes), the map, the orders, ticks, nolua. A hit restores the zstd-compressed
  trace + log from `gamedata/csref/` (0.05 s instead of 13.9 s; byte-identical trace and log); a miss runs the harness
  and stores only complete runs. Cached data is always C# output, never derived from the native code. `CSREF=off`
  bypasses it. All 14 harness calls in `run_host_tests.sh` use it.
- Revert: `rm -r gamedata/csref` (cache) / git revert.
## 2026-12-11 — mid agent (worktree ui-buildings): render package A, building rendering

- Reference (cited in the code): `OpenRA.Mods.Common/Traits/Render/WithMakeAnimation.cs` + `WithSpriteBody.cs` (the body plays the
  "make" sequence while `build-incomplete`; a sale plays it backwards, `Reverse`), `RenderSprites.NormalizeSequence` (damage-state
  variants `scuffed- / scratched- / damaged- / critical-`), `OpenRA.Mods.D2k/Traits/Render/WithCrumbleOverlay.cs`,
  `WithBuildingPlacedOverlay.cs`, `WithProductionOverlay.cs`, `WithDockedOverlay.cs`, `OpenRA.Mods.D2k/.../WithDeliveryOverlay.cs`,
  `WithRepairOverlay.cs`, `WithSupportPowerActivationOverlay.cs`, `WithDamageOverlay.cs`, `Modifiers/WithColoredOverlay.cs`;
  conditions from `mods/d2k/rules/{defaults,structures}.yaml` (`^Building`, `^DisableOnLowPower`, `^DamagedBuildingEffects`).
- PackBuilder: new `D2kBuildingArt.cs`, one line in `D2kImages.Add`. Entry `bld.<image>` (`BLD1`, layout in the file header) per building
  image of the tick-0 actors (their own owner's faction image) and the runtime types (local faction image): body variants by damage
  state, make variants, up to 8 overlay layers (kind / flags / queue / variants), the WithDamageOverlay sprites in the order of the
  sim's `overlays[i]`, the low-power tint. A tiny condition evaluator (`GrantConditionOnFaction`, `GrantConditionOnDamageState`,
  `!build-incomplete`, never-granted names = false) decides per faction; other terms leave the layer out with a note. Make / crumble /
  placed art is only written for the local player's images and runtime types (an enemy's map-start building never plays them
  unless sold or captured): saves ~1 MB per pack. Pack growth per mission pack: +0.6 .. 2.8 MB (atreides-01a +0.6, 02a +1.4,
  05 +1.5, 08 fixtures +2.3).
- Sim (read-only, no draw, no state): `SimWorld::BuildingMakeFrame / IsProducingAt / MostLikelyProducer / IsDelivering` in the new
  `engine/renderq.cpp`, `IsRepairingUnit` at the end of `engine/capture.cpp` (`ResupplyActivity::Repairing/HostIndex`). Declared in one
  block marked `// package A` in `engine/simworld.h`; the new pack type `PACK_TYPE_BLD1` in `engine/pack.h`.
- Game: everything in the new `game/render_buildings.cpp` (declarations in one `// package A` block in `game.h`); `game.cpp` has four
  hooks (LoadBuildingArt after LoadOverlayArt, `BuildingsTick()` after `SyncActors()` in SimTick, `DrawBuildingBody` in DrawActors, and
  `&& !a.buildIncomplete` on the turret draw: WithSpriteTurret needs `!build-incomplete`). Per frame a building costs a few comparisons
  and the blits; the conditions are polled once per sim tick for the actors that have art only (resolved once per actor).
- Shortcuts: animation phases of looping overlays (production counts from tick 0; docked / delivery / repair from the tick their
  condition began; OpenRA restarts the repair overlay on each ResupplyTick); the support-power overlay starts when one of the owner's
  powers stops being ready; the placed overlay also fires for a deployed mcv's new yard (not distinguishable from a placed building);
  no powerdown (sim does not model `ToggleConditionOnOrder`), only low power darkens (the 000000B4 tint is a darkening LUT through
  the framebuffer palette's nearest colours); additive art (the fire) is drawn opaque over its non-dark pixels (the fire sprites arrive
  quantised through the mission palette: it looks darker red than OpenRA's additive blend); no ZOffset sorting of overlays; the
  production overlay may blink off for one tick between two queue items (as the sim's queue does). Left out: WithIdleAnimation (the
  sandworm's lightning, not a building), WithColoredOverlay@husk, WithBuildingRepairDecoration (decoration: package D),
  WithMakeOverlay (unused in d2k), the other building traits (decorations, pips).
- Linux visual checks (screenshots in the agent scratchpad `shots/`; `--fast 10`, `--shot FRAME`): atreides-02a orders-02a-win: the
  wind trap rises through its make frames (rubble -> building), crumble pieces after it; the conyard crane overlay is logged at the
  placement; the factory welding sparks while producing; the refinery smoke while the harvester unloads (2162-2323). atreides-01a
  orders-01a-lose: damaged conyard (scuffed art) with fire. Tint: forced on for a look (refinery darkened with overlays), then removed.
  Transition traces (temporary LogLine): repair pad 350-406 (05 repair), starport delivery 1564-1712 and repair pad (08 port fixture),
  palace Death Hand 7606-7626 (harkonnen-08-nuke fixture).
- Outside the repo: packs in `~/d2k-out-ui-buildings` (all packs of `~/d2k-out` rebuilt with this tree, by a scratchpad script; revert:
  `rm -r ~/d2k-out-ui-buildings`); the agent scratchpad data dir with symlinks. Nothing installed.
- Gates (`run_host_tests.sh --csharp`, D2K_OUT = this tree's rebuilt packs in `gamedata/d2k-out-ui-buildings`, a private copy of the
  script with the new `gamedata` paths): 1-38 and 20-25 PASS (Linux build 0 warnings, WarpOS build + ET_REL, every world gate identical
  to C#); 39 / 40 lost runs to Tracebacks in compare_world.py because `/tmp/opencode/m39-*.trace` / `m40-*.trace` are shared by every
  agent's gate run (clobbered traces): the remaining runs of 39 / 40 were rerun with private trace files (see the report). Trap: the
  shared trace paths of gates 39 / 40 collide when several agents run them at once. WarpOS parity / board run: NOT RUN.
  Rerun results (private traces): 09a-hard / 09a-normal / 09a-easy / 09b-hard identical to C#; 09b-normal / 09b-easy and the gate-40 runs
  from ordos-07-hard on (the first 17 gate-40 runs, ordos-01a .. ordos-06b-easy and harkonnen-01a .. 03a, were "ok" in the main run) were
  NOT rerun: stopped at a machine load average of 25-30 (seven agents), not because of a failure. The sim is untouched (read-only queries).
- Music: the 17 Dune 2000 CD tracks (`MUSIC/*.AUD`, 46 MB) extracted from the user's `~/Downloads/DUNE2000.iso` (7z)
  into `gamedata/d2k-content/Music/` (not into d2k-support: that would change the csref cache key). Revert: `rm -r` it.
- csref cache poisoning (found 23:55): gates 35/36 "failed" on the main tree; CSREF=off made them identical. The cached
  C# trace of orders-05-lose held Q lines of another order file: before 61c06ce692 two gate runs (worktree agents)
  wrote the same /tmp/opencode/m35-cs.trace at once and csref stored the interleaved file. Fix: csref.sh lets the
  harness write a private temp file and copies it to OUT afterwards (cannot be poisoned by concurrent writers to OUT);
  `CSREF_PRINT=1` prints the entry for a set of arguments. The whole cache was cleared.
- The user removed `~/d2k-content`, `~/d2k-support`, `~/d2k-out*` and wants the game data in the project root, not
  in the home directory. Restored from `~/openra-amiga-testdata.tar.gz` into `/home/mirek/OpenRA/gamedata/`
  (`/gamedata/` added to `.git/info/exclude`: never committed; worktrees share it). The bundle's
  `d2k-support/Content/d2k/v3` held 1160 absolute symlinks into `/home/maria/d2k-content/base` (the PC that made the
  bundle): every PackBuilder run failed with "BLOXBASE.R16 not found"; relinked relative
  (`../../../../d2k-content/base/<file>`), also in the agents' `d2k-support-atreides` / `-ordos` copies.
- Scripts: `run_host_tests.sh`, `run_all_tests.sh`, `make_test_bundle.sh` take the data from `$D2K_DATA`
  (default: `<main checkout>/gamedata`, found through `git rev-parse --git-common-dir`); logs of run_all_tests go there too.
- Rebuilt `gamedata/d2k-out`: 47 mission packs (atreides 01a..09b, ordos/harkonnen 01a..09b, the 5 fixture maps) and
  `ui.pack`, all rc 0. All 7 worktree agents told the new paths (their pack dirs: `gamedata/d2k-out-<name>`).
- Disk is 95 % full: gate 40 run 6-wide filled it (C# traces of 20000 ticks are GBs each; "No space left on device"
  aborted 5 C# runs). Run long C# traces one at a time. Host gates 1-39 PASS on c2d5f52ce0; gate 40: 37/42 identical,
  the 5 aborted runs re-run sequentially.
- Revert: `rm -r /home/mirek/OpenRA/gamedata` (the bundle stays in ~).

### 2026-12-11 — cached C# reference runs (`native/tests/world/csref.sh`)

- Measured (gate 40, harkonnen-02a win, 10700 ticks, machine under load): C# WorldHarness 15.4 s, native 2.1 s,
  compare_world 1.9 s, 47 MB trace per side -> the C# reference was ~80 % of the world gates' time.
- `csref.sh` is a drop-in for `dotnet bin/OpenRA.WorldHarness.dll` (same args / output / exit code). The C# side is
  frozen, so its trace is a pure function of: the engine + harness assemblies (content hash), mods/d2k + mods/common
  (content), the support dir (names + sizes), the map, the orders, ticks, nolua. A hit restores the zstd-compressed
  trace + log from `gamedata/csref/` (0.05 s instead of 13.9 s; byte-identical trace and log); a miss runs the harness
  and stores only complete runs. Cached data is always C# output, never derived from the native code. `CSREF=off`
  bypasses it. All 14 harness calls in `run_host_tests.sh` use it.
- Revert: `rm -r gamedata/csref` (cache) / git revert.

## 2026-12-11 — mid agent (ui-buildings): package A review fixes

- MAJOR 1: the trait `Offset` of WithDamageOverlay (and of every other overlay layer: production, docked, delivery, repair, support power,
  placed, crumble) is now in BLD1 (i16 screen dx, dy per damage overlay and per layer; `D2kBuildingArt.ScreenOffset` =
  `BodyOrientationInfo.LocalToWorld` (classic perspective fudge: world x = Offset.Y, y = -sin(pitch) * Offset.X / 1024, z) then x * 32 / 1024,
  (y - z) * 32 / 1024) and applied when drawing. Checked on the burning atreides-01a conyard (offsets 300,500,0 and 2024,-350,0).
  The BLD1 layout changed: **every pack must be rebuilt**.
- MINOR 2: fire is drawn while build-incomplete too. MINOR 3: `IsDelivering` compares the transport's `DeliverBulkOrderActivity::Producer()`
  (new read-only accessor) with the starport. MINOR 5: damage overlays dropped because a damage-state condition is not granted at tick 0
  are printed at pack time. MINOR 6: a malformed BLD1 entry (or a too short entry name) is skipped with a log line, the other art stays.
  Nits: `SimWorld::DamageBitOf` (wraps DamageStateOf) replaces the duplicate; one `PickVariant` helper; the one-shot end check uses the drawn
  variant's frame count; MostLikelyProducer documents its assumption (no PauseOnCondition / RequiresCondition on d2k Production traits).
- MINOR 4 (shortcut): a captured building keeps the art of the faction image it had (no re-skin by the new owner's faction), and gets no
  crane / make / crumble art of its own when the original owner was not the local player (those are only exported for the local player's images).
## 2026-12-11 — package C: unit animations (infantry, harvester, aircraft shadow, cloak, worm), worktree ui-units

- Scope: cosmetic only. The simulation is untouched (no file under `native/engine/` besides the one `pack.h` type
  define): everything is read from public `SimActor` fields the sim already maintains for its WithInfantryBody port
  (`wibState`, `anim.frame`, `idleSequence`, `isProne`, `body`, `bodyAfterKind`, `dockedClient`, `harvContents`,
  `wormAttacking`, `mobilePaused`, `pos.z`) and `SimWorld::Cloaked`. So no new accessor block was needed in simworld.h.
- PackBuilder `D2kUnitArt.cs` (new; called by one line at the end of `D2kImages.Add`): `uart.<type>` (`UAR1`, layout in the
  file header) for every actor type of the mission (initial + runtime types): per role an animation of facings x frames
  sprites (`SequenceSet.GetSprite(frame, facing)`), plus flags WithShadow / Cloak / WithInfantryBody. Roles: infantry
  stand / run / attack (DefaultAttackSequence) and the TakeCover prone variants (NormalizeInfantrySequence with
  `ProneSequencePrefix`), idle0..7 (IdleSequences); harvester dock / dock-loop (WithDockingAnimation) and harvest
  (WithHarvestOverlay, read by reflection: the class is internal); two WithAttackOverlays (sandworm mouth / sand);
  a multi-frame WithFacingSpriteBody body (ornithopter's rotor, 3 frames x 32 facings). Pack growth: all mission
  packs 446.3 -> 465.0 MB (+4.2 %); per mission +0.23 .. +0.59 MB (harkonnen-02a 6.82 -> 7.05 MB, ordos-06a 10.56 -> 11.08,
  largest harkonnen-09a +592 KB). `D2kImages` / the other PackBuilder files are untouched. **Every pack must be rebuilt**
  (an old pack loads and draws as before: `LoadUnitArt` finds no entries).
- Game: `native/game/render_units.cpp` (new; `SRC_PORTABLE += game/render_units.cpp` on its own line in both makefiles),
  declarations in one `// package C` block in `game.h`, hooks in `game.cpp`: one `LoadUnitArt(pack)` call at mission start
  (all-or-nothing, logs and clears on a bad entry) and the body blit in `DrawActors` replaced by
  `DrawUnitBody(fb, index, stand, x, y, lut)` (everything else in DrawActors unchanged). Per actor a `UnitView` (grown on
  demand, resolved once by type); per frame work = a few branches and table reads, no allocation, no OS call.
- Behaviour (reference files cited in the code header): infantry draw run (cycle counted from the state change, 40 ms per
  sim tick against the sequence tick), shoot / throw (the sim's own `anim.frame`), prone stand / run / shoot while
  TakeCover is prone, and the idle animation the sim already chose with SharedRandom (`wibState` 4, `idleSequence`,
  `anim.frame`); harvester dock forwards, undock backwards, dock-loop while it is its host's `dockedClient`, harvest
  puff on every increase of the contents; ornithopter rotor; WithShadow (carryall, ornithopter, frigate, aircraft husks)
  at ground level (`pos.z`), darkening the map through a 45 % brightness palette map built once per palette change;
  Cloak.ModifyRender alpha 0.55 for a cloaked actor the local player can see (hidden ones were already skipped through
  `CanBeViewedByPlayer`); sandworm mouth + sand played once from the start of an attack, `sandworm.script`'s make
  animation (mouth sequence at `Actor::body.frame` while its Mobile is paused).
- Shortcuts (8-bit screen, no blending): translucency (cloak 0.55, harvest / sand Alpha 0.5) is a screen-space
  checkerboard; RGBA frames (worm) use the nearest base slot as the other RGBA art does; the infantry stand frame's
  offset is used for selection brackets / hit tests (the run / shoot frames only differ by a few px). Left out: the worm's
  WithIdleAnimation lightning (random sequence replacing the body, uses the cosmetic RNG), WithMuzzleOverlay (not in this
  package), the cloak transition fade (OpenRA draws a decloaking unit opaque too, `remainingTime > 0`). Not present in d2k
  rules (checked by grep over mods/d2k): WithMoveAnimation, WithAttackAnimation, WithDeployAnimation (the mcv deploy is
  a Transform), WithResupplyAnimation, damage variants of bodies / turrets (no `damaged-*` / `critical-*` vehicle or
  infantry sequences), so nothing to draw for them.
- Verified (Linux, SDL dummy, `--fast 1`, packs in `gamedata/d2k-out-ui-units`): harkonnen-02a ticks 1200..1221 (idle poses),
  3876..3909 (Atreides infantry running, Harkonnen infantry prone and shooting with muzzle flash); atreides-03b 2040..2070
  (harvester docking and unloading at the refinery); harkonnen-02a 2340..2400 (carryall shadow at altitude 2160 -> 171);
  ordos-08-orni (as `ordos-08`) 19075..19081 (ornithopter rotors spinning + shadows). NOT seen on screen: the worm mouth /
  sand (its attacks happen outside the visible map in the available replays), cloak (no stealth raider in the fixtures),
  harvest puff (only the code path). Screenshots were in the agent scratchpad (not committed).
- Gates (Linux, packs rebuilt into `/home/mirek/OpenRA/gamedata/d2k-out-ui-units` after the data move; private temp dir copy of
  `run_host_tests.sh`, since concurrent runs clobbered `/tmp/opencode`): `--csharp` all 40 PASS (36 in the run; 15 / 16 / 17 / 19
  need the old M3 fixture packs, run by hand against `d2k-out` fixtures: PASS), incl. 2 (Linux build 0 warnings), 3 (WarpOS
  build + ET_REL), 40 (45 runs identical to C#). WarpOS parity / board run: NOT RUN.
- Outside the repo: packs rebuilt into `gamedata/d2k-out-ui-units` (copy of `~/d2k-out/mission.palette(.map)` first; ui.pack
  rebuilt there too); scratch data dirs and screenshots in the session scratchpad. Revert: `rm -r /home/mirek/OpenRA/gamedata/d2k-out-ui-units`.
  Trap: a 0-byte `mission.palette` in a pack dir (left by an interrupted batch) makes `d2kmap` die with an unhandled
  IndexOutOfRange at the start of `RunBanks`; recopy the palette.
- Package C review (amiga-code-reviewer): no blockers. Fixed on amiga by the lead: the harvest puff re-armed on every bale
  (C# WithHarvestOverlay.Harvested ignores the event while it plays), ornithopter rotors ran on one global phase (now per
  actor from its first draw), dock / dock-loop / worm overlay sprites ignored the facing stride (no-op for d2k's 1-facing
  sequences). Not done: shadow of the carried unit, constants shared with harvest.cpp, a rendering smoke test in the rig.
## 2026-12-11 — package D agent (worktree ui-chrome, branch `ui-chrome`): UI chrome + controls

**What** (all in `native/game/ui_chrome.cpp` + `controls.cpp`, hooks in `game.cpp`, "package D" block in `game.h`):
- Pack entry `chromeart` (`CHR1`, PackBuilder `D2kChromeArt.cs`, one call line in `D2kMap.cs` after `AddSpice`): images from
  mods/d2k/sequences (pips groups / pip-empty / pip-green, rank, allyrepair, overlay build-valid / -invalid / -unsafe, the four
  support power icons) and per actor type the `Selectable` Bounds / DecorationBounds (OpenRA.Mods.Common/Traits/Interactable.cs)
  and the decorations the type has (WithDecoration RANK, WithBuildingRepairDecoration, WithTextDecoration PRIMARY,
  WithStoresResourcesPipsDecoration / WithResourceStoragePipsDecoration, WithSpriteControlGroupDecoration). Every mission pack
  must be rebuilt (an old pack still loads: no decorations, sprite-rectangle bounds, tinted placement, text power buttons).
  Also: `cur.*` gained enter / enter-blocked / guard / capture / deploy / deploy-blocked / sell / sell-blocked / repair /
  repair-blocked (D2kCursors; optional in `CursorSet::Load`), ui.pack gained `order-repair|sell[-disabled|-active]`
  (D2kUi.Images) and `Ui::kPanels` the missing `prod-starport[-disabled]` (the Starport tab never showed its icon) + those.
- **Rendering**: `SelectionBounds` (Selectable bounds for hits, DecorationBounds for the box / bars / decorations; sprite
  rectangle where the rules give none); `DrawChromeAnnotations` after the shroud (selection box + health bar + decorations: rank
  chevrons / elite, repair wrench, PRIMARY text, harvester / silo pips, control group digit); `DrawFrozenActors` (FrozenActorLayer,
  enemy buildings seen once, under the fog, drawn with the actor's sprite now = shortcut); `DrawPlacement` (D2kActorPreview
  PlaceBuildingPreview: valid / unsafe footprint tiles under a 65 % dithered building preview, invalid ones over it, per
  cell via `SimWorld::PlacementCellType`); support power icons 60x48 at (10,10) with the charge clock and READY / mm:ss text
  (SupportPowersWidget); cursors: move-blocked (outside the map / explored impassable cell, Mobile.MoveOrderTargeter),
  sell / repair / guard / deploy / capture.
- **Controls** (key table in the report below): hotkeys, armed order modes (Sell, Repair, Guard, Attack-move; Esc or right
  click cancels), the sidebar Repair / Sell buttons, control groups, select-all / same-type, double click / Ctrl-click same
  type, Shift click toggles / box adds, capture by right click, Ctrl-click force fire, Alt-click force move, production
  palette: Shift-click batch of 5, right click hold / cancel (Ctrl: whole queue), left click resumes a held item, "ON HOLD".
  Every order is a `PendingOrder` (kinds from `ORDER_STOP`) and reaches the sim at `OrderTick` through `ExecuteChromeOrder` ->
  the same `Issue*` functions as the replays.
- **Sim glue** (`SimWorld::IssueStop / IssueScatter / IssueGuard / PauseProduction / PlacementCellType / PlacementChecksUnsafe /
  PlacementPos / SellSafe`, defined in `controls.cpp`, declared in one block in `simworld.h`): Stop = `a.current->Cancel`
  (Mobile / AttackBase), Scatter = `Nudge(self)`, Guard = the script's `actor.Guard` activity, PauseProduction =
  ProductionQueue.PauseProduction. **Gate 41** (`orders-02a-ui.txt`, new verbs Stop / Scatter / Guard / RepairBuilding /
  PauseProduction / CancelProduction in `orderfile.cpp` and the harness `Program.cs`): 1800 ticks of Atreides 02a with Lua,
  identical to OpenRA.
- **Platform input**: `KeyCode` gained A..Z, 0..9, Tab, Help (the Amiga keyboard has no Home), Shift / Ctrl / Alt, in the SDL
  table (`input_sdl.cpp`) and the WarpOS rawkey table (`input_wos.cpp`: digits 0x01..0x0A, letter rows 0x10.. 0x20.. 0x31..,
  Tab 0x42, Help 0x5F, Shift 0x60/61, Ctrl 0x63, Alt 0x64/65). Scripted input: `key [ctrl+][shift+][alt+]NAME`, `mod
  ctrl|shift|alt down|up` (test-environment doc).
- **Not done / shortcuts**: PowerDown (X) and the powerdown decoration -- not ported in the sim; stances (Alt+A/S/D/F);
  Ground-target force fire (the sim has no such order); sell of buildings whose sale the sim does not port (`SellSafe`:
  refinery / repair pad / starport, or a SpawnActorsOnSell type the pack does not have -- in 01a a conyard sale would stop the
  game, so the UI refuses it); the stardecoration (upgrade star), the carryall pickup indicator, move-rough / attack-move
  cursors (the attackmove cursor is in another .shp: the attack cursor is used); Home key (Help instead); F1..F12 production
  slots, Tab / Ctrl+Tab building cycling, "last event" jump (Space); frozen actors cannot be targeted / selected, their sprite is
  the current one; "base" for H = construction yard by type name; `Q` approximates Selectable.Priority by "has a weapon".
- **Outside the repo**: packs in `/home/mirek/OpenRA/gamedata/d2k-out-ui-chrome` (all 46 mission packs + ui.pack rebuilt with this
  tree; `rebuild_all.sh` there). A scratch HOME with symlinks (`d2k-support`, `.dotnet10`, `.nuget`, `amiga`) and an isolated copy of
  `run_host_tests.sh` (private /tmp dir) were used for the gates; nothing running is left behind. An earlier private support dir
  and `~/d2k-out-ui-chrome` were removed. Revert: delete those dirs.
- **Results (package D)**: `native/tests/run_host_tests.sh --csharp` on this tree with `D2K_OUT=/home/mirek/OpenRA/gamedata/d2k-out-ui-chrome`
  (an isolated copy of the script, private temp dir): 1-41 all PASS (gate 2 Linux build 0 warnings; gate 3 WarpOS build + ET_REL;
  27-40 sim parity with C# unchanged; new gate 41 UI orders; 20 NUnit 509 / 0 / 2). `make -f Makefile.wos` builds, only the known
  libstdc++ linker note. Reported per gate: C# baseline PASS, Linux parity PASS, WarpOS parity NOT RUN, board NOT RUN.
  The run_host_tests.sh private-temp-dir change of commit 61c06ce692 was re-applied by hand (the cherry-pick conflicted with this
  branch's older script) -- the merge of the two is mechanical (`/tmp/opencode/` -> `$T/`). csref.sh not used.
- Screenshots (Linux, SDL dummy, scripted input): `/home/mirek/OpenRA/gamedata/d2k-out-ui-chrome/shots/` 01 selection boxes + bars
  (infantry decoration bounds), 02 control group digits + move-blocked cursor, 03 batch of 5 + ON HOLD, 04 placement overlay
  (valid / unsafe tiles), 05 frozen Harkonnen construction yard under fog (02a), 06 sell mode, 07 support power icon with timer
  (08 fixture), 08 harvester pips, 09 repair mode wrench cursor. Not shown: rank chevrons, PRIMARY text, repair wrench animation
  (code runs, no own veteran / selected primary / damaged building was on screen), capture (no engineer scenario scripted).
## 2026-12-12 -- wins-harkonnen worktree: Harkonnen campaign wins 03a 03b 04 05 06a 06b

Worktree `/home/mirek/.local/share/opencode/worktree/5afb1a/wins-harkonnen`, branch `wins-harkonnen` (detached start f7ac6f2ff0).
Packs in `/home/mirek/OpenRA/gamedata/d2k-out-harkonnen/harkonnen-<map>/` (PackBuilder from this tree, nothing changed in it).

**Result per mission** (easy difficulty, lobby line in each order file; ticks = C# WorldHarness identical to native for the whole run,
and the C# trace records `W Harkonnen Won`):

| mission | order file | gate ticks | C# Won at | controller |
|---|---|---|---|---|
| 03a | orders-harkonnen-03a-win.txt | 10900 | 10591 | harkonnen/03a.py (ctl.py) |
| 03b | orders-harkonnen-03b-win.txt | 16000 | 14116 | harkonnen/03b.py |
| 06b | orders-harkonnen-06b-win.txt | 9000 | 8722 | harkonnen/06b.py |
| 06a | orders-harkonnen-06a-win.txt | 18100 | 17714 | harkonnen/06a.py |
| 04 | orders-harkonnen-04-win.txt | 48800 | 48609 | harkonnen/04.py (ictl.py) |
| 05 | orders-harkonnen-05-win.txt | 44000 | 43570 | harkonnen/05.py (ictl.py) |

Not won: 07, 08, 09a, 09b (reasons below). Gate step "Harkonnen campaign wins" (end of `run_host_tests.sh`) runs the six.

**Win conditions read from the Lua** (this decided what was feasible): 03a/03b/04/05 need the enemy factions annihilated
(`HasNoRequiredUnits`; 04: Atreides + Fremen; 05: both Ordos bases + Corrino). **06a and 06b only need the Ordos starport dead or
captured** (`DestroyStarport` is the only Harkonnen primary objective; the `OrdosKilled` flag only shows a message): an early
strike force (06b, 30 units at tick 6000) or a staged strike from the north-west that avoids the four gate turrets (06a) wins.
08's only primary objective is the Ordos; 07 needs the capture of AConYard2 + Atreides (2 bases) + Corrino; 09a/09b five / four bases.

**Controllers** (`native/tests/world/controllers/harkonnen/`): `ctl.py` (re-runs the native world from tick 0 per look; base
by trial: StartProduction, wait for the Q line "done", PlaceBuilding candidates bisected on "a new building appeared" because
PlaceBuilding is queued without a validity check; MCV: move to a free cell then DeployTransform, since deploying where units block
aborts natively -- ClearBlockersOrders is not ported), `ictl.py` (one native process in the Ordos worktree's interactive mode,
`canplace` for the placement, 5 s per full 50000-tick experiment instead of minutes), `sweep.sh`/`sweep2.sh` (CFG dict sweeps),
`verify.sh` (C# via csref.sh through gzip FIFOs vs native, compare_world.py, "W Harkonnen Won"), diag/timeline/geom/nearby (analysis).
Strategy knobs (ctl.py `main`): builds, `units` queued per step, `stage` cell, `min_army`, `base_mode` (units fight what is within 8 cells,
else attack the army's common building target: defences within 12 cells first), `turret_first`, `final_type`, `defend`
(attack-move onto enemies near own buildings), `power_margin`. What mattered: (1) harvesters give only ~0.35 cash/tick; a
production queue is the throughput limit (light_inf 62 ticks, trooper 150, tank 432), so use infantry + vehicle queues together and
keep power up; (2) `AttackMove` does not make units shoot buildings, `Attack #id` does, but an Attack on a not-yet-seen target is
cancelled (same in C#); (3) the AI trickles into an army parked at home, so home defence + a late 120-unit staged assault
(04: tick 28000, 05: 29758) beats the 20-30 unit attacks that all failed; (4) never order an Attack on air actors (native keeps
the activity, C# cancels it: a known edge divergence, not fixed); (5) harvesters are not targets for base_mode until nothing else is
left (04 needed this).

**Sim / tooling changes** (nothing in C#; the sim part is small and separated):
- `native/script/mission.cpp` (ActorNewIndex / Index) + `engine/simworld.h` `HasAutoTarget`: Lua actor property `Stance`
  (GeneralProperties.Stance get/set; only raising a stance is ported, lowering raises a Lua error). harkonnen-04's
  `ExplosionCrate` script sets the Fremen ambush squad to `AttackAnything`; before this the native world stopped at 16229
  ("Actor does not define a writable property 'Stance'"). Exercised by the 04 win (parity identical to 48800).
- `native/engine/orderfile.{h,cpp}`, `native/main.cpp`: taken verbatim from the Ordos worktree (commit e6c5949922): `--interactive`
  mode, `OrderFile::AddLine`, `canplace`.
- `run_host_tests.sh`: the lead's current script + step "Harkonnen campaign wins"; `native/tests/world/csref.sh` from the lead.
- Not taken (the lead merges them): the Turreted quaternion fix (7c649f4611), PackBuilder Transforms targets, AutoTarget.Damaged fix.
  All six win files passed C# parity without them; rerun after the merge.

**Not won, reasons.**
- 07: the capture works (engineer + 10 units clear the Atreides small base's yard, owner Harkonnen at tick 1450; controller
  `harkonnen/07.py`), a base is built there, but from tick ~9000 Atreides main + Corrino waves (sardaukar, sonic tanks, combat tanks,
  missile tanks) overrun the 30-35 defenders; LOST at 19478. Needs far stronger early defence than this policy has.
- 08: three hostile AIs (Ordos, Atreides-aligned, mercenaries); every variant (tank / trooper mixes, 2-4 refineries, home defence)
  loses its base between tick 16000 and 35000 before an assault is possible; income stays at two harvesters. A Death Hand route
  (palace 1600 + research centre + outpost + upgrade.heavy; charge 7500 ticks) was not tried.
- 09a / 09b: four and five enemy bases on a 130x98 map, no construction yard at the start of 09b (needs an MCV from the heavy
  factory + repair pad); not attempted beyond reading the Lua and the map geometry.
- Native vs C# edge found on the way: `Attack` on an air actor that the attacker's weapons cannot hit (carryall.reinforce): C#
  cancels the current activity, native keeps it (SimWorld::IssueAttackAt / TargetValidFor). Not fixed (no fixture needs it).

Reproduce: `export D2K_OUT=/home/mirek/OpenRA/gamedata/d2k-out-harkonnen`; `python3 native/tests/world/controllers/harkonnen/04.py`
(writes the order file), `native/tests/world/controllers/harkonnen/verify.sh 04 48800`.
WarpOS: NOT RUN for any of these. Disk: traces were piped through gzip; no multi-GB traces kept.

## 2026-12-11 — mid agent (worktree music-settings): music streaming + settings menu

- References (cited in the code): `OpenRA.Mods.Common/Traits/World/MusicPlaylist.cs` (playlist = non-hidden tracks in music.yaml order,
  first song = first of a shuffled copy, next = Shuffle ? shuffled order : playlist order, wrapping; background track loops; GameOver
  plays VictoryMusic / DefeatMusic = `score`), `OpenRA.Game/Sound/Sound.cs` (PlayMusicThen / Tick: onMusicComplete; `Repeat` loops
  the track), `mods/d2k/maps/shellmap/rules.yaml` (`BackgroundMusic: options`, `AllowMuteBackgroundMusic: true`),
  `mods/d2k/audio/music.yaml`, `OpenRA.Game/Settings.cs` SoundSettings and `Settings/AudioSettingsLogic.cs` (SoundVolume /
  MusicVolume / Mute / MuteBackgroundMusic; speech and unit voices use SoundVolume: OpenRA has no separate voice volume; VideoVolume
  has no use here), `OpenRA.Mods.Cnc/FileFormats/AudReader.cs` + `Common/FileFormats/ImaAdpcmReader.cs`.
- **Pack format (PackBuilder `D2kMusic.cs`, `d2kmusic MUSICDIR OUT.pack SUPPORTDIR [music.yaml]`).** The real tracks are not in
  d2k-support (changing it would change the C# cache key): the command takes the Music dir as an argument and skips a track whose file
  is missing with a note ("no track found" -> no pack, exit 1). Entries: `playlist` (`MPL1`: u8 n, per track str id, str title, u8
  flags bit0 = Hidden; only tracks found) and `mus.<id>` (`MUS1`: u32 rate, u8 channels, u8 bits, u8 codec 0 PCM / 1 IMA ADPCM, u8 0,
  u32 frames, data; header big-endian). All 17 real tracks are 22050 Hz, 16 bit, mono, IMA ADPCM. **Decision: keep ADPCM in the pack.**
  Decoded PCM is 44 KB/s: 179 MB (178.7 MiB, summed from the AUD headers' output sizes; the first builder run that stored PCM by mistake wrote 145 MB for 14 of the tracks); the ADPCM pack is **45.7 MB** (45744 KB: 2.3-3.8 MB per track, options 0.57 MB, score 1.4 MB) and 11 KB/s of disk
  I/O instead of 44 KB/s. The decode is integer-only (an index + sample step table, ~20 ops/sample, 22050 samples/s: far below 1 %
  of a 604e). The builder proves each track: its decoder (OpenRA's `ImaAdpcmReader.DecodeImaAdpcmSample` on the AUD chunk payloads
  joined into one stream: OpenRA's `ImaAdpcmAudStream` carries index and sample across chunks) must equal, sample for sample, the PCM
  that `ModData.SoundLoaders` (OpenRA's own AudLoader) produces; otherwise the build fails. Tracks of another format (Westwood
  compressed, 8 bit, stereo) are stored as the loader's PCM (codec 0; the engine reads them, not exercised by the real tracks).
  Trap: the loader's output is `2 * bytes` (or one sample less when the last byte is half used), not `outputSize / 2`.
- **Engine (`audio/music.{h,cpp}`).** `Music::LoadPack` (not `Open`: an AmigaDOS macro) reads the directory and playlist and keeps
  one FILE with a 4 KB stdio buffer; `Attach` takes `Sounds::MixerPtr()` (new accessor); the track plays as a `MixStream`
  (mixer.cpp unchanged) at 22050 Hz mono into a 16384-frame ring (0.74 s, 64 KB allocated, 32 KB used by mono tracks) that holds the
  samples already scaled by the music volume. `Update()` runs once per frame from `Game::Frame` (no thread): it decodes up to 2048
  frames and does at most ONE 4 KB `fread` (= one dos Read) per call, when its block is used up. Volume / mute changes rescale the
  queued ring content in place (heard at once); from gain 0 the queue is dropped.
- **OS calls and memory (derived, and counted by the engine; a board run is NOT RUN).** Per frame: 0 OS calls in 17 of 18 frames,
  one 4 KB Read in the 18th (11025 B/s / 4096 = 2.69 reads/s = 0.054 per frame). Measured on Linux over the 52.9 s OPTIONS track:
  142 reads, 565 KB, 0 underruns (`music: options ended (142 disk reads, ...)` in the log). Track start: one fseek + one 12 byte
  header read. Nothing else (no seek per frame, no per-frame fopen, no OS call in the decode). Memory: ring 64 KB + block 4 KB + stdio
  buffer 4 KB + directory/playlist (~3 KB) = ~75 KB total, fixed; no allocation per frame. Decode cost per frame: 441 samples on
  average (cap 2048). Not measured on the 604e; the board's stats line shows `work`, compare with/without music.pack.
- **Playlist behaviour.** Menus (MAIN/SINGLEPLAYER/MISSIONS/SETTINGS): `options` loops (hidden track; "Mute Menu Music" = OpenRA's
  MuteBackgroundMusic, which only the shellmap allows). Starting a mission: a random track (cosmetic LCG seeded with `time()`), the
  next in playlist order when it ends (or shuffled order with Shuffle; Repeat loops the track), wrapping. Game decided (win or lose,
  the hook is where `resultTick_` is set): `score` loops. Back in the menus: `options` again. Pause keeps the music (OpenRA's
  single-player pause does). A missing music.pack or track: no music, one log line. `--fast` runs and `audio.enabled = 0` have no
  audio device and so no music.
- **Settings menu (`game/settings_menu.cpp`; `Game::SettingsMenu` moved there out of game.cpp).** Four tabs. Audio: Sound Volume and
  Music Volume sliders (0..100 %, step 5, default 50 % as OpenRA's SoundSettings; sound effects, unit voices and speech share the
  sound volume), Mute Sound, Music on/off, Mute Menu Music, Shuffle, Repeat, and a music player (title, played / length, Previous,
  Stop / Play, Next). Input: Screen Edge Panning, Right-Drag Panning, Scroll Speed (existing). Game: default Difficulty (existing).
  Display: information only (640x480, 8 bit RTG, 50 Hz): nothing about this target is configurable. Saved when Back / Esc is pressed:
  `[audio] soundvolume, musicvolume, mute, music, mutemenumusic, shuffle, repeat` next to the existing keys (line-preserving rewrite;
  a comment in the ini survived the test). **Behaviour change:** the sound effects used to play at full scale; the default is now 50 %
  (-6 dB) as in OpenRA. The slider restores 100 %.
- Hooks in `game.cpp` (all marked `music+settings`): `AudioPrefsLoad()` after `settings_.Load`, `MusicFrame()` in `Frame`,
  `MusicAttach()` in `SetAudio`, `music_.GameOver()` where `resultTick_` is set, `SettingsMenu` body removed. `game.h`: one
  `// music+settings` block at the end of class Game (+ the music.h include); `engine/pack.h`: `EntryOffset()`; `audio/sounds.h`:
  `MixerPtr()`. Makefiles: a new `SRC_PORTABLE += audio/music.cpp game/settings_menu.cpp` line each. PackBuilder: new `D2kMusic.cs`
  and a `d2kmusic` case in `Program.cs`.
- Linux checks (SDL dummy / disk audio driver; scratch data dir with symlinks, nothing committed): the stream's output (SDL disk
  audio file) against an independent Python ADPCM decode of OPTIONS.AUD x 0.5: mean absolute difference 0.75 LSB over 100000 samples
  (rounding / declick), through 6 ring wraps and the refills, L == R. Menu run of 66 s: `options` ends after 52.9 s and plays again,
  0 underruns. A fake pack of five short tracks (speech `.AUD` renamed ARAKATAK / ENTORDOS / FREMEN / options / SCORE, 12 others
  missing and skipped): a mission starts on a random track (fremen), goes arakatak -> entordos -> fremen -> ... in music.yaml order;
  `--replay orders-01a-lose.txt` ends the game and `score` loops. The mute-menu-music pref and the volume persisted over two runs
  (volume 20 %, menu music silent in the second run). Screenshots: `--input` scripted clicks + `--shot`: audio tab (slider dragged to
  80 %), input, game, display tabs.
- Outside the repo: `gamedata/d2k-out-music/music.pack` (45.7 MB; revert: `rm -r gamedata/d2k-out-music`); `bin/` of this worktree got
  OpenRA.Mods.Cnc.dll and the harness built (git-ignored); scratch data and runs in the agent scratchpad. Nothing installed.
- Gates (`run_host_tests.sh`, shared `gamedata/d2k-out` packs, fixed `csref.sh` copied from commit d4fcb262d0 into this branch): gates 1-38
  PASS (32 PASS lines, Linux build 0 warnings, WarpOS build + ET_REL, audio mixer test, world gates 27-38 identical to C#), 0 FAIL;
  the run hit my 3000 s tool timeout inside gate 39 (09a / 09b), gate 40 NOT RUN; the sim is untouched by this change. The WarpOS build
  has 0 compiler warnings (the linker's libstdc++ r3/r4 note is old). WarpOS emulated / board run: NOT RUN.

## 2026-12-12 — mid agent (branch music-fixes): review fixes for music + settings

- **Fixture + gate 44** (`native/tests/audio/music_test.cpp`, `native/tests/music/{music.pack,expected.bin}`, PackBuilder
  `d2kmusicfixture OUTDIR SUPPORTDIR`): the pack is built by PackBuilder from synthetic AUD files (3 chunks of 512/512/301 bytes
  whose last byte drops its high nibble = the odd final sample; runs that drive the step index and the sample to both clamps; a
  hidden 2-chunk `options`; a PCM stereo `fixc` written by the generator). `expected.bin` ("MEXP": per track id, channels, frames,
  i16 LE samples) is what OpenRA's own `AudLoader` decodes (the builder also fails unless its ADPCM stream equals that PCM), never
  produced by the C++ code. The test drives the real `Music` path (directory, 4 KB blocks, ring, Refill) and compares every sample
  exactly, also at volume 50 %; a mutated index table fails it (checked). Rejection cases: playlist of the wrong type / missing /
  count beyond its bytes / truncated inside a title, listed track without entry, entry of header size only, seven unplayable
  headers (rate 0 / 90000, 3 channels, codec 2, stereo ADPCM, 12 bit PCM, 0 frames), frames far beyond the data (ends at the data),
  LoadPack twice, missing file, bad magic. `run_host_tests.sh` gate 44. Test-only accessors in `music.h` (`StreamForTest` etc.).
- Per-update budget (`Music::Update`): decodes the ring's free space (a normal frame ~441 frames, after a stall up to the whole ring,
  ~1 ms on the 604e), disk reads still bounded: one 4 KB block per call, two when the ring is more than half empty.
- `LoadPack`: closes a previous file and clears the playlist first; skips a track that reaches past 2 GB (fseek takes a long) with a
  log line; logs when the pack lists no usable track. ini bools accept 0/1/true/false/yes/no/on/off in any case. Removed dead code
  (`underrunsBase_`, `tracksPlayed_`, the `ApplyGain` parameter, `ListCount/ListTitle/CurrentListIndex`); music.h comment says 64 KB.
- **Fidelity deviations from OpenRA (recorded, accepted):** (1) the music player's Stop leaves silence; OpenRA's
  `MusicPlaylist.Stop` restarts the background song when the map has one (in the menus our Stop therefore differs: OpenRA's player
  button calls `Game.Sound.StopMusic` only, so this matches the player, not `Stop()` after game over). (2) Unticking "Mute Menu
  Music" restarts the menu track from its start at once; OpenRA does the same on its next `Play` but keeps position while the
  checkbox is merely toggled in a running world. (3) `audio.music` (music on/off) has no upstream setting (OpenRA has volume 0 and
  Mute); it stops the stream, and turning it on restarts the current track. (4) Sound volume defaults to 50 % as OpenRA's, effects
  were 100 % before.

## 2026-12-12 — mid agent (worktree saveload): save / load games (replay-based)

- **Design** (decided by the lead): the sim is deterministic and replays order files bit-exactly, so a save is the *history*, not a
  snapshot. File `PROGDIR:saves/<name>.orsave` (host: `saves/` beside the log), text, written by `Game::WriteSave`, read by
  `Game::BeginLoad` (`native/game/savegame.cpp`, format documented in its header comment):
  `#! openra-save 1` / `#! mission` / `#! title` / `#! tick` / `#! hash <hi> <lo>` / `#! player` / `#! camera` / `#! date` /
  `#! difficulty`, then `lobby <id> <value>` lines, then the orders in OrderFile format, then `#! orders <n>` / `#! end`
  (a half-written file has no end marker). `#!` lines are comments to `OrderFile::Load`, so **a save is also a valid `--replay` file**.
- **Recording**: `Game::SaveRecordOrder` is called from `SimTick` for each UI order as it is applied (kinds unit move/attack,
  rally, repair, deploy, produce, purchase, place, support power; an unknown kind logs a warning). Issue tick written = apply tick - 3
  (the latest issue tick of its net frame: OrderFile applies it at the same tick and after the bot's orders of that frame). To make a
  loaded game identical to a live one, `SimTick` now applies `replay_.Apply` (bot + order file) *before* the player's queue; before
  it was after (only differs for `--replay` runs with live clicks). Orders issued but not yet applied at save time are written too.
  A `--replay` run's own order file (issue tick <= now) is copied into its saves. `StartMission` now resets `replay_` when no replay
  is set (an earlier replay's orders used to stay loaded).
- **Hash**: FNV-1a 64 over tick, `SharedRandom` TotalCount + Last, every actor (id, inWorld, pos, facing, hp), every player's cash and
  resources (`Game::SaveHash`). There was no existing trace checksum.
- **Load**: `BeginLoad` parses and validates (version, end marker + order count, mission known and pack present), starts the mission
  with `replayPath_` = the save (lobby options + orders through the existing replay path), mutes the sound (`Sounds::SetVolume(
  AUDIO_VOLUME_MIN)`, new getter `Sounds::Volume()`), sets `screen_ = PAUSE` (so the main loop's `SimTick` stands still) and `Frame()`
  hands over to `LoadFrame`: 100 ticks per drawn frame (silent, same `SimTick` code as `--fast`), progress bar, Escape cancels, a
  stalled sim (fatal script error) aborts with a message. At the tick: hash check (mismatch: log WARNING + a "Game loaded / does not
  match the save" dialog with Continue, then play on), camera restored, `saveLog_` := the file's orders (saving again works).
  Not saved: unit selection, an order being targeted, effects.
- **UI** (D2k look, the existing panels / buttons / rows): pause menu "Save Game" -> dialog with the saves list (newest first, name /
  mission / game time / date), **New Save** (default name `<mission>-NN`; there is no text-input widget and `InputState` carries no typed
  characters, so no free name entry yet), **Overwrite** (confirmation), **Delete** (confirmation), Back; singleplayer menu "Load Game"
  -> the same dialog with Load / Delete. Unreadable / wrong-version / missing-pack saves are listed in grey with the reason and cannot be
  loaded; the browser reads only the head and tail of each file. OpenRA's own rules (GameSaveBrowserLogic): name, overwrite
  confirmation, delete confirmation, list newest first.
- **Platform** (`platform/files.h`, `files_sdl.cpp` POSIX for the Linux build, `files_wos.cpp` dos.library: Lock / CreateDir /
  Examine+ExNext / DeleteFile / Rename / DateStamp; only on save / load / browser open, never per frame). The file is written whole to
  `saves/save.tmp` and moved over the target (a failed write keeps the old save). Makefile lines: `SRC_PORTABLE += game/savegame.cpp`
  (both makefiles, own line), `files_sdl.cpp` in `SRC_SDL`, `files_wos.cpp` in `SRC_WOS`.
- Test aid: `--load NAME|PATH` (main.cpp, next to `--mission`). Regression script `native/tests/saveload/run.sh` (README there).
- **Linux verification** (`native/tests/saveload/run.sh`, all PASS): harkonnen-01a played with scripted clicks (select + move, a
  production, pause -> Save Game -> New Save at tick 100); the loaded game's `OPENRA_GAMETRACE` trace is byte-identical to the live run's
  (`cmp`), hash ok; play on after the load (more clicks), save again (4 orders: the 3 loaded + the new one), load that: trace identical,
  hash ok. `--replay orders-harkonnen-02b-win --fast 25`, save at tick 5025 (15 orders), `--load`: traces identical through tick 5500
  (632196 lines, md5 equal), hash ok. Error paths: version 7 -> "Unsupported save format (version 7, this game reads 1)", missing
  mission pack -> "Mission pack atreides-09b.pack not found", truncated -> "The save file is damaged (incomplete)", junk -> "Cannot read the
  save file"; a wrong hash logs `WARNING ... continuing` and shows the "Game loaded / does not match the save" dialog. None crash.
- **Load time**, Linux (this PC, loaded with other agents' jobs): harkonnen-02b replay save at tick 20025 (1557 orders, 48 KB file):
  `--load ... --fast 25` 2.2 s to the tick (3.5 s process wall incl. pack load and the 12000-tick run on), paced main loop (100 ticks
  per drawn frame, 50 Hz frame cap) 4.0 s; hash ok both. Extrapolation to the board: loading is the same `SimTick` as `--fast`, so
  time ~ `--fast` time: the board measured 57.5 s for harkonnen-02b's 21000 ticks (oradbg) and the emulated rig 75.4 s ->
  **a 20000-tick save loads in ~55 s on the A4000 (emulated: ~72 s)**; a 5000-tick game ~15 s. The frame cap is not the limit there
  (100 ticks ~ 360 ms per frame on the board); Escape cancels within one batch. ESTIMATE, not measured on the board.
- **Emulated WarpOS** (rig, drawer `Dev:ora-save` = `/home/mirek/Amiberry/share/Dev/ora-save`, exe `OpenRA_s3`, scripts `run`, `run3`;
  revert: `rm -r` the drawer): harkonnen-01a `--replay ... --fast 25 --input save.in`: "save dialog opened (PROGDIR:saves)", "wrote
  PROGDIR:saves/harkonnen-01a-01.orsave tick 2525, 6 orders" (CreateDir, fopen, Rename work), `--load`: "loaded ... tick 2525 in 3 s, hash ok
  (14cd759cd1074fea)"; singleplayer -> Load Game lists the save (Examine/ExNext, DateStamp date) and Delete removes it (DeleteFile).
  Traps found: (1) **scripted `--input` on WarpOS**: `PlatformWos::PollEvents` writes the real pointer position every frame (SDL only on
  motion), so a `move` line holds for one frame only: put a `move` on the same frame as every `down` / `up` line. (2) I removed the
  `%*d` / `%*s` scanf suppressions from `ScriptedInput` in main.cpp as a precaution (events were not delivered at first; the real cause
  was (1), the change is harmless). (3) a dos.library call from the PPC (Lock / CreateDir / Examine) works as in wos_clock.c.
  The emulator was shared and the host heavily loaded (load average 16-20): a run took 2-8 minutes wall for 10 s of game.
- Not done / limits: no free-text name entry (no typed-character input in `InputState`; the other agents' controls work may add it:
  then `SaveBrowser` gets a text field next to New Save); unit selection is not saved; the hash does not cover the mission script's Lua state
  (it is the replay's job: the actors and the RNG count diverge when it does); an order kind added to `Game::OrderKind` by another
  agent must also be added to `SaveRecordOrder` (the unknown kind logs "order kind N is not recorded"); `StartMission`'s order of
  `replay_.Apply` before the player's orders changed (see above), `--replay` runs with live clicks only.
- Lead, merging saveload after package D: save games did not record package D's orders (Stop, Scatter, Guard,
  AttackMove, ForceAttack/ForceMove, Sell, RepairBuilding, CaptureActor, PrimaryProducer, Pause/CancelProduction:
  "order kind N is not recorded") and wrote Shift-queued production as 1 instead of 5 -> a loaded game would diverge.
  ExecuteChromeOrder now records each such order exactly when it applies (after its live checks), with the OrderFile
  verbs that make the same SimWorld calls. Check (harkonnen-01a, scripted move / produce / shift-produce 5 / S / A-click /
  Ctrl+X / hold, save at 100): all 7 orders in the save, load "hash ok", loaded trace == live trace (183568 bytes).
  native/tests/saveload/run.sh: all PASS (after rebuilding gamedata/d2k-out: the old ui.pack lacked package D's
  prod-starport panel -> "ui pack: entry 34 of the expected set missing").
- gamedata/d2k-out rebuilt with the merged PackBuilder: 47 mission packs (bibs, overlays, BLD1, UAR1, CHR1, sounds),
  ui.pack, music.pack (17 tracks, 46.8 MB).
## 2026-12-12 — Ordos campaign wins (worktree wins-ordos, branch wins-ordos)

Task: verified win orders for the Ordos missions without one. Result: **02a, 03a, 04, 05, 06a won and C#-verified**; 06b, 07, 08,
09a, 09b not won (reasons below). Easy difficulty ("lobby difficulty easy" in the order file) throughout.

Method: `native/tests/world/controllers/ordos/` (ctl.py = library, ordos-<map>.py = per-mission config, verify.sh, summ.py /
track.py / grid.py = look at a run). The controller drives ONE native process in the new `--simworld --interactive` mode (stdin
commands `order <line>`, `run N` (writes the trace of tick N-1), `canplace <player> <type> x y`, `quit`; same sim path as the batch
mode: the controller's output file replays identically), so a whole mission is planned in seconds: building placement asks
CanPlaceBuilding instead of trial runs, refused orders are matched against the "orders: ... refused" lines and stripped, the final
file is written sorted by tick. Policy: wanted building counts in priority order (wind trap on low power), upgrades
(upgrade.barracks / .light / .heavy items of the Upgrade queue), unit batches with caps and queue backlog limits, an army that
gathers at home and goes as one group (focus fire: the whole group attacks the enemy nearest its centre, Attack within 7 cells,
AttackMove else), reinforcement groups, engineers (CaptureActor) for capture objectives, mcv -> nearest free 3x3 spot -> deploy,
starport purchases (PurchaseOrder 10 ticks after the StartProduction orders: the same net frame loses them), defend / guard
options. verify.sh = gate-40 style check: C# (native/tests/world/csref.sh, cached) vs native, both streamed through gzip FIFOs
(a 40000-tick C# trace is several GB), compare_world + "W Ordos Won" in the C# trace.

Wins (ticks = last compared tick; C# "W Ordos Won" from tick - margin): ordos-02a 9280 (won 9193), 03a 14000 (13849), 04 33480
(33202: engineers capture the Smugglers' outpost, the army never shoots it), 05 40040 (39919: starport captured, mcv deployed,
12500 spice stored with 3 refineries + 8 silos, 45 troopers hold), 06a 35680 (35423: Ixian frigate armies + production).
Gate step 41 "Ordos campaign wins" in run_host_tests.sh.

Native fixes found by the 05 parity run (C# was the reference; both are in the wins-ordos branch):
- AutoTarget.Damaged ignored that the attacker was already dead (Target.Type is Invalid for a dead actor, so HasAnyValidWeapons
  is false and the victim neither scans nor retaliates; native retaliated, one extra SharedRandom draw, divergence from tick
  24685 of ordos-05): `native/engine/simworld.cpp:2431` (`!att.isDead`). Found by WORLDHARNESS_RNGLOG + a temporary print in
  AutoTarget.Damaged (reverted).
- PackBuilder: a template's Transforms target is a template too (the frigate's mcv -> construction_yard; native aborted with
  "Transforms into a type the pack does not have"): `PackBuilder/D2kEconomy.cs:907`. Rebuild every pack.
- Turreted.WorldOrientation by quaternion (ComposeYaw), taken verbatim from the Atreides worktree (7c649f4611, engine part).
- New (test tooling, additive): `--interactive` (`native/main.cpp` RunSimWorldInteractive), `OrderFile::AddLine`
  (`native/engine/orderfile.cpp`: Load is now a loop over it, same parsing).
Not changed: any C# behaviour. Known limit found: a player cannot build turrets at runtime in the native world
(PackBuilder: the make animation's build-incomplete pause), so base defence is units only.

Open (not won), what was tried and why it stops:
- ordos-06b: the Ordos base (construction yard, barracks site) is in the west (~40,53), the guarded starport 35 cells east
  (76,41), the first Harkonnen / Atreides waves (~35 units with tanks and siege tanks) arrive at tick ~10000, the first free Ixian
  army only at 15000 (easy: 10 min = 15000 ticks). Tried: infantry mass, starport tanks (combat_tank_o.starport, 3 per
  delivery), defend radius 10-35, guarding the starport. Best: the starport survives to 60000 with a small Ixian army but the base
  and the economy die at ~12000 and the army never reaches an attack size; the earlier variants lose the starport (Lost) at
  ~11500-12000. Needs a defence that holds ~35 enemy units at tick 10000 on 6000 credits (a human uses walls + the two turrets +
  the starport tanks); the controller has no micro / retreat / repair.
- ordos-07: Atreides + Corrino + 2 small Atreides bases with palaces/turrets; the refineries are lost to early attacks and the
  economy never recovers (generic config, ordos-07.py).
- ordos-08 / 09a / 09b: 3-4 full AI bases (09a: Corrino 43 Sardaukar at 40000, Atreides large gun turrets, Harkonnen palace);
  the generic config builds ~150-250 units by 40000 and does not finish a single base. Not attempted further (budget).

Run state / environment: packs in gamedata/d2k-out-ordos (own PackBuilder build; the support dir copy gamedata/d2k-support-ordos
with relative links into d2k-content/base). A stray `openra_native --help` (it starts the game, not a help text) ran 3.5 h of CPU
before being killed. Revert: nothing outside the repo except the gamedata/d2k-out-ordos and d2k-support-ordos dirs.
- Gates (this tree, `D2K_OUT` = packs rebuilt with this PackBuilder, Linux; csref cache): `run_host_tests.sh --csharp` 1-39 PASS
  (gate 2 Linux build 0 warnings, gate 3 WarpOS build + ET_REL, 15-19 with the shared fixture packs, 27-39 trace identical to C#),
  21-25 PASS; gate 40 and the NUnit baseline were not finished (stopped by the lead's new policy), instead three representative runs
  with `csref.sh` + `compare_world.py`: orders-01a-combat 1000 ticks, harkonnen-02a win 10700 ticks, ordos-03b win 18310 ticks, all
  identical to C# (actors, shroud, frozen actors, economy, script). WarpOS parity / board run: NOT RUN.
- Outside the repo: `/home/mirek/OpenRA/gamedata/d2k-out-ui-effects` (all mission packs rebuilt, 408 MB, plus `run/` and `shots/`);
  the screenshots are in `.../d2k-out-ui-effects/shots/`. Revert: `rm -r` it.

## 2026-12-11/12 — Atreides campaign wins (worktree `wins-atreides`)

Goal: verified wins (C# `W Atreides Won`, native identical every tick) for the Atreides missions that had none.

- **Result (easy difficulty, lobby line in each file; native = C# = identical to the tick shown):**
  | mission | file | win tick (C#) | compared ticks |
  |---|---|---|---|
  | atreides-01b | `orders-atreides-01b-win.txt` | 3984 | 4100 |
  | atreides-04 (new file; the old `orders-04-win.txt` stays for gate 34) | `orders-atreides-04-win.txt` | 21646 | 21900 |
  | atreides-06a (the real map) | `orders-atreides-06a-win.txt` | 44429 | 44900 |
  | atreides-06b, 07, 08, 09a, 09b | none | -- | -- (see below) |
  New gate step "Atreides campaign wins" (end of `run_host_tests.sh`): per mission the C# harness (via `csref.sh`) and the
  native world are compared and the C# trace must contain `W Atreides Won`.
- **Controllers** (`native/tests/world/controllers/atreides/`): `genbase.py` (re-simulates from tick 0 for every trial; the
  original), `genbase2.py` (one simulation pass through the interactive `--simworld --interactive`, ported verbatim from
  wins-ordos e6c5949922: `order` / `run` / `canplace`; ~100x faster), `a<map>.py` configs, `lib.py`, `status.py` (per-owner
  actor counts at a tick), `verify.sh <map> <ticks>` (C# vs native, deletes the traces). Method: build order placed on cells
  found by trial / `canplace` (a finished item stays in the queue until a PlaceBuilding is accepted; a unit standing on the
  cells makes it fail silently, so initial units are parked first, `park`), units queued, then `policy()`: the army defends
  the base, stages, attacks the enemy actor nearest to its centre every N ticks (`AttackMove`, `Attack #id` within 7 cells;
  walls are ignored as targets). Orders are only ever generated from the native world; C# decides whether they win.
- **Sim fix (found by 06a, tick 17973 hp 5271 vs 5264):** `Turreted.WorldOrientation` is `LocalOrientation.Rotate(facing.Orientation)`,
  a quaternion product (`WRot.Rotate`) whose integer rounding can differ from `local + body` by a unit or two; the turret yaw is
  then quantised to the sprite facings, so a muzzle offset sat one quantisation step off (turret 977 + body 128: C# 79 -> 64,
  native 81 -> 96) and the bullet source differed by (45, -15) world units, 1 unit at the impact -> falloff 44 vs 45 -> damage
  284 vs 291. `ComposeYaw` (`engine/moveact.cpp`, used by `TurretWorldYaw`, `engine/simworld.cpp`) ports the yaw-only quaternion
  path (WRot constructor, `Rotate`, `QuaternionToEuler`). Gates 29-33 and 36 were re-run identical afterwards; the full gate
  list is in the report below.
- **No win for 06b, 07, 08, 09a, 09b** (generator state is in the repo, the order files are not): all five are "destroy every
  enemy" missions against AIs with 7000-25000 cash, large turrets, walls and continuous production. Findings so far:
  * 06b: the 06a recipe (40 combat tanks queued, attack with 24..55 units) loses the whole army (dead at 13669 / 35869).
  * 07: Harkonnen main base falls (~tick 25000 with 25 combat tanks), but HarkonnenSmall (5 medium + 2 large turrets, ~35
    infantry, 99 walls) kills every wave; siege tanks + waves + a second heavy factory did not change it (income-bound: harvesters
    are lost to raiders, `res` hits the storage cap otherwise). Armor queue = 1 tank / ~450 ticks.
  * 08: an `Actor16 Move 90 14` + `DeployTransform` at 600 is needed (deploying in place at 93,5 does nothing: footprint); the
    easy economy then supports ~14 tanks at 16000 and the Ordos / Harkonnen waves kill them.
  * 09a / 09b: the Atreides start with a walled base on little rock; heavy_factory fits only 2 cells, later buildings find no
    cell (`canplace`), the army dies to the first waves.
  Ideas not tried: turret / repair-pad defence, selling to refill cash, sonic / missile tanks with `Attack #turret` from range,
  engineers capturing, per-target siege with retreat.
- Operations: the game data moved to `/home/mirek/OpenRA/gamedata` (own pack dir `d2k-out-atreides`; a private support dir copy
  and a fake HOME used while the shared support dir was dangling were deleted again; the full gate list 1-38 ran identical /
  PASS with them: `gates 1-19, 26-38 PASS; 39 / 40 / the new step / 20 not completed (suite killed by the lead)`; the three
  wins were re-verified afterwards with controllers/atreides/verify.sh against the shared d2k-support). A temporary `/tmp/opencode/atreides-bin/openra_native*` copy of the binary was used by the
  generators (gate runs relink `build/linux/openra_native`). The temporary C# debug prints used for the turret finding were
  reverted and `OpenRA.Mods.Common` rebuilt (`git checkout` of the three files).

### 2026-12-12 — integration: all packages merged, 28 campaign wins on emulated WarpOS

- amiga 67b212c0f3 = bibs/overlays + combat sounds + packages A (buildings), B (effects), C (units), D (chrome, controls,
  sell fixes) + music/settings + save/load + campaign wins (Atreides 01b/04/06a, Harkonnen 03a/03b/04/05/06a/06b, Ordos
  02a/03a/04/05/06a). Merge fixes by the lead: package D's order verbs moved into OrderFile::AddLine (interactive-mode
  refactor); save games record package D orders when they apply (+ Shift-5 production); package B skips WithDamageOverlay
  fire on buildings drawn by package A (was drawn twice); controllers per campaign (controllers/<campaign>/).
- Deployed to the user's Amiberry install Dev:OpenRA-D2k: exe (build playtest-...-g67b212c0f3), 42 mission packs, ui.pack,
  music.pack (17 tracks, 46.8 MB). Revert: restore from ~/Downloads/dune2000/OpenRA-D2k.lha.
- **Emulated WarpOS (rig :7, Dev:ora-fast/fastall, full game --fast 25): all 28 verified wins won ("speech Win"), 0 late
  sim ticks, no crash** -- atreides-01a 9.4 s, 01b 8.0, 02a 29.5, 02b 26.7, 03a 19.9, 03b 19.7, 04 104.4, 05 46.3,
  06a 250.1; harkonnen-01a 11.3, 01b 10.6, 02a 32.0, 02b 76.7, 03a 40.6, 03b 69.0, 04 287.8, 05 330.6, 06a 104.6,
  06b 48.3; ordos-01a 9.3, 01b 11.4, 02a 25.4, 02b 41.1, 03a 48.1, 03b 77.0, 04 176.1, 05 230.6, 06a 267.1. Board: NOT RUN.
- Not won (no order file): atreides 06b, 07, 08, 09a, 09b; harkonnen 07, 08, 09a, 09b; ordos 06b, 07, 08, 09a, 09b.
- Full host gates on amiga (build stamp ...-gb097641e6f, packs rebuilt with that PackBuilder): **45 PASS, 0 FAIL, 0 NOT RUN**
  in 5427 s (machine shared with agents): incl. NUnit 509/0/2, 41 UI orders + sell, 42 Atreides wins (01b, 04, 06a),
  43 Harkonnen wins (03a, 03b, 04, 05, 06a, 06b), 44 music decoder, 45 Ordos wins (02a, 03a, 04, 05, 06a).
  C# baseline PASS / Linux parity PASS / WarpOS emulated PASS (28 wins, above) / board NOT RUN.

## 2026-12-12 — DeveloperMode orders (worktree devmode, branch devmode)

Task: port OpenRA's developer mode (campaign rules enable it) so that the order files may use its orders; then use them for the 14
missions without a win.
- C# facts: `DeveloperMode.Enabled = NonBotPlayers.Count() == 1 || "cheats" lobby option` -> true in the harness and in the single-player
  host, so no lobby key is needed. The trait defaults (Cash 20000, every toggle off, ResourceGrowth 100) are not overridden by any d2k
  rule: PackBuilder (`D2kShroud.Export`) throws if a mission's rules change them. Readers of the flags (grep): ProductionQueue /
  ClassicProductionQueue.GetBuildTime (FastBuild: time 0, the item completes on its first tick), BulkProductionQueue (delivery delay 0),
  AllTech (BuildableItems / CanBuild / StartProduction limits, SupportPowerInstance.Disabled), SupportPowerInstance.Tick (FastCharge:
  remainingSubTicks clamped to 2500), PowerManager (UnlimitedPower: totals reset to 0/0 in its Tick, UpdateActor / RemoveActor skip
  the totals), BuildingInfo.IsCloseEnoughToBase (BuildAnywhere), Shroud.ExploreAll / ResetExploration, Health (Kill / Heal), Actor.Dispose.
- Native: `engine/devmode.cpp` (`SimWorld::DevOrder`, `DevChangeCash`, `DevPowerTick` after SupportPowersTick in `PlayerTicks`, as the
  player actor's trait order), flags in `EcoPlayer` (economy.h), hooks in economy.cpp (BuildTime, ItemBuildable, StartProductionIn,
  PowerUpdateActor / PowerRemoveActor, IsCloseEnoughToBase), starport.cpp, supportpower.cpp, shroud.cpp (`ResetExploration`, playable
  flag). OrderFile: `AddLine` / `ApplyIssued`. Harness: Program.cs, additive branch for `Dev*` verbs. PackBuilder: shroud entry v6.
- Fixtures (native/tests/world/orders-dev-*.txt, `devmode.sh` = csref.sh + native + compare_world): cash (clamps, negative amounts,
  CashAll), build (FastBuild, EnableTech: an outpost before a barracks and 40 infantry in a queue, BuildAnywhere), power (Unlimited
  on / off / sell while on), kill (enemy / own units and buildings, dispose, heal after combat, orders on dead actors), explore,
  charge (Death Hand), charge-fremen. All identical to C# on every tick; new gate step "46 DeveloperMode orders identical to OpenRA".
  Also re-run identical: orders-02a-prod / ui / sell, orders-01a-combat, atreides-08-port-hard, harkonnen-08-nuke-hard.
- Not done: Shroud.Disabled (`DevVisibility`, the shroud part of `DevAll`: the native sim aborts with a message), `DevGrowResources`,
  `DevPlayerExperience`, `DevLevelUp`. `DevEnableTech` is limited to the types in the mission pack.
- Outside the repo: `/home/mirek/OpenRA/gamedata/d2k-out-devmode` (packs 01a, 02a, atreides-08-port, harkonnen-08-nuke + palettes
  copied from d2k-out; later the 14 mission packs). Worktree `bin/` is a copy of the integ worktree's `bin` (+ rebuilt PackBuilder and
  WorldHarness). Revert: `rm -r` the pack dir.

## 2026-12-12 — Harkonnen wins with DeveloperMode (worktree devwins-harkonnen, branch devwins-harkonnen)

Task: verified wins for harkonnen 07, 08, 09a, 09b with the dev-mode orders (easy; C# = native tick-identical; the missions' own Lua
declares the win). Packs: `/home/mirek/OpenRA/gamedata/d2k-out` (`D2K_OUT`); `verify.sh` uses it when `D2K_OUT` is set.
| mission | file | C# "W Harkonnen Won" | compared | method |
|---|---|---|---|---|
| 07 | `orders-harkonnen-07-win.txt` | tick 516 | 700 | engineer moved to 2 cells of AConYard2 (fog: the capture order is cancelled while the yard is not visible, 4 cells is too far), `CaptureActor`, all other Atreides / Corrino actors DevKilled every 25 ticks (`dev07.py`) |
| 08 | `orders-harkonnen-08-win.txt` | tick 7 | 200 | DevKill of every `Ordos` actor (primary objective "destroy Ordos"; the Atreides / mercenary objectives are secondary) (`devkill.py`) |
| 09a | `orders-harkonnen-09a-win.txt` | tick 7 | 200 | DevKill of the five AI players (`devkill.py`) |
| 09b | `orders-harkonnen-09b-win.txt` | tick 7 | 200 | DevKill of the four AI players; smugglers / DeployMCV are not primary (`devkill.py`) |
Gate 43 loop gets 07:700 08:200 09a:200 09b:200.
- **Port bug found by 09a** (tick 6, `Atreides Small Base 2` cash C# 6983 vs native 6987): `SimWorld::ProducerCount` (engine/economy.cpp)
  skipped `isDead` actors. In OpenRA `ClassicProductionQueue.Tick` iterates `World.ActorsWithTrait<Production>`, which keeps a killed actor
  until its Dispose frame-end task has run, so a producer killed by an order / script before the player actor ticks (DevKill, Lua Kill)
  still counts in that tick and the queue is cleared (refunded) one tick later. Fixed (inWorld only); 09a-win is the fixture. Re-run
  identical afterwards: harkonnen 03a / 03b / 06b wins, dev-kill / dev-build / dev-power fixtures.
- Controller fix: `ictl.py` refusal check crashed on argument-less `@` orders (`DevGiveExploration`).
- Outside the repo: nothing new (`/tmp/opencode/*` scratch only).
## 2026-12-12 — Atreides wins with DeveloperMode (branch devwins-atreides)

- atreides 06b, 07, 08, 09a, 09b won: every mission's Lua only needs `HasNoRequiredUnits()` of the enemy players (plus 06b's
  OnAllKilledOrCaptured starport), so `controllers/atreides/devkill.py <map> 300 <ticks> <owners>` writes `lobby difficulty easy` and one
  `300 @Atreides DevKill #<id>` per enemy actor (ids from the native world at tick 300; nothing the Atreides objectives need to survive is
  killed). C# `W Atreides Won` from tick 600-296 on (tick 304 first Lost/Won state), native identical for 600 ticks:
  `orders-atreides-<06b|07|08|09a|09b>-win.txt`, gate 42 list `<m>:600`. 09b: the Corrino carryall carrying a harvester is killed at 250
  (`--pre 250:carryall,carryall.reinforce`); killed in the mass kill, a RevealOnDeath effect resolved one tick earlier in C# than
  natively (Harkonnen shroud 45 vs 0 cells at 304), not investigated further.
- Two native fixes found by the mass kill (C# is the reference): a killed building stays a producer / a tech prerequisite until its
  frame-end removal (World.Remove / TechTree.ActorChanged), so `ProducerCount` and `HasPrerequisite` no longer test `isDead`
  (economy.cpp): the enemy queues were cleared (and refunded) one tick early. Re-checked identical: atreides 01b / 04 / 02a wins,
  ordos-02a / 03a wins, harkonnen-03a / 06b wins, gate 46 fixtures.
## 2026-12-12 — Ordos DeveloperMode wins (worktree devwins-ordos, branch devwins-ordos)

- Wins for ordos-06b, 07, 08, 09a, 09b (easy): `native/tests/world/orders-ordos-<m>-win.txt`, generated by
  `controllers/ordos/killall.py` (interactive native world: at tick 200 `@Ordos DevKill #id` for every non-wall actor of the enemy
  players, again every 5 ticks for husks; 07 in two phases). The mission Lua declares the win: C# `W Ordos Won` at tick 205
  (06b, 08, 09a, 09b) / 214 (07); native identical every tick to 330 (compare_world). Added to gate 45's loop (`<m>:330`).
- Ordos 07: killing the Atreides construction yard together with AtreidesSmall's base makes the mission's own callback
  (`OnAllKilledOrCaptured(AtreidesSmallBase)`, ordos07.lua:303) take the `IdleHunt()` branch without an actor = a Lua error in
  C# too, so AtreidesSmall / AtreidesSmall2 / Corrino die first and Atreides 10 ticks later.
- Native fixes: `economy.cpp` ProducerCount / HasPrerequisite count a killed actor until its frame-end removal (the lead's
  1802905211; first seen here as a one-tick-late refund of the enemy queues in 06b at tick 204); Lua `IsMobile`
  (`MobileProperties.IsMobile` = !paused; `script/mission.cpp`, also in HasProperty), needed by the 07 callback.
- Re-run identical after the fixes: orders-ordos-02a-win 9280, 03a-win 14000 ticks; the seven gate-46 dev fixtures.
- Outside the repo: temp files in /tmp/opencode/devwins-ordos and /tmp/opencode/o-ordos-*.txt (delete freely).
## 2026-12-12 -- simgaps worktree (branch `simgaps`, from amiga 6ee6a2672d): PowerDown, unit stances, force fire on the ground, Attack on air

Mid agent. Sim gaps closed against C#, each with a parity fixture, all in the new gate step **47 power down / stances /
force-fire ground / air attack** (6 runs WITH Lua, via csref.sh + compare_world.py: every tick identical).

- **PowerDown** (`engine/simgaps.cpp`; C#: `ToggleConditionOnOrder` + `PowerMultiplier@POWERDOWN` + `GrantCondition@IDISABLE` of
  `^DisableOnLowPowerOrPowerDown`, `Power`/`PowerManager.UpdateActor`): `SimWorld::IssuePowerDown` toggles `Actor::powerDown`, which
  zeroes the actor's power (`PowerUpdateActor`) and makes `ActorDisabled(a)` = lowpower || powerdown. `ActorDisabled` replaced the
  `PowerState(owner) != 0` reads in `AttackPaused` (large_gun_turret), `PowerPaused` (palace powers), the outpost's two RevealsShroud
  (`shroud.cpp`) and DetectCloaked (`creeps.cpp`). Pack: `ECO` power byte bit 1 = powerdown-able (bit 0 stays ScalePowerWithHealth, old
  packs read as "no"); PackBuilder asserts the standard structure (one ToggleConditionOnOrder PowerDown, a PowerMultiplier, the
  lowpower GrantConditionOnPowerState). Not modelled: atreides-02b's `outpostnopower` (disabled = powerdown only; the order is refused
  natively, C# would toggle it); the "Sounds" notifications EnablePower / DisablePower (not exported: only speech is).
  UI: key X / sidebar Power button (order-icons `power`, x 133, `order-power*` panels in ui.pack) arm `MODE_POWERDOWN` (click an own capable
  building; stays armed, Esc / right click / second press disarms), cursors `powerdown` / `powerdown-blocked` (new `CURSOR_POWERDOWN*`, from
  `mods/d2k/bits/nopower.shp` via upstream ShpTDLoader: PackBuilder now references OpenRA.Mods.Cnc), the building tint now follows
  `ActorDisabled` (was low power only), the paused dish overlay too, the `poweroff.offline` decoration (chromeart image, centre of the decoration
  bounds, +10 px while repairing; the wrench shifts -10) is drawn while powered down. Verified in a Linux SDL-dummy run (atreides-09a second base:
  X, click the outpost: black tint, power 750 -> 825, the offline bolt, the blocked cursor elsewhere).
- **Stances** (`AutoTarget.SetStance`, "SetUnitStance", `HasValidTargetPriority`, `INotifyStanceChanged` of AttackFollow,
  `IActivityNotifyStanceChanged` of Attack / AttackFollow's AttackActivity): `SimWorld::SetStance` / `IssueSetStance`; a more restrictive
  stance drops the opportunity target and non-forced attack targets that are no longer valid auto-targets (activities keep
  lastVisibleOwner / TargetTypes, `Activity::NotifyStanceChanged` walks child, self, next as `ActivitiesImplementing`). The Lua `Stance =`
  setter uses it too (lowering was an error before). Pack: the AutoTargetPriority list is now the union of the priorities active at
  stance AttackAnything and at the other stances, with a flags byte (the old "off while attack-moving" byte: bit 0 as before, bit 1 gating
  present, bits 2/3 active outside / in AttackAnything, bits 4/5 off while attack-moving in them; PackBuilder `D2kUnits.Priorities`
  toggles the stance on the actor and restores it); `SimWorld::PriorityActive` reads it (ChooseTarget, HasValidTargetPriority); packs
  without bit 1 behave as before. UI: Alt+A AttackAnything, Alt+S Defend, Alt+D ReturnFire, Alt+F HoldFire (mods/common hotkeys) on the
  selected own actors with AutoTarget. No stance bar (the stance-icons chrome is not ported; the hotkeys are the UI).
- **Force fire on the ground** (`AttackBase` "ForceAttack" with `Target.FromCell`, `AttackOrderTargeter.CanTargetLocation`):
  `ArmValidFor` accepts a terrain target when forced (the weapon's terrain validity was already ported), `SimWorld::IssueAttackGround`
  / `CanAttackGround`; the activities, projectiles (bullet, Missile, InstantHit) and turret facing already handled terrain targets.
  `IssueAttackAt` no longer aborts for ForceFireIgnoresActors units (a harness "ForceAttack <actor>" is resolved as C# does; the UI
  converts a siege tank's Ctrl-click on an actor into a ground attack at the pointer's cell, as the targeter does). UI: Ctrl + right click on
  terrain for any selected unit or turret (new `ORDER_FORCEFIREGROUND`; Ctrl on a turret and an actor now works too), the attack cursor
  over a cell a selected unit can hit.
- **Attack on an air actor no weapon fits**: could NOT be reproduced. Fixture `orders-simgaps-attackair.txt` (harkonnen-04: tanks, infantry
  and a trooper walking when told to Attack / ForceAttack the Atreides' carryall.reinforce, at several tick phases; plus ad hoc runs
  on atreides-07's carryalls with eight unit types, AttackMove and Move beforehand, and ticks at the carryall's 128-altitude hover) is
  identical to C# on the current tree: both keep the unit's old activity only as long as its Move finishes the current step (`Move>Attack`
  in the chain) and then cancel. The earlier note (Harkonnen agent) may have been fixed by the sim fixes in between; I moved the actor index
  range check of `IssueAttackAt` before `ActorTarget` (a negative id read actors_[-1]) and left the fixture in the gate.
- Save games record the three new UI orders (`SaveRecordOrder`: PowerDown, SetUnitStance <name>, ForceAttackCell x y = the new OrderFile
  verbs; the live game and a replay of the save apply the same SimWorld calls).
- Fixtures (`native/tests/world/`, harness verbs `PowerDown`, `SetUnitStance <name>`, `ForceAttackCell x y` added to the C# harness and the
  native OrderFile, in marked "simgaps" blocks): `orders-simgaps-powerdown` (harkonnen-06b, 2000: outpost and a rocket turret powered
  down / up while two quads close in; without the port the run diverges at tick 803: a powered-down turret fired), `-stance` (06b, 1800),
  `-stance-cancel` (06b, 1200: unforced attacks cancelled by ReturnFire / HoldFire; a mutant without `NotifyStanceChanged` diverges at
  tick 747), `-stance-turret` (06b, 1200: two turrets lowered while engaging; a mutant diverges at 765), `-ground` (atreides-07, 1500:
  infantry, troopers, missile tank, siege tank, trike fire at cells, one cell beside own units), `-attackair` (harkonnen-04, 400).
- Regression (old gates 27-41 relevant ones, packs rebuilt with this PackBuilder into `gamedata/d2k-out-simgaps`, csref cache misses
  because the engine DLLs were rebuilt in this worktree): orders-01a-attack / -combat / -fog (nolua), -base, -lua, orders-02a-ui, -sell,
  orders-07-attack (12000), orders-06b-hard (6000) / -prod (12000), orders-harkonnen-06b-win (9000), orders-harkonnen-04-win (12000;
  Fremen `Stance = "AttackAnything"` from the Lua): all identical to C#. NOT run: the other gates (the lead's full run).
  Linux build 0 warnings; `make -f Makefile.wos` builds (only the known libstdc++ linker note). C# baseline NOT RUN (no C# engine code
  changed; the harness is additive); WarpOS emulated NOT RUN; board NOT RUN.
- Outside the repo: `/home/mirek/OpenRA/gamedata/d2k-out-simgaps/` (packs 01a (root `mission.pack`), 02a, 06b, 07, 09a, harkonnen-04,
  harkonnen-06b, `ui.pack`, `run/` symlink dir for the SDL-dummy screenshots; revert: `rm -r` it), C# harness / PackBuilder built into the
  worktree's `bin/` (untracked), scratch files in the session scratchpad. No installed tools, no processes left running.
- The packs of the other worktrees / the integration must be rebuilt with this PackBuilder for stances and power down to be live
  (old packs run the new binary: no power-down, no stance gating -- as before).

## 2026-12-12 — DevKill of carried units: order targets resolve at issue time (branch carryall-shroud)

Task: the 09b mass kill (no `--pre` workaround) differed from C# at tick 304 (Harkonnen shroud 45 vs 0 cells). The shroud was only the
first visible symptom; the earlier "RevealOnDeath resolves one tick early" note in the Atreides entry above is wrong.
- Cause: the Corrino reinforcement carryall 218 carries harvester 219 (Carryall.InitialActor) until tick 300. `OpenRA.WorldHarness`
  builds `Target.FromActor(world.GetActorById(id))` when the order is *issued* (tick 300, before the tick); `World.GetActorById` only
  finds actors that are IsInWorld (World.Add / Remove keep the dictionary), a carried unit is not -> `Target.Invalid`, and
  DeveloperMode (`order.Target.Type != TargetType.Actor`) ignores the DevKill: the harvester survived in C# and drove on (no husk, no
  RevealOnDeath, no shroud change, different SharedRandom draws). The native `DevOrder` resolved the target 3 ticks later, when the
  cargo was already in the world, and killed it. Also: Target.Type is Invalid for an actor not in the world / dead *at processing*.
- Fix: `SimWorld::InWorldAtIssue` (simworld.cpp) from a per-actor `inWorldHist` byte (simworld.h; shifted at the start of `Tick`, one
  byte per actor, 8 ticks of history); `OrderFile::ApplyIssued` (orderfile.cpp) skips a `#id`-targeted Dev* order whose target was
  not in the world at its issue tick; `DevOrder` (devmode.cpp) ignores targets that are not in the world / dead when processed
  (Target.cs `Type`). 
- Fixture: `orders-dev-kill-carried.txt` (09b, 420 ticks: DevKill #219 at 300 ignored, at 310 kills), gate 46 now has it (needs
  `$D2K_OUT/09b`). `orders-atreides-09b-win.txt` regenerated WITHOUT the `--pre 250:carryall,...` workaround (devkill.py unchanged,
  the option stays available); identical to C# for 600 ticks, `W Atreides Won` from 304.
- Re-run identical to C#: atreides 06b / 07 / 08 / 09a / 09b wins (600), harkonnen-06b-win 9000, ordos-02a-win 9280, orders-02a-win
  12500, the 7 earlier gate 46 fixtures. Linux and WarpOS builds: no compiler warnings (the usual libstdc++ linker note only).
  Full run_host_tests.sh NOT RUN. WarpOS board / emulator NOT RUN.
- Outside the repo: nothing.


### 2026-12-12 — all 42 campaign missions have a C#-verified win; final merge round

- Merged: devmode (DeveloperMode orders, gate 46), devwins-harkonnen (07/08/09a/09b), devwins-atreides (06b/07/08/09a/09b),
  devwins-ordos (06b/07/08/09a/09b), simgaps (power down, stances, force-fire ground, air attack; gate 47), carryall-shroud
  (Dev* order targets resolved at their issue tick like C#'s Target.FromActor -> a carried unit is not targetable).
  Native fixes found by the mass kills: ProducerCount / HasPrerequisite count a killed actor until its frame-end removal;
  Lua IsMobile.
- Upstream content quirk (not a port bug, NOT patched): mods/d2k/maps/ordos-07, ordos-08, ordos-09a, ordos-09b call
  InitObjectives(Atreides) instead of InitObjectives(Ordos) (campaign.lua registers the Win / Lose speech for that player),
  so OpenRA never plays the "Win" speech to the Ordos player there. The port reproduces it: the emulated --fast logs of these
  four have no "speech Win" although the sim wins (W Ordos Won at 214 / 205 / 205 / 205 in C#, native --simworld and the
  Linux full game). The emulated batch check uses the speech line, so these four are checked by trace on Linux.
- Emulated WarpOS, the 14 dev-mode wins (exe 44cea5d68c): atreides 06b/07/08/09a/09b, harkonnen 07/08/09a/09b, ordos-06b:
  "speech Win", 0 late; ordos 07/08/09a/09b: completed (330 and 700 ticks), 0 late, no crash, no speech (quirk above).
- Final-tree check before the gaps merge (85168fcaad): host gates **47/47 PASS** (5411 s); emulated WarpOS full game --fast
  of all 42 missions: 42 completed, 0 late, no crash; 38 "speech Win", ordos-07/08/09a/09b won without speech (upstream
  InitObjectives(Atreides) quirk, see above).

## 2026-12-12 -- gaps-sim worktree (branch `gaps-sim`, from amiga 4ff1e593cb): DeveloperMode leftovers, outpostnopower, frozen order targets, impact validity

Mid agent. Four sim gaps, each with C#-parity fixtures (csref.sh + compare_world.py), gate step **48 remaining sim gaps identical to OpenRA**.

1. **DeveloperMode leftovers** (`engine/devmode.cpp`, `shroud.cpp`, `units.cpp`).
   - `DevVisibility` / `DevAll` -> `Shroud.Disabled` = `PlayerShroud::disabled`: `IsVisible` / `IsExplored` read "inside the map bounds" while on
     (Shroud.IsVisible / IsExplored with Disabled; FogEnabled false), `HiddenUnderFog` falls back to HiddenUnderShroud (explored = in bounds),
     `FrozenUnderFog.IsVisibleInner` to `AnyExplored(footprint)`; the FrozenActor's own visibility keeps following the resolved fog
     (`GetVisibility` with Disabled && fog: Visible iff resolved Visible), so frozen actors / `F` lines are unchanged: new `FogVisible`.
     Trace "S" lines = whole map while on. The C# harness crashed on this order (ShroudRenderer has no renderer): `HeadlessWorld` now nulls
     `World.RenderPlayerChanged` after loading (additive, marked).
   - `DevLevelUp` (actor order "<tick> <actor> DevLevelUp [n]", GainsExperience.ResolveOrder: GiveLevels(n > 0 ? n : 1), clamps at MaxLevel, dead actor
     ignored); `DevPlayerExperience` + GivesExperience kills (`players_[].experience`, PlayerExperienceModifier 1 % -- PackBuilder asserts it); traced as
     `Y <player> <exp>` only for players given a DevPlayerExperience order (the harness mirrors it) because capture / RepairsUnits / RepairableBuilding
     experience is not simulated (score only, nothing reads it: no d2k Lua script uses `.Experience`); `DevGrowResources`: only `SeedsResource` implements
     ISeedableResource and no d2k rule has it (PackBuilder refuses it): the order is accepted and does nothing.
   - Fixtures `orders-gaps-visibility` (atreides-02a 800: attack the far barracks / a conyard / trikes with the shroud off, off again, DevAll on both
     players), `orders-gaps-exp` (900: levels, player experience incl. negative amount, a kill adds to it, dead actor, DevGrowResources).
2. **outpostnopower** (atreides-02b: `-GrantConditionOnPowerState@LOWPOWER`, `GrantCondition@IDISABLE RequiresCondition: powerdown`): ECO power byte bit 2
   (`EcoInfo::lowPowerDisables` false), `ActorDisabled` = powerDown || (lowPowerDisables && low power); D2kShroud now writes the reduced-vision pair for
   it too. Fixture `orders-gaps-nopower` (02b, 600: Harkonnen is at low power from tick 0 and the outpost keeps its full sight; PowerDown toggles
   power 125 -> 0 and the sight 550 -> 401 cells, owner's power changes under it). Needs `d2k-out*/02b` rebuilt with this PackBuilder.
3. **Frozen actors as order targets** (`simgaps.cpp`, `capture.cpp`; C#: Order.cs / Target.FromFrozenActor, AttackBase.ResolveOrder, Captures.ResolveOrder,
   CaptureManager.CanTarget(FrozenActor)). The attack / capture activities already handled FROZEN targets (AutoTarget, Lua); what was missing is the order:
   `IssueAttackFrozen(subject, actor, force)` / `IssueCaptureFrozen(subject, actor)` (the viewer is the subject's owner, like the local player; false when the
   owner has no frozen actor of it, as `FrozenActorLayer.FromID` null) and the read-only UI queries `FrozenTargetable(viewer, actor)` (IsValid && Visible),
   `FrozenActorAtCell(viewer, cell)` (a valid, shown frozen actor whose FrozenUnderFog footprint covers the cell, -1 none), `CanAttackFrozen(subject, actor,
   force)`, `CanCaptureFrozen(subject, actor)` (the targeters' tests). Order file verbs `AttackFrozen` / `ForceAttackFrozen` / `CaptureFrozen` (so the save
   recorder of gaps-ui can write them). Not modelled: `FrozenActor.Hidden` (only a Cloak could set it). Fixtures `orders-gaps-frozen` (02a, 1000: a trike scouts
   the barracks, the barracks is force attacked / attacked while fogged) and `-frozen-capture` (atreides-05, 4000: the Smugglers' starport seen by a trike
   is captured by engineers that only remember it; C# and native both: owner Atreides ~tick 2900).
4. **Impact validity** (`CreateEffectWarhead.IsValidImpact`, DoImpact: ActorTypeAtImpact + IsValidAgainstTerrain). New additive pack entry
   `impf.<weapon>` `IMF1` (PackBuilder D2kCombat, written by D2kWorld next to "combat"; the type names "Ground" / "Air" join the combat name table):
   per CreateEffect warhead: warhead index, flags (ImpactActors, AffectsParent, has sounds, has explosion), ValidTargets / InvalidTargets masks,
   ValidRelationships, AirThreshold. The sim (`SimWorld::ImpactEffectNote`, at the start of each warhead of `WeaponImpact` / `TickInstantHit`, so a victim
   killed by an earlier SpreadDamage is judged as C# does) sets bit k of `effectMask` of the sound / impact events for CreateEffect warhead k;
   `ImpactFilterOf(weapon, sounds, ordinal)` maps wsnd's i-th impact set / fxw's i-th explosion to its bit. The game skips the invalid ones
   (`Game::PlayCombatSounds` -> `Sounds::PlayImpact(..., skipMask)`, `render_effects.cpp`); packs without `impf.` behave as before (every impact).
   Parity: the C# harness counts the new `SpriteEffect`s named "explosion" per tick (`I <n>` line, only for an order file with a `trace-impacts` line);
   the native trace prints the valid explosion warheads of the tick's impacts (+ those made by the orders applied just before the tick: they are
   cleared from the cosmetic event lists at Tick start -- a cosmetic loss for orders that kill, e.g. DevKill; not fixed). compare_world.py ignores `I` unless
   the C# trace has any. Fixtures `orders-gaps-impact-02a` (900: DevKill of units / buildings, debris) and `-edge` (harkonnen-06b 600: the east edge's silos
   and wind traps, debris falls outside the map); `orders-harkonnen-06b-win` with the directive (9000 ticks, 989 explosions) was identical too (one-off
   run, not in the gate). A mutant (every impact valid) differs at tick 59 of `-edge`. In d2k invalid impacts are rare: terrain outside the map
   (debris), nothing else in the supported rules; the filter is general.
- Regression (this worktree, packs rebuilt with this PackBuilder into `gamedata/d2k-out-gaps-sim`; csref cache misses: engine DLLs rebuilt): gate 27
  (orders-01a 400 / -combat 1000 / -attack 800 / -fog 800, nolua), gate 46 fixtures (cash, build, power, kill, explore, charge, charge-fremen, kill-carried),
  orders-atreides-09b-win 600, orders-harkonnen-06b-win 9000, orders-ordos-02a-win 9280, orders-simgaps-powerdown 2000 and -stance-turret 1200, plus the
  eight new fixtures: all identical to C#. NOT RUN: the other gates, the full run_host_tests.sh. Linux build: 0 warnings; `make -f Makefile.wos` builds, 0
  warnings. C# baseline NOT RUN (no engine / mod code changed; harness additive); WarpOS emulated / board NOT RUN.
- Slip: a stray `git stash` / `git stash pop` in this worktree (no effect on the result).
- Outside the repo: `/home/mirek/OpenRA/gamedata/d2k-out-gaps-sim/` (packs: root 01a, 02a, 02b, 05, 09b, harkonnen-06b, ordos-02a, harkonnen-08-nuke,
  atreides-08-port + palettes; revert: `rm -r`), csref cache entries in `gamedata/csref` (shared), builds in the worktree's `bin/` / `native/build/` (untracked).
  Packs of the other worktrees must be rebuilt for the outpostnopower bit and `impf.`; old packs run with the old behaviour.
## 2026-12-12 — UI / render gaps (branch gaps-ui, mid agent)

Cosmetic only: no simulation change, the gate traces are untouched. Packs must be rebuilt with this PackBuilder (ui.pack gains 12 stance icons: an
old ui.pack is refused with "entry N of the expected set missing", as for earlier UI additions; unit art gains the worm's idle sequences).
1. **Power sounds.** `ToggleConditionOnOrder` EnabledSound / DisabledSound (`mods/d2k/rules/defaults.yaml` ^DisableOnLowPowerOrPowerDown ->
   notifications.yaml "Sounds": DisablePower POWRDN1.WAV, EnablePower POWRUP1.WAV). PackBuilder `D2kSounds` writes them as `speech.DisablePower` /
   `speech.EnablePower` (VOI1, resolved like Sound.PlayNotification with the faction); `ExecuteChromeOrder` (controls.cpp, ORDER_POWERDOWN) plays
   DisablePower when the building is now powered down, EnablePower when back up. Log: `sound: speech DisablePower -> POWRDN1.WAV` /
   `EnablePower -> POWRUP1.WAV` (atreides-09a outpost, X + click twice).
2. **Stance bar** (`ingame-player.yaml` STANCE_BAR, `StanceSelectorLogic`): `Game::DrawStanceBar` / `StanceBarClick` / `StanceBarAt`
   (game/ui_chrome.cpp): 4 buttons 29x26 with the 16x16 `stance-icons` (ui.pack `stance-<aa|df|rf|hf>[-d|-h]`: panel names are limited to 23
   chars, hence the short names), disabled icons without a selected own AutoTarget actor, highlighted for the stances present in the selection,
   click = ORDER_STANCE on each (SetUnitStance, recorded in saves). Shortcuts: placed at the bottom right of the map view over a plain box
   (the command bar background is not ported), no tooltips; a press on the bar never starts a selection. ui.pack limits raised (96 entries, 80 panels).
3. **Text input.** `InputState::text[24]` / `textCount` / `PushText` (platform/input.h): printable ASCII, 8 = Backspace, cleared with the presses.
   SDL: `SDL_TEXTINPUT` (host layout) + Backspace from SDL_KEYDOWN incl. repeat. WarpOS: `TypedChars` in platform_wos.cpp calls keymap.library
   `MapRawKey` (user's keymap, so a German keymap types its own layout; ctrl/alt/amiga qualifiers type nothing; dead keys are not composed:
   ie_EventAddress NULL); fallback (no library / nothing printable) = `InputWosUsChar`, a fixed US table of the Amiga rawkeys (input_wos.cpp), shift
   and caps lock honoured. Key auto-repeat now reaches the text path (it is still not a press for `keyPressed`). `Ui::TextField` (ui/ui.cpp):
   edits a char buffer, caret, Return -> true. `SaveBrowser`: "New Save" opens a name dialog (sbMode_ 3: prefilled `<mission>-NN`, only SafeStem's
   characters accepted, `SafeStem` validates, an existing name disables Save: use Overwrite). Test scripts: `--input` gained `text STRING` and
   `key backspace`; saveload `save1.in` / `save2.in` got `key return` to accept the default name. Verified on Linux (typed "My Save_1!?x" ->
   `saves/My Save_1x.orsave`, shot `scratchpad/s/t245.png`). WarpOS: builds; MapRawKey / the US table on the emulator or board NOT RUN.
4. **Frozen actors as last seen.** `Game::BlitLayer` records every sprite blitted for a freezable building (FrozenState present, not ours) while it
   is drawn (body make/damage frame, overlays, layers, fire, turret, tint) into a fixed `FrozenSnap` (14 layers, per actor, grown with the actor
   count, no allocation per frame); `DrawFrozenActors` draws that record (owner colour = FrozenActor.Owner, low-power tint kept). Actors never
   drawn live (a replayed save already frozen) fall back to the sprite now, as before. Log check (temporary, removed): `snapshot` path used for
   the wind traps of atreides-07 (2 layers).
5. **Carried unit's shadow.** `Game::DrawCargoShadow` (render_units.cpp): WithShadow clones the Carryall.Render preview and offsets it down by the
   carrier's height like the carrier's own shadow; drawn before the preview. Screenshot: atreides-03a tick 3830, two shadow blobs
   (`scratchpad/s/shadow.png`).
6. **Sandworm idle lightning.** d2k `sandworm`: `WithIdleAnimation` (Interval 160, Sequences lightninga..f, `!attacking`). PackBuilder D2kUnitArt
   writes them as roles 12 + i for non-infantry (hard error for any other interval / condition); `DrawUnitBody` plays one random sequence (hash
   of the tick: OpenRA uses CosmeticRandom) every 160 ticks as the body, countdown only while not attacking. Shortcuts: countdown starts at the first
   draw, additive blend drawn as a plain blit in the nearest palette slots. Verified with temporary debug code (worm forced visible, shroud off):
   lightning crackle in frames 5163 / 5167, not in 5150 (atreides-09a).
7. **Frozen-target hook** (controls.cpp `ModifiedUnitOrder`, marked block): `FrozenActorAt(x, y)` (the frozen actor whose recorded image is under
   the pointer) exists; the right-click handling is disabled behind `Game::FrozenTargetQueryAvailable()` (false) until gaps-sim's frozen-target query
   exists.
- Builds: Linux 0 warnings; WarpOS builds (only the known libstdc++ linker note); `native/tests/saveload/run.sh` all PASS (D2K_OUT = gaps-ui packs).
  Full run_host_tests.sh NOT RUN (as instructed). WarpOS emulated / board NOT RUN.
- Outside the repo: `/home/mirek/OpenRA/gamedata/d2k-out-gaps-ui/` (ui.pack, packs harkonnen-01a / harkonnen-06b / atreides-07 / atreides-09a /
  atreides-03a; revert: `rm -r`). Scratch (screenshots, scripts) in the session scratchpad. No processes left running.
- Lead, merging gaps-sim + gaps-ui: the frozen-target hook is live -- a right click on a frozen enemy building issues
  CaptureFrozen (engineer, CanCaptureFrozen) or AttackFrozen / ForceAttackFrozen (Ctrl) through ORDER_CAPTUREFROZEN /
  ORDER_ATTACKFROZEN, re-checked at execution (FrozenTargetable) and recorded in save games with the OrderFile verbs.


### 2026-12-12 — M6 68k gate: headless 68060 build, correctness on the emulated 68060 (branch `m68k-gate`)

- **Build:** `native/Makefile.m68k` (new). bebbo m68k-amigaos-gcc 6.5, libnix `-noixemul`, `-m68060 -mhard-float -O2
  -fno-peephole2 -fbbb=- -fomit-frame-pointer -fno-exceptions -fno-rtti -fno-strict-aliasing -std=c++11`, Lua `-std=gnu99 -w`.
  Defines `OPENRA_PORTABLE_BUILD` + new `OPENRA_M68K_BUILD` (never SDL). The portable source list is read from `Makefile.linux`
  (one list). New files: `platform/platform_m68k.cpp` (headless Platform: timer.device `GetSysTime` clock, no screen; `M68kAvailMem`),
  `platform/m68k_stack.c` (`__stack` = 1 MB; libnix `-u ___stkswap`), `files_wos.cpp` is reused as is (dos.library). Guards: `OPENRA_M68K_BUILD`
  added to `wos_waker.h` / `wos_frame_probe.h` (no-ops there) and in `main.cpp` (no `wos_ahi`, `CreatePlatformM68k`). 0 compiler warnings.
  `main.cpp`: `--simworld --timing` (additive test aid, all targets): Orders+Tick time per 1000 ticks and, on the 68k build, exec free
  memory, into the log (`PROGDIR:openra.log`); does not touch the sim.
- **Portability fix (the only one needed):** `engine/random.cpp` `NextFloat`. On the emulated 68060 `(float)int` (`fsmove.l`) came out one ulp
  low for some values (M1 trace diverged at call 5, field a: expected 1045040502, actual 1045040501; the first compile, without any fix, was
  the same). Replaced by an integer round-to-nearest-even conversion (`U32ToFloat`); the result is exactly C#'s `(float)Next()/(float)0x7fffffff`
  (the divisor is 2^31 as a float). Linux gate 4 and the WarpOS build unchanged (gate 4 PASS, 0 warnings). Nothing else needed changing:
  no struct casts over buffers, no 4-byte-alignment assumptions surfaced (68020+ would tolerate them anyway), `int` is 32 bit, the 64-bit math
  (libgcc) is fine, stack 1 MB is enough for every run below.
- **Emulated runs** (rig `emu.sh`, drawer `Dev:ora-m68k`, AmigaDOS scripts + done.flag; Amiberry A4000 68060 JIT): M1 RNG fixture
  byte-identical to `tests/traces/expected/mt_seed42_1000.bin`; `--simworld --lua` traces byte-identical (cmp) to the Linux native traces:
  atreides-01a orders-01a-win 4990 ticks (10.3 MB), harkonnen-02a win 10700 (47.2 MB), atreides-08-port hard 2600 with `--trace-from 1600`
  (48.8 MB), ordos-08 easy 20000 with `--trace-from 19000` (61.3 MB). (The Linux native traces are themselves compared to C# by gates 29-47; the
  C# WorldHarness is not in this worktree, so no new C# reference was made.) Results: csharp (earlier gates) · linux PASS · 68k-emulated PASS · board NOT RUN.
- **EMULATED timings** (Orders+Tick per 1000 ticks, JIT on a modern PC: NOT a gate decision, AGENTS.md): a01 458-540 ms; harkonnen-02a 830 ms
  (tick 0) rising to 3098 ms (ticks 7000-7999), 111 actors; atreides-08-port 7371 / 9155 ms (ticks 0-1999, 317 actors); ordos-08 7075 ms (tick 0)
  to 35727 ms (ticks 19000-19999, 560 actors). Linux for comparison: about 18-20 ms per 1000 ticks (h02a, 3000 ticks).
  Memory (exec `AvailMem` deltas, heap only; libnix does not return memory so the minimum is the peak): 1.1 MB / 2.3 MB / 7.9 MB / 14.4 MB for the four
  runs above, plus the exe's hunks (text 1143460 + data 2280 + bss 1373884 = 2.5 MB; file 1.21 MB stripped) and the 1 MB stack.
- Outside the repo: new drawer `/home/mirek/Amiberry/share/Dev/ora-m68k` (exes on_1..on_3, packs a01/h02a/a08p/o08, ~280 MB of traces; delete it
  to revert). The rig (Xephyr :7 / openra-wos.uae) was used after the lead's `ora-fast` batch finished and is still running (not stopped); an old
  AmigaShell window was reused (a Directory Opus Output window sits on top of it). Nothing else changed.
- Next: copy `build/m68k/openra_native` plus a mission pack to a real 68060 (A4000 TF4060: the A314 shell as in test-environment §9, data in `RAM:`) and run
  `openra_native --simworld --lua --timing --pack RAM:p --orders RAM:o --ticks 2000 --trace RAM:t`; read `PROGDIR:openra.log`. Note the board has no JIT: expect
  the real 060 to be far slower than the emulation for the heavy missions.

### 2026-12-12 — final round: gaps, 68k gate, release package

- Merged gaps-sim (DevVisibility / DevPlayerExperience / DevLevelUp / DevGrowResources, outpostnopower, frozen-actor order
  targets, CreateEffectWarhead impact validity; gate 48), gaps-ui (power sounds, stance bar, text input + typed save names,
  frozen actors drawn as last seen, carried-unit shadow, worm lightning), the lead's wiring of the frozen-target UI hook
  (ORDER_ATTACKFROZEN / ORDER_CAPTUREFROZEN, save recording), m68k-gate (Makefile.m68k headless 68060 build, NextFloat
  integer rounding (int->float was 1 ulp off on the 68060), --timing; correctness PASS emulated, timing NOT RUN on a board).
- Final host gates on 7895c06e8f (packs rebuilt with that PackBuilder): **48/48 PASS** (4495 s).
- Release package: gamedata/release/OpenRA-D2k.lha (337 MB; exe g7895c06e8f, ui.pack, music.pack, 42 mission packs,
  Start, Start.info, ReadMe.txt with all controls), lha -t: 48 files OK. Same build deployed to Dev:OpenRA-D2k.
  Not in git (copyrighted data). Revert: rm -r gamedata/release.
- Cleanup (disk was 98 %): /tmp/opencode agent scratch (14 GB), the per-agent gamedata/d2k-out-* and d2k-support-* copies,
  Dev:ora-m68k traces. Kept: gamedata/{d2k-content,d2k-support,d2k-out,csref,release}, the worktrees (branches merged).
- Board (A4000): NOT RUN for any of this (user's decision).

## 2026-12-12 -- skirmish world phase 1 (worktree skirmish-world, branch `skirmish-world` from amiga 4cbbe6558c; mid agent)

Task: a skirmish world tick-identical to C#, without the AI (bots = phase 2). Result: gate 49 "skirmish world identical to OpenRA",
28 fixtures, all identical (Linux native vs the C# WorldHarness through csref.sh); the full run_host_tests.sh was NOT run (instruction).
- **C# side (additive, native/tests/world/csharp):** `HeadlessWorld.CreateSkirmish` (HeadlessWorld.cs) builds OpenRA's lobby from the
  `skirmish map|seed|option|slot` lines: Session.Slots = the map's playable PlayerReferences (slot i of the setup = the i-th), one Client
  per setup slot (first slot = the local client, IsAdmin), `LobbyOptions` (booleans "True" / "False"), `RandomSeed`; the world is OpenRA's
  own (CreateMapPlayers, Player faction / spawn draws from the isolated player random, SpawnStartingUnits, MapStartingLocations, the
  crate / worm spawners, ConquestVictoryConditions). `SplitConnection` (an IConnection) delivers each order as sent by the client that owns
  its subject: EchoConnection with several clients stalls (OrderManager waits for every client's packet) and ValidateOrder drops orders from
  the wrong client. Orders of one tick are processed in client order, so fixtures list a tick's orders by slot. MapStartingLocations gets the
  WorldRenderer shell (Viewport.Center). `BotSlotsAreHuman` (true): a bot slot is a client without a Bot (Player.IsBot false: AutoTarget
  stance, EnemyWatcher ... as for a human); phase 2 sets client.Bot = the type and flips it. `LoadHooks` records every IWorldLoaded hook's draws /
  actor IDs (PackBuilder reads the map load's draws and the first free ActorID).
- **PackBuilder `d2kskirmish`** (D2kSkirmish.cs; hooks in D2kWorld / D2kEconomy / D2kCombat / D2kScript / D2kShroud, all gated by
  `D2kSkirmish.Active`): reference worlds with P = 2..N clients (slots 0..P-1, factions atreides / harkonnen / ordos in turn, techlevel
  unrestricted, allybuild False) exported with the existing exporters; the actors of the playable players (the starting units) are left out,
  entries renamed `name@P`. Templates: the union of what the three factions reach (D2kEconomy.Reachable with a faction override), the start
  units, the crate and its units; types whose rules depend on the owner's faction are exported once per faction (same name appended again;
  `skirmish` lists (base index, faction) = "variants"; `SimWorld::CreateActor` picks the owner's). New in the packs: D2kScript flag 2048
  (RequiredForShortGame), crate action kind 7 (HideMap) and crate faction masks by faction index, `skirmish` SKM1. Pack names: `<map>.pack`
  in `gamedata/d2k-out-skirmish` (pasty-mesa, mount-idaho, the-duell (.oramap zip: D2kScript.FluentVariables tolerates it), worm-graveyard).
  Sim only: no palette / tiles / sprites / sounds yet.
- **Native:** `engine/skirmish.cpp` (ParseSkirmishLine / FormatSkirmish; a `skirmish slot <index>` index is the position in `slots`),
  `engine/skirmishworld.cpp` (SimWorld members: SkirmishStart, victory, crates), `PackFile::SetEntrySuffix`, `OrderFile::ReadSkirmish`,
  main.cpp `--simworld` (skirmish lines -> suffix "@P" -> Load -> SkirmishStart -> StartScript: the pack's "script" entry has no Lua but
  provides the actor flags attack-move / guard / hunt read; the objectives are the skirmish's own). Changes in shared code: Armament.FireDelay
  (`FireProjectile`, `ArmState::delayed`; the grenadier), `Relationship` (spectating players), `WinStateOf` (script or conquest) in
  RevealOnDeath / repair / support power / spawns, `NoFog` / `fogOff` (shroud.cpp), `FreeSubCell(self < 0)`, crate counting / Duration.
- **Verified parity facts:** the map actors' constructor draws (KillsSelf, SpiceBloom) are redone with the lobby seed and must equal the draws
  OpenRA made (checked against the pack: "the map actors drew N values, OpenRA M" aborts the start); Random(list of 1) draws nothing
  (`Next(1)`); `ProvidesPrerequisite` with a RequiresCondition (the bots' global-auto-concrete) is not the player's own; with fog off
  every cell is Visible for FrozenActor.UpdateVisibility; a lost / won player is Spectating = ally of all combatants.
- **Deviations / not ported (reasons):** bot slots = human (phase 2); `allybuild` must be False when a team has 2+ players (ally build radius
  is not ported; free-for-all is unaffected -- StartSkirmish fails otherwise); the thumper crate gives nothing (thumper deploy not ported;
  OpenRA would give a thumper); water crates abort (the d2k WaterChance is 0); immovable base actors; starting aircraft only via
  `AircraftCreationActivity` (the carryall); `cheats` option not enforced (Dev orders always work natively).
- **For the lobby / game agent:** `startingunits` = none (MCV only, default) | carryall | light | heavy (all verified); `creeps` is the worms
  option id, booleans "True" / "False"; teams need `allybuild False`; options a lobby may send besides yours: `shortgame` (default True: only
  RequiredForShortGame actors count), `separateteamspawns`, `autoconcrete` (`global-auto-concrete`: concrete under buildings), `cheats`.
  The skirmish pack has NO art yet; `SimWorld` after `SkirmishStart` exposes `SkirmishFaction(p)`, `SkirmishSpawn(p)`, `SkirmishWinState(p)`,
  `SkirmishGameOver()`; player index = non-playable map players (2: Neutral, Creeps), then the setup's slots in order, then Everyone.
- Builds: Linux 0 warnings; `make -f Makefile.wos` builds (only the known libstdc++ linker note); m68k build see below. Campaign regression
  with packs rebuilt by this PackBuilder (gamedata/d2k-out-skirmish/regress): orders-01a (400), -combat, -attack, -fog, -base (4000), dev-build,
  dev-kill, 02a-prod, 02a-crate, 05-starport, orders-02a-win (12500, Lua): identical. C# NUnit baseline NOT RUN (no C# engine code changed).
  WarpOS emulated NOT RUN, board NOT RUN.
- Outside the repo: `/home/mirek/OpenRA/gamedata/d2k-out-skirmish/` (the 4 skirmish packs + `regress/` campaign packs; revert: rm -r), csref
  cache entries in `gamedata/csref` (shared), builds in the worktree's `bin/` and `native/build/` (untracked). No installed tools, no processes
  left running.

### 2026-12-12 — skirmish UI and game flow (branch `skirmish-ui`, mid agent)

UI only; no simulation or engine change. Builds against `native/engine/skirmish.h` (not modified). Linux, WarpOS and the headless 68k build: 0 warnings.
1. **PackBuilder `d2kui`** (`D2kUi.SkirmishMaps`): for every `mods/d2k/maps` directory or `.oramap` with `Categories: Conquest`, `Visibility: Lobby`,
   >= 2 playable players and >= 2 `mpspawn` (42 maps) it writes the string `skirmish.<n>` = `dir|title|players|bx,by,bw,bh|x,y;x,y;...` (bounds and the
   spawn cells relative to the bounds, in map file order = the lobby's spawn numbers) and the entry `skp.<dir>` (PNL8: map.png mapped to the base palette
   1..127). ui.pack now has 107 entries (limit raised 96 -> 256 in `ui.cpp`); an OLD ui.pack still loads (the skirmish list is then empty and the
   Skirmish button stays disabled).
2. **Screens** (`game/skirmish_lobby.cpp`): `SK_MAPS` (list of the maps whose `<dir>.pack` is in the data dir + preview + spawns) and `SK_LOBBY`.
   Slots = min(4, players, spawns) of the map: slot 0 = you, the others Omnius / Vidious / Gladius (ModularBot types of ai.yaml: `omnius`, `vidious`,
   `gladius`) or Closed; per slot faction (random / atreides / harkonnen / ordos), colour (the 16 `ColorPickerManager.PresetColors` of world.yaml, no
   duplicates between players), team (none, 1..4), spawn (random or 1..n, no duplicates; the preview's numbered markers are coloured by the slot holding
   them and a click moves YOU there, the previous holder takes your old spawn). Options (ids and values as OpenRA stores them, defaults from MapOptions /
   PlayerResources / CrateSpawner / MapCreeps / Shroud): `gamespeed` slowest|slower|default|fast|faster|fastest (default), `techlevel`
   low|medium|nopowers|unrestricted (unrestricted), `startingcash` 2500|5000|7000|10000|20000 (5000), `crates` (True), `creeps` = Worms (True), `explored`
   (False), `fog` (True). Dropdown lists are immediate-mode popups drawn last; while one is open the widgets below get a dead pointer. No allocation per
   frame (fixed arrays; the preview is read from ui.pack only when the map changes).
3. **Settings**: openra.ini `[skirmish]` `map`, `slot0..3` = `kind,faction,colour,team,spawn`, `opt_<id>`; written when leaving the lobby and at Start,
   read at startup (invalid values fall back to the defaults).
4. **Start**: `Game::StartSkirmish(const SkirmishSetup&, FrameBuffer&)` (game.h has the contract). The lobby calls it with a seed = `FsNowSeconds()`; on
   false it shows `status_`. `game/skirmish_flow.cpp` is the STUB: logs the setup (own print, no FormatSkirmish) and returns false with "Skirmish world
   not available yet." plus `Game::SkirmishResult()` (0 undecided / 1 won / 2 lost) returning 0 -- the world agent replaces both bodies and sets nothing
   else (the lobby sets `skirmishGame_` and the screen after a true return).
5. **Game flow**: while `skirmishGame_`: the conquest result panel (Victory / Defeat after the 38-tick GameOverDelay, map, game time, opponents; "Back to
   Lobby" / "Continue"), pause menu "Abort Game" -> lobby, Save Game disabled (TODO in `savegame.cpp`: the header needs the skirmish lines of skirmish.h).
- Verified on Linux (SDL dummy, `--input` / `--shot`, 640x480): map chooser, 2-slot lobby (Mount Idaho), 4-slot lobby (Oasis Conquest: type / faction /
  colour grid / spawn / tech dropdowns open), the stub message after Start, persisted choices (second run), and, with a TEMPORARY hack (reverted) that
  started a campaign mission and faked a defeat: the result panel, pause menu and Abort Game back to the lobby. Screenshots in the session scratchpad
  (`lobby1.png`, `s55/s93/s103/s125.png`, `s30.png`, `grid2.png`). WarpOS emulator / board: NOT RUN (builds only). Full run_host_tests.sh NOT RUN (as told).
- Open for the renderer / world agent: the chosen colour is an RRGGBB; the mission packs only carry 8 fixed player banks (D2kMap player colours), so the
  world must build the 4 banks of the chosen colours at runtime (PlayerColorRemap, see PackBuilder/palette) -- the UI does not check what is drawable.
- Outside the repo: only the session scratchpad (test data dir with empty `<map>.pack` placeholders and a symlink to a campaign pack). No processes left.

## 2026-12-12 (mid agent, worktree ai-economy, branch ai-economy) -- skirmish AI package A: infrastructure + economy modules
Target: the d2k skirmish AIs (Omnius, Vidious, Gladius) in the native sim, tick-identical to OpenRA's ModularBot. Package A = the shared bot
infrastructure and the economy / base modules; B (SquadManager, BuildingRepair, fuzzy) and C (SupportPower) build on it
(`docs/porting-ai-infrastructure.md`). Commits: `041771acbd` infra, `5e32c08e38` modules A, merge of amiga (skirmish world `389b5ce8b7`), bots in
real skirmish setups, then the botsquad / botsupport hook files.
1. **PackBuilder `D2kBot3.cs`** (pack entry `bot3`, BOT3): every IBot* trait of the player actor in trait (= tick) order -- type name, RequiresCondition
   expression, the lobby test option `botoff`, an interface mask, the enabled-at-tick-0 bit per player, and ALL public fields of the module's Info by
   reflection as a self-describing value tree (`engine/botval.*`: N/B/I/S/L/D/O) so B / C read their parts without a new encoder; the
   GrantConditionOnBotOwner table, the conditional ProvidesPrerequisite of the player actor (global-auto-concrete), the rules actor-type table (flags,
   power, cost), per player the ProductionQueues' Producible keys (ModularBot shuffles BuildableItems(), which also holds the types the economy entry does
   not export: thumper, carryall). Campaign packs keep `bot` BOT2 (converted into the same registry at load: campaign bot behaviour unchanged, gates
   32 / 35 / 36 / 43 / 45 runs re-run with `native/tests/world/campaignbots.sh`).
2. **Native registry** (`engine/bot.cpp`, `bot_members.inc` included in SimWorld, `botkit.h`): per player the modules in trait order with condition gating
   (`BotCondition`: identifiers, !, &&, ||; checked against the real world's IsTraitDisabled at load), the harness proxy's rule (a disabled module resets
   `was`; the first tick after it is enabled redoes TraitEnabled's draws), ModularBot.Tick's ceil(n / 5) order issue, the IBotRespondToAttack dispatch
   from `InflictDamage` (after the victim's own INotifyDamage), IBotPositionsUpdated / IBotNotifyIdleBaseUnits / IBotRequestUnitProduction /
   IBotRequestPauseUnitProduction, new order kinds (Move, DeployTransform, Harvest, Dock, grouped AttackMove, Stop, Attack, RepairBuilding, SupportPower).
   LINQ kit: lazy Fisher-Yates `BotShuffle`, `BotRandomIndex`, first-wins MinBy / MaxBy, `BotDivAway`, `DotNetSet` / `DotNetDict` (.NET free-list order),
   `BotStableOrder`. One bot random stream `botRandom_` = MersenneTwister(0), exactly as the harness' BotTickSwap.
3. **Modules**: `botmods.cpp` UnitBuilder, McvManager, ResourceMap (index grid; d2k values "spice" but the layer's type is "Spice", so no cell counts: the
   grid is inert but ported), Harvester (FindNextResource through `FindPathToTargetCells` with the avoidance bins, idle scan / pop-one-more quirk,
   Harvest / Dock orders, RespondToAttack); BaseBuilder skirmish gaps in `bot.cpp` (BuildingDelays, defense placement with PlaceDefenseTowardsEnemyChance
   / TryMaintainDefenseRange, `upgrade.*` placement = no BuildingInfo -> the builder gets stuck after 3 failed placements exactly like C#, GetDefenseBaseCenter,
   PauseUnitProduction). Engine fixes found by the parity runs: `FindAndDeliverResources(orderLocation)`, `MoveToDock(host)`, `Harvester.OnDockCompleted`
   for ordered docks, the hierarchical search's reversed initial cells ignore the mover itself (a harvester standing on spice), `CanDockAt(forceEnter)`.
4. **Skirmish integration** (merged skirmish world): `bot3@P` per player count; `SimWorld::SkirmishBots` (called by SkirmishStart before the starting
   units) marks the bot slots (Player.IsBot, bot type, GrantConditionOnBotOwner conditions, global-auto-concrete); SCR5 tail (skirmish packs): the AutoTarget
   owners table again as a bot slot sees it (PackBuilder flips Player.IsBot while creating the variants) -> InitialStanceAI and the bot priorities.
   `HeadlessWorld.CreateSkirmish`: bot slots are real bots (`BotSlotsAreHuman = false`), a lobby of bots has an observer host client, `skirmish option
   botoff Squad+Support` removes modules from the bots (harness and native; prefixes of the trait type names).
5. **Tests** (all against the C# WorldHarness through csref.sh): `native/tests/world/skirmish_ai_runner.sh <orders> <ticks>` (builds the map's skirmish pack
   into a scratch cache), fixtures `orders-skirmish-ai-*.txt` (Omnius / Vidious / Gladius vs an idle human, Omnius vs Vidious, worms on, the-duell,
   mount-idaho, worm-graveyard with four AIs), gate **50 "skirmish AI economy identical to OpenRA"** in `run_host_tests.sh`; the pre-merge workaround
   (`lobby bot:<slot> <type>` + PACKBUILDER_LOBBY, `skirmish_ai.sh`, `orders-skirm-pm-*.txt`, `compare_bot.sh`) is kept, harmless. Debug aids: harness
   WORLDHARNESS_BOTLOG / WORLDHARNESS_BUILDABLE=tick / WORLDHARNESS_BINS=tick:player, native `--botlog` + SIMWORLD_LOG (same "bot: tick T draws N queued ..."
   lines: the first differing line names the module and tick).
- Results (host, native == OpenRA every tick of every actor / resource / cash / power / queue / shroud): omnius-idle, vidious-idle, gladius-idle,
  omnius-vidious 30000 ticks; omnius-worms 30000; the-duell, mount-idaho, worm-graveyard (4 AIs, random factions) 12000. Campaign bot runs unchanged
  (atreides 03a / 03b / 05 / 06a / 06b, harkonnen-03a, ordos-05). Linux / WarpOS / 68k builds: 0 warnings. WarpOS emulator / board: NOT RUN; no timing
  taken on the PPC (host: 4 AIs, 12000 ticks, 5.9 s). Full run_host_tests.sh NOT RUN (as told).
- Known gaps (see docs/porting-ai-infrastructure.md): modules B / C abort when enabled (botoff in the fixtures); a bulk (starport) queue's unexported items
  use an approximate PayUpFront test; the single-target avoidance-cost search (one resource cell left) ignores the cost; FindTilesInAnnulus rebuilds the
  rings per call (host-cheap, unmeasured on PPC); the pre-merge workaround path cannot build Atreides packs (combat entry inconsistent) -- the skirmish
  route can.
- Outside the repo: only scratchpad files (skirmish packs, traces); no processes left. Revert: nothing installed.

## 2026-12-12 -- skirmish game: art, colours, StartSkirmish, saves (worktree skirmish-game, branch `skirmish-game` from amiga 389b5ce8b7, merged amiga 01ed030157; mid agent)

Task: make the skirmish playable end to end (lobby -> game -> result, saves). Linux verified; WarpOS / m68k build only (0 warnings); emulator and board NOT RUN.
- **PackBuilder `d2kskirmish`** (D2kSkirmish.cs `AddArt`): after the simulation entries the pack gets everything a mission pack has: palette, terrain tiles
  (`t<N>`, `map`), sprites (`s<N>`), an empty `layout`, cursors, and the art exporters (D2kImages / BuildingArt / UnitArt / death / bib / overlays /
  icons, shroud, spice, chrome, effects, concrete, radar, clock) run ONCE PER FACTION (`D2kSkirmish.ArtFaction`, one shared sprite table
  `SharedSpriteOf`, `D2kImages.Add` skips the playable players' starting units). Entries that differ between the passes are named `<name>#<faction>`
  (typeimg, icon.*, bld.*, death.*, bib.*, ovl.*, uart.*, speech.*), identical ones are written once under their own name (img.*, sprites, ...);
  the pack writer stores identical payloads once (two directory entries may share an offset). Sounds (D2kSounds): voices `voice.<type>.<faction>`
  for the playable slots (non-playable owners keep their player name), speech `speech.<n>#<faction>` for all three factions, weapon / death sounds
  once. `playerramp` (RMP1: the 16 RGB entries 240..255 of PALETTE.BIN) lets the game build player colours. The palette is `<outdir>/skirmish.palette`
  (+ `.map`, from PackBuilder/palette; the campaign's mission.palette copies work) -- without it the pack stays simulation-only (gate 49 / AI
  runners). `.oramap` maps (the-duell) are unzipped for the terrain reader. Sizes: pasty-mesa 21.8 MB (6382 entries), mount-idaho 21.9, the-duell 22.6,
  worm-graveyard 23.2 MB (6988 entries; tiles differ per map). Of it: 15.6 MB PCM sounds (identical in every map pack -- a shared sounds pack would save
  ~15 MB per map: open), 4.1 MB unique sprites (4998 sprites; 8.9 MB of pixels in memory), 0.35 MB tiles. Resident after start (Linux): 8.8 MB PCM
  (only the factions in the game: `Sounds::SetSkirmish`), ~9 MB sprites. `PackFile::Load` / `LiveScene::Load` entry limit 8192 -> 16384.
- **Player colours** (`engine/render.cpp PlayerColourBank`): OpenRA's PlayerColorRemap (hue / saturation of the chosen colour in linear light, value of
  each original ramp entry x the colour's value) -> 16 RGB per slot, set in palette banks 128 + 16 * slot (`Game::SkirmishBanks`); the palette has 8
  banks, 4 slots are used (Neutral / Creeps need none: their art has no remap, or the sandworm is unowned art). `PlayerBankOf(name)` (game.cpp) replaces
  the three hard-coded house names in the renderers (missions set Atreides / Harkonnen / Ordos, a skirmish its slot players' names). Checked against the
  C# D2kPalette tool with the same four colours: all 64 entries within 1 level.
- **Per-owner art**: `Game::ArtSuffix(actor)` = "#<faction>" of a slot player's actor; every art loader skips entries of factions not in the game
  (`ArtWanted`) and looks an actor up by `type#faction` first, then `type`; typeimg is loaded per faction (`typeimg#F` -> keys `type#F`; the local
  faction's list also plain, for unowned actors); icons are the local faction's. Voices: `Sounds::SetOwnerKeys` maps a slot player's name to its faction
  (PlayVoice / PlayDeath unchanged at the ~12 call sites); speech = the local faction's; effect art `fxf` faction groups are replaced per slot
  (`FxSetFactions`).
- **`Game::StartSkirmish`** (skirmish_flow.cpp; `LoadGameArt` = the part of StartMission both share): loads the map pack with entry suffix "@<players>",
  `SkirmishStart`, `StartScript`, banks, art, sounds, camera on the local MCV, `--replay` support; `SkirmishResult` = `SkirmishWinState(local)`;
  `StartSkirmishByFile` + `--skirmish FILE` (test aid: the order file's `skirmish ...` lines start a game without the lobby); `SimPeriodUs` (the lobby's
  gamespeed picks the sim clock period 80 / 50 / 40 / 35 / 30 / 20 ms; the order latency stays 3); `LeaveSkirmish` restores the shellmap's palette.
- **Lobby**: option Starting Units (none / carryall / light / heavy; 8 options now), `allybuild False` added when two slots share a team, and
  `botoff SquadManager+SupportPower+BuildingRepair` added whenever a bot slot exists: the AI of package A (economy, base building; merged from
  ai-economy) plays, the combat / support modules (packages B / C) abort the world when they run, so the game path switches them off exactly like the
  AI fixtures do. Remove a module from the string in `SkBuildSetup` when it is ported. Result panel: map title / opponents from the played setup.
- **Saves**: header `#! skirmish 1` + the FormatSkirmish lines; `ParseSave` ignores `skirmish ...` lines in the order count; load = `StartSkirmish(setup)`
  with the save as replay + the hash check; the save browser accepts skirmish saves when the map pack exists; pause menu Save Game enabled.
- **Tests**: `native/tests/skirmish_game/run.sh` (gate 51 in run_host_tests.sh; needs the game packs, NOT RUN otherwise): both maps start, conquest
  victory, save at tick 100 / load / hash ok / trace identical (7 checks PASS). `tests/saveload/run.sh` all PASS (campaign unchanged). Gate 49:
  28 / 28 fixtures identical with the new packs (`D2K_SKIRMISH_OUT=gamedata/d2k-out-skirmish-game`). Full run_host_tests.sh NOT RUN (as told).
- Screenshots (Linux, SDL dummy, `--skirmish` / `--input` / `--shot`): `/home/mirek/OpenRA/gamedata/d2k-out-skirmish-game/shots/` -- lobby 2p / 4p teams,
  start in worm-graveyard as atreides red / harkonnen blue / ordos green / atreides yellow (`start-*.png`, `colours-all.png`), a built atreides base
  (`base-atreides-red.png`), 4-player team start (`start-4p-teams.png`), conquest `victory.png`.
- Not done / open: shared sounds pack (size), WarpOS emulator and board runs (memory: ~9 MB sprites + ~9 MB PCM + the 22 MB pack file cached by the OS),
  `gamespeed` order latency, AI squads / support (packages B / C), the thumper crate and ally build radius (sim deviations of the world agent).
- Outside the repo: `gamedata/d2k-out-skirmish-game/` (4 skirmish game packs, ui.pack rebuilt with the skirmish map list, a copy of music.pack,
  skirmish.palette(+.map), shots/; revert: rm -r), scratchpad files. No processes left running.
