# Porting SDL applications to Amiga WarpOS

Oct 22, 2026 · @Mirek Michalak

## Overview

The fastest way to port an SDL program to WarpOS is to stop using SDL and give it a thin platform layer that calls the Amiga OS directly: cybergraphics for the screen, IDCMP and lowlevel.library for input, AHI for sound, powerpc.library for time. This manual is what porting OpenSWOS (a C port of Sensible World of Soccer, SDL2 on PC) to a Sonnet MPC7410 with Picasso96 taught; the game now plays at a full 50 Hz there.

WarpOS runs PowerPC code beside a 68k AmigaOS. The PPC does the work; every OS call is a trip to the 68k side and back. That one fact shapes most of the advice below.

Why not use the SDL 1.2 that ships with the WarpOS SDK:

- **It is SDL 1.2**, so an SDL2 program needs its video, audio and event code rewritten anyway.
- **It hides the expensive part.** Each SDL call can turn into several OS calls, each one a context switch with a full cache flush. A hand-written layer makes a handful per frame.
- **It does not know RTG timing.** The real limits (flip cost, refresh rate, where the vertical blank is) have to be measured on the card, which needs direct access.

What a typical SDL program needs replaced, and with what:

| SDL part | WarpOS replacement |
| --- | --- |
| `SDL_CreateWindow`, renderer, texture upload | `OpenScreenTags` on an 8-bit (or 16/32-bit) RTG mode, rows copied under `LockBitMapTagList` |
| `SDL_SetPaletteColors` | `LoadRGB32` on the screen's ViewPort |
| `SDL_PollEvent` (keyboard) | A backdrop window with `IDCMP_RAWKEY` |
| `SDL_GameController`, joystick | `lowlevel.library` `ReadJoyPort` |
| `SDL_OpenAudioDevice` callback | `ahi.device` in library mode: a looping sample used as a ring |
| `SDL_GetTicks`, `SDL_Delay` | `GetSysTimePPC`, and spin-waits on the PPC timebase |
| `SDL_CreateThread`, timers | None: make the program single-threaded |
| `SDL_RWops`, base path | newlib stdio, `PROGDIR:` |

## Toolchain and compiler flags

Cross-compile on Linux with `ppc-amigaos-gcc` 8.4 from adtools, with the MOS2WOS overlay. The overlay supplies WarpOS's newlib, `startupwos.o`, and the `proto/` inline stubs that turn an OS call into a 68k call. The program is linked as a relocatable ELF (`ld -r`, ET\_REL) and converted to an Amiga hunk executable afterwards (next section).

The flags that are not optional, and the bug each one prevents:

| Flag | Why |
| --- | --- |
| `-mcpu=603e` | Runs on every WarpOS board, from the Blizzard/CyberStorm PPC 603e to a Sonnet G4. |
| `-fsigned-char` | `char` is unsigned on PPC. Code written on x86 or m68k assumes signed. |
| `-fno-common` | The ET\_REL check refuses COMMON symbols, which GCC 8 makes by default. |
| `-msdata=none -G0` | No small-data relocations; the ELF-to-hunk converters cannot translate them. |
| `-fno-jump-tables` | Keeps switch tables from producing relocations the converter does not handle. |
| `-Uamiga -Uamigaos` | The compiler predefines `amiga` as a macro; any variable called `amiga` breaks. |
| `-fno-strict-aliasing` | Older game and emulator code type-puns freely. |

Two more rules:

- **Take the SDK's SDL headers off the include path.** MOS2WOS puts SDL 1.2 under `-isystem .../include/sdl`. Remove it (for example with `$(subst ...)` on the SDK's CPPFLAGS), or a forgotten `#include <SDL.h>` compiles against SDL 1.2 instead of failing.
- **Wrap every Amiga header in `#pragma pack(push, 2)` / `#pragma pack(pop)`.** AmigaOS structures are laid out for the 68k (2-byte alignment). PPC GCC aligns to 4, so without the pragma a struct field read from the OS is at the wrong offset.

```c
#pragma pack(push, 2)
#include <exec/types.h>
#include <intuition/intuition.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/cybergraphics.h>
#include <powerpc/powerpc.h>
#include <powerpc/powerpc_protos.h>
#pragma pack(pop)
```

Link `startupwos.o` first: the loader jumps to the start of the first code hunk, and a reordered link dies before `main()`. Keep an unstripped copy of the link for `addr2line`; strip only the debug sections from what you convert, never the symbols.

### C++ with the SDK's libstdc++

A C++ program links the SDK's prebuilt libstdc++.a, and four things in it break an ET\_REL WarpOS build. All four came up porting DOSBox 0.74.

| Problem | Symptom | Fix |
| --- | --- | --- |
| The runtime's unwind tables (.eh\_frame in libstdc++ and libgcc) use R\_PPC\_REL32 | The ET\_REL check fails with thousands of REL32 relocations | Build with -fno-exceptions and discard .eh\_frame and .gcc\_except\_table in the link script; replace throw/catch with a setjmp/longjmp exit path |
| COMDAT section groups: every inline function and template gets its own .group | binutils 2.23 ld -r keeps them, about 4,000 sections, each a hunk | objcopy -R .group on every C++ object and on a copy of libstdc++.a before linking |
| libstdc++'s cow-stdexcept.o refers weakly to the transactional-memory runtime (*ITM*\*, \_ZGTtnaj) | Undefined weak symbols fail the ET\_REL check | Small stubs that abort; nothing calls them |
| The SDK's bits/gthr-default.h declares a 64-byte \_\_gthread\_mutex\_t (a 60-byte union plus int incond), but libstdc++.a was built with 60 bytes | Every class holding a mutex is 4 bytes off between your code and the library: the first std::ifstream crashed in std::locale::operator= with DAR 0 | A copy of the header without incond, earlier on the include path (-I before the SDK's -isystem) |

The mutex mismatch shows only at run time, so check it once: compile a file with sizeof(std::filebuf) and compare it with what the library's code uses (DOSBox: 176 from the headers, 172 in the library, whose filebuf constructor clears a 60-byte mutex).

## Making a runnable program

A WarpOS executable is an ordinary Amiga hunk file: a 68k stub that opens `powerpc.library`, applies the PPC relocations and starts the PPC code with `RunPPC`. The usual converter is `Elf2Exe2`, which runs on the Amiga only (it needs ixemul). OpenSWOS replaced it with `tools/elf2warpos/elf2warpos.py`, and civctp2 later rewrote that in C (`ctp2_code/os/amiga/warpos/elf2warpos/elf2warpos.c`, with the 68k stub assembled into `stub.inc`). Both build the same layout on Linux. **Use the C converter with its current 1008-byte stub** (the one ending in the `STK!` footer). The older 992-byte stub embedded in some copies of `elf2warpos.py` failed on a CyberStorm PPC (tested in Amiberry, 2026-11-22). Its own `OpenLibrary("powerpc.library", 14)` failed, so every program it converted exited with "failed returncode 20" before `main()`. The OpenRA port vendors the C converter in `native/tools/elf2warpos/`.

The layout:

| Hunk | Contents |
| --- | --- |
| 0, CODE | The 68k stub |
| 1, BSS | Empty (ELF section 0) |
| 2 to n-2 | Every allocated ELF section, `.text` first |
| n-1, DATA | The relocation table the stub applies |

Only four relocation types appear with the flags above: `R_PPC_ADDR32`, `R_PPC_ADDR16_LO`, `R_PPC_ADDR16_HA` and `R_PPC_REL24`. Treat any other as an error, not something to guess at.

The stub does two jobs that a plain conversion misses:

1. **Copy the hunks into `MEMF_PPC` memory.** On a Sonnet (and other boards where the PPC has its own RAM) the PPC can execute only from its own memory. If `LoadSeg` put a hunk elsewhere, the first jump is an ISI exception (`SRR1 $4000F030`). Allocate with `MEMF_PPC`, copy, relocate there. A board without `MEMF_PPC` memory (CyberStorm PPC, Blizzard PPC, where the PPC runs from any fast RAM) must run the hunks where `LoadSeg` put them; the current stub does that.
2. **Give the program a real stack.** The Shell's default stack is 4 KB; a ported program usually wants far more. Swap in 1 MB with `StackSwap` before `RunPPC`, so nobody has to type `Stack` or edit an icon.

Check a converter by loading its output: OpenSWOS's `simulate_load.py` lays out the hunks and applies the relocations the way the stub does, then compares the result with what `Elf2Exe2` produced, byte for byte. **That check does not cover the stub:** it compares hunks 1 to n-1 and skips hunk 0. Two converters can pass it and still differ exactly where a program fails to start. So also *run* the output: a converter is accepted only after a trivial program converted with it (`int main(void){ return 7; }`) returns 7 on a PPC board or in the emulator. To inspect an executable's hunks and relocation table, use `elf2warpos --dump EXE`.

## Structuring the code

Put every SDL call behind a small platform interface first, on the PC, where it is easy to test; then write a WarpOS version of that interface. Do the split on the PC build and keep it working: the program's own logic stays shared, and only the backends differ.

Use two macros rather than one:

- **A capability macro** (OpenSWOS: `SWOS_CHUNKY_BUILD`) for "the hosted, portable program": libc, the software renderer, file formats.
- **A library macro** (`SWOS_SDL_BUILD`) only around code that actually calls SDL.

The WarpOS build defines the first and not the second, so everything portable stays in and every SDL call is out. A backend file is then gated like this:

```c
#if defined(SWOS_CHUNKY_BUILD) && !defined(SWOS_SDL_BUILD)
/* platform_wos.c: the WarpOS screen, clock and event loop */
#endif
```

The split OpenSWOS ended with:

| File | Role |
| --- | --- |
| `platform_frame.c` | Shared: which buffer holds the finished frame, its palette, the pacing rate |
| `platform_sdl.c` / `platform_wos.c` | The screen, clock, event loop and frame pacing |
| `input_sdl.c` / `input_wos.c` | Keyboard and joysticks into the program's own input state |
| `audio_sdl.c` + `audio_out.h` | Shared mixer; only its output was split off |
| `audio_wos.c` | The AHI output |
| `netplay_offline.c` | Stubs for features the port leaves out (online play) |

Two habits that save time:

- **Exclude SDL-only files by name in the WarpOS makefile, and fail the build when a listed name no longer exists.** A renamed file then cannot silently start compiling.
- **Split mixers and renderers at their output, not their top.** OpenSWOS's mixer kept every line; only the "hand this buffer to the sound device" step became `AudioOut_*`, with an SDL and an AHI version.

## Video

Draw into your own buffer in main memory, as most SDL programs already do, and copy it to an RTG screen once a frame. Use the CyberGraphX API (`cybergraphics.library` v41+); Picasso96 provides it too, so one backend covers both.

**Pick the pixel format the program already draws.** An 8-bit palette program gets an 8-bit LUT8 screen and copies its bytes as they are. A 16- or 32-bit program should open a mode of that depth: converting pixels on the PPC every frame costs more than the copy.

### Choosing the mode

Offer these in order, first match wins:

1. An ASL screen-mode requester when the user asks for it (`AllocAslRequestTags(ASL_ScreenModeRequest, ...)`), saved to `ENVARC:` so it is asked once.
2. A mode id from an environment variable.
3. A setting in the program's config file.
4. A ladder of sizes, smallest that fits first.

**Check every mode, whatever its source.** `BestCModeIDTagList` never fails: when nothing fits it hands back a native chipset mode. Accept a mode only if all of these hold:

```c
IsCyberModeID(id)
&& GetCyberIDAttr(CYBRIDATTR_DEPTH, id) == 8
&& GetCyberIDAttr(CYBRIDATTR_BPPIX, id) == 1
&& GetCyberIDAttr(CYBRIDATTR_WIDTH, id)  >= picture_w
&& GetCyberIDAttr(CYBRIDATTR_HEIGHT, id) >= picture_h
```

### Opening the screen

`OpenScreenTags` with `SA_DisplayID`, `SA_Depth`, `SA_Quiet`, `SA_ShowTitle FALSE` and no `SA_BitMap` (the card owns its memory). Open a borderless backdrop window on it with `WA_IDCMP, IDCMP_RAWKEY` for the keyboard. Call both `ScreenToFront` and `ActivateWindow`: one does not imply the other. Centre a picture smaller than the mode and clear the border to colour 0.

### Showing a frame

Lock the screen's bitmap, copy the rows, unlock:

```c
APTR h = LockBitMapTags(bm, LBMI_BASEADDRESS, &base, LBMI_BYTESPERROW, &bpr,
                        LBMI_PIXFMT, &fmt, TAG_END);
/* nothing but the copy in here */
for (y = 0; y < h_px; y++)
    memcpy(base + (y0 + y) * bpr + x0, frame + y * w, w);
UnLockBitMap(h);
```

- **Between lock and unlock: only the copy.** No OS call, no logging, no early return. Read base and pitch again on every lock; they can change.
- **Copy only the rows that changed** when that is cheap to know. A full 336x272 copy took about 3 ms on the Sonnet.
- **Keep a fallback.** If the lock gives no 8-bit surface, `WriteLUTPixelArray` takes the chunky buffer and a colour table directly.
- **Call `LoadRGB32` only when the palette changed.** It is an OS call like any other.

### Double buffering: measure before you trust it

`AllocScreenBuffer` (`SB_SCREEN_BITMAP` and `SB_COPY_BITMAP`) plus `ChangeScreenBuffer` is the textbook way to avoid tearing. On the tested Sonnet + Picasso96 2.495 every `ChangeScreenBuffer` cost about 18.5 ms, wherever the beam was, with both buffers in card memory. At 50 Hz that leaves 1.5 ms for everything else.

So time the flip at startup (OpenSWOS takes the cheapest of 8 flips), use double buffering only when it is cheap (4 ms or less), and copy into the visible buffer otherwise. Give the user switches to force either way. Do not wait for the buffers' SafeMessage/DispMessage: on this machine that halved the frame rate.

## Timing and display pacing

Take time from the PPC itself and never sleep through the OS inside a frame. `GetSysTimePPC` reads the PPC timebase without leaving the PPC:

```c
static uint64_t now_us(void)
{
    struct timeval tv;
    GetSysTimePPC(&tv);
    return (uint64_t)tv.tv_secs * 1000000u + tv.tv_micro;
}
```

- **Spin for short waits.** `WaitTime` overslept by about 13 ms on the Sonnet. OpenSWOS spins on `now_us()` for any wait under 21 ms. A spinning PPC costs the 68k nothing.
- **No threads.** SDL programs often run a timer or audio thread. Fold that work into the main loop instead: OpenSWOS calls its 50 Hz "interrupt" from the frame loop, on a deadline. Count ticks due since the last call and run at most two; a throttle like "no tick within 18 ms of the last" lost ticks and ran the game at 40 Hz.

### The RTG display is not the chipset's

`WaitTOF` and `WaitBOVP` follow the native Amiga display, not the graphics card. They tell you nothing about when the RTG screen refreshes. What does follow the card: `ChangeScreenBuffer` returns at the card's vertical blank.

So measure the real refresh once at startup:

1. Flip between two screen buffers 100 times on a black screen (two seconds) and record when each flip returns.
2. Take the median interval, so a missed blank or a late return does not move it.
3. Number each flip by the refreshes since the first, and fit a least-squares line through the 100 times. Its slope is the period, to a fraction of a microsecond.
4. Shift the line down to the earliest return: a return is never early, so the earliest is nearest the blank itself. That gives the moment of one vertical blank.

On the tested monitor the "50 Hz" mode measured 19690 µs, about 50.7 Hz. A program paced at exactly 50.0 showed a frame twice every 1.4 s. An estimate from only 14 flips was about 60 µs out, and a tear drifted across the screen every few seconds.

When the measured rate is close to the program's rate (OpenSWOS allows 4%), pace the frames by the display instead:

- Use the display period as the frame period, carrying the fractional microsecond from frame to frame.
- Start the first frame just after a measured blank, plus an adjustable phase.
- When far behind, skip whole periods, so the phase is kept.
- Give the user a switch to pace by the clock instead.

## Input

Read the keyboard from the window's message port and joysticks from `lowlevel.library`, and touch the OS only when there is something to read.

**Keyboard.** The backdrop window delivers `IDCMP_RAWKEY` messages. The code is an Amiga raw scancode, with bit 7 (`IECODE_UP_PREFIX`, 0x80) set on release. Map scancodes to the program's key codes with a 128-entry table, where SDL used `SDL_Scancode`.

Do not drain the port every frame. Check its signal bit with one `SetSignal(0, 0)`, which also gives you CTRL-C (`SIGBREAKF_CTRL_C`) for quitting, and call `GetMsg`/`ReplyMsg` only when the bit is set.

**Joysticks and pads.** `ReadJoyPort(port)` returns the state of a joystick, mouse or CD32 pad: `JP_TYPE_*` in the top bits, then direction and button bits. Map them to SDL's game-controller model like this:

| `ReadJoyPort` bit | Typical SDL equivalent |
| --- | --- |
| `JPF_JOY_UP/DOWN/LEFT/RIGHT` | D-pad or left stick |
| `JPF_BUTTON_RED` | A / fire |
| `JPF_BUTTON_BLUE` | B |
| `JPF_BUTTON_PLAY` | Start / pause |
| `JPF_BUTTON_GREEN`, `YELLOW`, `FORWARD`, `REVERSE` | X, Y, shoulders |

Each `ReadJoyPort` is a trip to the 68k. Read a port every frame only while something answers in it; look at an empty port again about once a second, and not at all while the time-critical part of the program runs (a match, a level). Log any read that takes longer than 3 ms: on the test machine slow reads came from the 68k being busy, not from the port.

## Audio

Replace the SDL audio callback with a ring buffer that AHI plays forever and the PPC fills from the main loop. A frame then makes no call to the 68k at all. This is how the WarpOS Quake ports do it (quake3amiga's `amiga_snd.c`).

Setup, once:

1. `OpenDevice(AHINAME, AHI_NO_UNIT, ...)` to get `AHIBase`.
2. `AHI_AllocAudio` with `AHIA_AudioID AHI_DEFAULT_ID`, the mixing rate (22050 Hz is a safe default, since AHI mixes on the 68k), 1 channel, 1 sound.
3. Allocate the ring (OpenSWOS: 16384 stereo 16-bit frames, 0.74 s) and `AHI_LoadSound` it as an `AHIST_DYNAMICSAMPLE` of type `AHIST_S16S`.
4. `AHI_ControlAudio(..., AHIC_Play, TRUE)`, then `AHI_Play` the sample looping on channel 0.
5. Install an `AHIET_CHANNELINFO` effect with `AHI_SetEffect`. AHI calls its hook on every mix with the play offset.

The hook runs on the 68k, so it must be 68k code. A ten-word blob that stores the offset in the hook's `h_Data` is enough:

```c
/* hook->h_Data = info->ahieci_Offset[0]; return 0; */
static unsigned short hook_code[] = {
    0x48e7, 0x0020, 0x2448, 0x2029, 0x000c, 0x2540, 0x0010, 0x7000, 0x245f, 0x4e75
};
```

Each frame, on the PPC:

- **Read the play position past your own cache**: `dcbf` the line holding `h_Data`, then `sync`, then read it.
- **Write ahead of it**, as much as the program's mixer produced. If the writer has fallen more than half a ring behind (a long stall), restart it a little ahead of the player (512 frames) instead of playing stale sound.
- **Flush what you wrote**: `dcbf` every 32-byte line of the written range, then `sync`. The 68k does not see the PPC's data cache.

```c
static void flush_range(const void *addr, uint32_t len)
{
    uintptr_t a = (uintptr_t)addr & ~(uintptr_t)31;
    uintptr_t end = ((uintptr_t)addr + len + 31) & ~(uintptr_t)31;
    for (; a < end; a += 32)
        __asm__ __volatile__ ("dcbf 0,%0" : : "r" (a) : "memory");
    __asm__ __volatile__ ("sync" ::: "memory");
}
```

Shut down in reverse: cancel the effect (`AHIET_CHANNELINFO | AHIET_CANCEL`), stop playback, `AHI_UnloadSound`, `AHI_FreeAudio`, `CloseDevice`.

## Files, paths and logging

newlib's stdio works for reading and writing files, but its path handling is not POSIX, and a few calls are dangerous.

- **No `./` prefixes.** The WarpOS newlib does not accept `./data/file`. Join paths with a helper that writes `data/file`, and grep the program for `"./` and `"../` (AmigaDOS writes the parent directory as `/`).
- **Never `chdir` through newlib.** It unlocked the Shell's own current-directory lock, which ended in an `AN_MemoryInsane` crash. To run from the program's own drawer, use `Lock("PROGDIR:", ACCESS_READ)` and `CurrentDir`, and restore the old lock at exit.
- **Keep config, logs and saves beside the program** (`PROGDIR:`), the Amiga convention, instead of SDL's `SDL_GetPrefPath` locations. Create `save/` yourself or ship it empty: the program may not create directories.
- **Settings from the environment.** `getenv` reads `ENV:` variables, which the user sets with `SetEnv NAME value`. Write persistent choices (such as the screen mode) to `ENVARC:` too.
- **Byte order is big-endian**, as on the 68k. A program written only for x86 needs every binary file read and network field checked.

**Logging.** Do not write the log line by line: a log line per menu move written straight to disk cost 60 ms a frame. Collect it in a memory buffer and write it out every 2 s and at exit. Optionally copy it to a public message port, which a remote tool can read while the program runs.

Every stdio read and seek is a dos.library call, so many small reads are many trips to the 68k. DOSBox mounting a 20 MB disk image (imgmount) does a seek and a 512-byte read per sector: Warcraft's start had not finished after more than a minute. The same files mounted as a drawer, read in the game's own large chunks, started in under 25 seconds. Read in big blocks, or give the FILE a large buffer with setvbuf.

## Performance

Count the OS calls per frame and get them down to a handful. On WarpOS every call from PPC code switches to the 68k and back, and the MOS2WOS `proto/` stubs flush the whole cache both ways (`IF_CACHEFLUSHALL`). The CPU work of a port is rarely the problem; the calls are.

The per-frame budget OpenSWOS ended with:

| Call | When |
| --- | --- |
| `LockBitMapTags` / `UnLockBitMap` | Every frame |
| `SetSignal(0, 0)` | Every frame: window messages and CTRL-C in one |
| `GetMsg` / `ReplyMsg` | Only when the window's signal is set |
| `ReadJoyPort` | Only for ports with a device in them |
| `LoadRGB32` | Only when the palette changed |
| `ChangeScreenBuffer` | Only when a flip was measured cheap |

Everything else stays on the PPC: the clock (`GetSysTimePPC`), the waits (spinning), the sound ring (memory plus cache flushes).

What else to know:

- **A busy 68k slows the PPC program.** Each OS call waits for the 68k side. On the test machine 40 to 60 ms frames turned out to be a network bridge pulling log files over the 68k, not the program. Rule that out before profiling.
- **Do not wait on OS messages you do not need.** Waiting for screen-buffer SafeMessages halved the frame rate.
- **Measure on the board, and log it.** OpenSWOS writes a stats line every 250 frames: where the frame time went (work, events, audio, copy, wait), how many frames were late, the slowest, flip counts. Most of the fixes above came from those lines.

### What the SDK's SDL 1.2 costs, measured

DOSBox 0.74 on its SDL frontend spent only 5 to 15% of the PPC's time emulating. The rest went to SDL's calls into the OS and to idle waits its own speed control added (last bullet below). Measured on an A4000 with an MPC7410 and a Radeon 9200, running Warcraft fullscreen on a 640x480 screen:

| SDL call | What it does on WarpOS | Share of time |
| --- | --- | --- |
| SDL\_PumpEvents, and every SDL\_PollEvent (each one pumps) | One 68k call that drains the window and also reads the joystick with lowlevel.library: 3.5 to 4 ms each | 35 to 43% polled 100 times a second; 20% at 50 a second |
| SDL\_LockSurface, SDL\_UpdateRects, SDL\_Flip | Several 68k calls per presented frame | 30 to 40% at about 35 frames a second |
| SDL\_SetColors (8-bit screens) | One LoadRGB32, which blocked for milliseconds | 23 to 28% while the game faded its palette every frame |
| SDL\_GetTicks | GetSysTimePPC, no 68k call | Negligible |
| SDL\_Delay | Spins on GetSysTimePPC for short waits | Negligible |

Other things the SDK's SDL does that a port has to know:

- keysym.scancode is the Amiga raw key, not a PC or X11 scancode. Code that maps scancodes (DOSBox's usescancodes) types the wrong keys; use keysym.sym.
- A window surface is not drawn until rectangles are updated. A program that updates only changed rows leaves never-changed areas showing what was behind the window.
- A program that adapts its own speed (DOSBox's cycles=max) reads OS-call stalls as slowness and throttles itself: it settled at 200 to 4,000 emulated cycles per millisecond where the game needs about 10,000.

The profile came from timebase buckets (mftb) around each part of the main loop, written to T: every 5 seconds.

## Testing, debugging and a checklist

Emulated PPC (WinUAE) will not show the real card's flip cost or refresh, so test on the real board and make each test run without anyone at the keyboard.

Emulation is still useful for correctness and start-up problems. With Amiberry's CyberStorm PPC (QEMU core), three things must be right, or every WarpOS program hangs in `RunPPC` and can't be stopped:

- the JIT is on (`cachesize=16384`)
- the board ROM is a real 128 KB CyberStorm PPC ROM, not an empty file
- `cpuboard_type=CyberStormPPC`

Check that a known-good WarpOS program starts before debugging your own. Also, under emulation `GetSysTimePPC` may not advance, and newlib's stdout may not reach the Shell window. Have test runs write files and return codes. The OpenRA port's setup is described in `docs/porting-test-environment.md`.

- **Automate the deploy.** OpenSWOS used a script that stops the running copy (Break), copies the new binary over the network, sets environment switches with `SetEnv`, deletes the old log and starts the program with `Run`. Check the copy with a CRC before running it.
- **Add a self-running mode.** `SWOS_AUTO_MATCH=<n>` skips the intro and menus and plays computer-against-computer matches, so performance can be measured with nobody playing.
- **Read crashes with `addr2line`.** A PPC exception gives an address; look it up in the unstripped link. `SRR1 $4000F030` on the first instruction means code outside `MEMF_PPC` memory.
- **Put a build stamp in the log's first line** (commit hash, `-dirty` when the tree had changes), so every log says which binary produced it.
- **Log your measurements at startup** (flip cost, measured refresh, chosen mode), so a report from another machine can be read without asking.

### Porting checklist

- [ ] SDL calls behind a platform interface, PC build still working
- [ ] Capability and library macros split; SDL-only files excluded by name
- [ ] SDK's SDL headers removed from the include path
- [ ] Flags: `-mcpu=603e -fsigned-char -fno-common -msdata=none -G0 -Uamiga -Uamigaos`
- [ ] Amiga headers inside `#pragma pack(push, 2)`
- [ ] Converter: hunks copied to `MEMF_PPC` (run in place where there is none), 1 MB stack, unknown relocations are errors; current stub; a converted `return 7` program actually returns 7
- [ ] Screen mode checked (CyberGraphX id, depth, bytes per pixel, size); ASL option saved to `ENVARC:`
- [ ] Frame copy under `LockBitMapTags`, nothing else inside the lock; `WriteLUTPixelArray` fallback
- [ ] Flip cost measured before double buffering is used
- [ ] Display refresh measured from flips; frames paced by it when close to the program's rate
- [ ] Waits spin on `GetSysTimePPC`; no threads
- [ ] Keyboard from `IDCMP_RAWKEY`, port drained only when signalled; CTRL-C quits
- [ ] `ReadJoyPort` only for live ports
- [ ] AHI ring with a `CHANNELINFO` hook; `dcbf` + `sync` on every shared line
- [ ] No `./` paths, no newlib `chdir`; files beside the program
- [ ] Log buffered in memory, build stamp in its first line
- [ ] Big-endian file and network reads checked
- [ ] A self-running test mode
