// platform/platform.h -- the platform interface (porting manual, §Structuring).
//
// Everything OS-facing goes through this small interface. Two macros control
// which backend compiles (manual: use a capability macro AND a library macro):
//   OPENRA_PORTABLE_BUILD - the portable program; defined by both makefiles
//   OPENRA_SDL_BUILD      - only around code that calls SDL; Linux build only
// The WarpOS build defines the first and never the second, so every SDL call
// is compiled out, and a stray #include <SDL.h> fails (its headers are off
// the WarpOS include path entirely).
//
// Rules this interface encodes from the manual:
//  - One thread. PollEvents/Present/NowUs are called from the main loop only.
//  - OS calls per frame are budgeted (manual §Performance): Present is the
//    frame's copy, PollEvents touches the OS only when signalled.
//  - Short waits spin on the PPC timebase (SleepUs), never sleep through the OS.

#ifndef OPENRA_NATIVE_PLATFORM_PLATFORM_H
#define OPENRA_NATIVE_PLATFORM_PLATFORM_H

#include <stdint.h>
#include "input.h"

namespace openra_port {

class Platform
{
public:
    virtual ~Platform() {}

    // Open the screen at width x height.  Depth is decided by the backend:
    // 8-bit LUT8 preferred on WarpOS (manual §Video); SDL mirrors that by
    // keeping an 8-bit indexed surface and letting SDL convert on blit.
    // Returns false on failure (the caller logs and exits).
    virtual bool InitScreen(int width, int height, const char* title) = 0;

    // Screen-less operation is legal (M0 hello-world on the board runs
    // headless; the screen arrives in M2). Returns false when unavailable.
    virtual bool ScreenAvailable() const = 0;

    virtual void Shutdown() = 0;

    // Monotonic microseconds. On WarpOS: the PPC time base (wos_clock.c), no 68k trip for time.
    virtual uint64_t NowUs() = 0;

    // Wait ~us microseconds. Waits under a frame spin on the clock
    // (manual §Timing: WaitTime overslept ~13 ms; spin instead).
    virtual void SleepUs(uint32_t us) = 0;

    // Upload the palette and present the finished frame. Call once per frame,
    // after the renderer is done. Palette uploads only when changed (the
    // implementation tracks the last palette generation).
    virtual void Present(const struct FrameBuffer& fb) = 0;

    // Drain pending events into the engine input state, once per frame.
    // On WarpOS this is one SetSignal(0,0) plus GetMsg/ReplyMsg only when the
    // window's signal bit is set (manual §Input: do not drain blindly).
    virtual void PollEvents(InputState& in) = 0;

    // Sound output: native interleaved 16-bit stereo blocks pulled from `render`. *rate is the
    // wish; the device's rate comes back. mode: backend device mode (the AHI audio ID), 0 = the
    // system default. False: no sound (the game runs silent).
    typedef void (*AudioRender)(int16_t* stereo, uint32_t frames);
    virtual bool OpenAudio(uint32_t* rate, uint32_t mode, AudioRender render)
    {
        (void)rate; (void)mode; (void)render;
        return false;
    }
    // Keeps the output fed from the frame loop (no audio thread: AGENTS.md). Once a frame.
    virtual void PumpAudio() {}

    // Backend name for the startup log line ("sdl2" / "warpos").
    virtual const char* BackendName() const = 0;

    // Path of the run log. Manual §Files: config, logs and saves live beside the program
    // (PROGDIR: on AmigaOS), never relative to the shell's current directory -- a bare
    // "openra.log" landed in whatever directory the launching shell happened to be in, and
    // the stats of a windowed run were lost (2026-11-27). The string has static lifetime.
    virtual const char* LogFilePath() const = 0;
};

// One backend per file. The makefile picks exactly one.
Platform* CreatePlatformSDL();  // platform_sdl.cpp   (OPENRA_SDL_BUILD)
Platform* CreatePlatformWos();  // platform_wos.cpp   (WarpOS; screen in M2)
Platform* CreatePlatformM68k(); // platform_m68k.cpp  (OPENRA_M68K_BUILD: headless 68k, M6 gate)

} // namespace openra_port

#endif // OPENRA_NATIVE_PLATFORM_PLATFORM_H
