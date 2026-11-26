Vendored tools
==============

`tools/elf2warpos/` — `elf2warpos.c`, `stub.inc`, `stub.s` (CANONICAL CONVERTER)
  Copied on 2026-11-22 from `/home/mirek/civctp2/ctp2_code/os/amiga/warpos/elf2warpos/`
  (the same converter project the plan references as "OpenSWOS"; PORTING-WARPOS.md §5 M0
  wanted these vendored). The Makefile.wos builds it with the host cc into
  `build/host/elf2warpos` (`elf2warpos-stub` target remakes stub.inc from stub.s; needs
  `/opt/amiga` m68k binutils).

  **Measured reason for choosing the C tool over the python twin** (2026-11-22, Amiberry
  CyberStorm PPC emulation): the python tool's embedded 992-byte 68k stub is an older
  Sonnet-era variant. On this WarpOS its own OpenLibrary("powerpc.library", 14) fails
  (instrumented stub returned RC 21), so every python-converted binary died with
  "failed returncode 20" before running a single instruction of ours. The C tool's
  1008-byte stub (STK! footer layout) runs: with it, `openra_native --sim 1000` on the
  emulated PPC produced a trace byte-identical to the C# reference. The python tool was
  also byte-identical to the C tool at the *file/layout* level on a small input (its
  simulate_load comparison skips hunk 0 — the stub — which is exactly where they
  differ). Lesson recorded in PORTING-WARPOS.md §8: validate converters by *running*
  the output, not by comparing files.

Removed this day:
  `elf2warpos.py`, `simulate_load.py`, old `stub.s` (the python converter pair) —
  kept out of the tree; the C tool's `--dump` covers inspection. History in git.

`tools/deploy/deploy.sh`
  Break → copy → CRC → SetEnv → Run skeleton per manual §Testing. Needs the board's
  network path (plan §9, still open): `WOS_BOARD_HOST` + `WOS_BOARD_PATH`.

Emulation notes (for running the tests without a board)
  - WarpOS needs JIT in Amiberry: `cachesize=16384` (a `cachesize=0` config makes every
    WarpOS task hang in RunPPC). The proven config is civctp2's
    `build/amiberry-xephyr.uae`, driven from a nested Xephyr display (see the
    amiberry-xephyr skill); the amiga-mcp profile's `Best_warpos_a4000.uae` was fixed to
    match (cachesize, plus the CSPPC board ROM which was a 0-byte broken download —
    replaced by `ralphschmidt-cyberstorm-ppc-4471-v1.8.rom` on 2026-11-22).
  - `Dev:` on the emulated Amiga is a bind of `/home/mirek/Amiberry/share/Dev` — deploy
    by copying there, run from an AmigaShell in `Dev:OpenRA`.
  - newlib stdout on WarpOS may be serial-routed (silent on the console): diagnostics
    use files + return codes (`openra_native --dos-test` writes files, `--smoke <n>`
    prints stage markers), read back through the bind.
