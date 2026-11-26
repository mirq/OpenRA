// platform/platform_frame.h -- shared frame state (porting manual, §Structuring):
// the buffer the renderer draws into, its palette, and the pacing rate.
//
// The renderer (engine side, later milestones) writes indexed pixels here; the
// platform backend presents it. Format decision per plan §1: 8-bit indexed
// framebuffer + palette, player colours as palette remap -- D2k sprites are
// paletted R8, and the manual says draw in the format the program already has.

#ifndef OPENRA_NATIVE_PLATFORM_PLATFORM_FRAME_H
#define OPENRA_NATIVE_PLATFORM_PLATFORM_FRAME_H

#include <stdint.h>

namespace openra_port {

// Palette entries are neutral 0x00RRGGBB. Backends translate once per change:
// SDL to SDL_Color, WarpOS to LoadRGB32's 32-bit-per-channel format.
// Index 0 is the transparent/clear colour (transparency index, plan §3).
static const int kFramePaletteSize = 256;
static const uint32_t kPaletteTransparent = 0x00000000u;

struct FrameBuffer
{
    uint8_t* pixels;  // width*height indexed bytes, row pitch == width
    int width;
    int height;

    uint32_t palette[kFramePaletteSize];
    // Incremented on every palette change; Present() uploads only when this
    // differs from what the screen last got (manual: LoadRGB32 only on change).
    uint32_t paletteGen;

    bool Init(int w, int h);
    void Shutdown();
    void Clear(uint8_t index);
    void SetPaletteColor(int index, uint32_t rrggbb);

    // Fill with the M0 self-test pattern: 8 colour bars + column gradient.
    // Replaced by the real renderer in M3; kept as the hello-world picture.
    void DrawTestPattern(uint32_t frameIndex);

    // Marks the palette changed (bumps paletteGen). Present() picks it up.
    void MarkPaletteDirty() { ++paletteGen; }
};

// Frame pacing: display at 50 Hz; the D2k sim runs at 25 ticks/s
// (40 ms per tick, mods/d2k/mod.yaml GameSpeed default, plan §3). The
// 80->20 ms ladder becomes a pack config entry in M3.
static const uint32_t kFrameRateHz = 50;
static const uint32_t kFramePeriodUs = 1000000u / kFrameRateHz;
static const uint32_t kSimTickPeriodUs = 40000;

} // namespace openra_port

#endif // OPENRA_NATIVE_PLATFORM_PLATFORM_FRAME_H
