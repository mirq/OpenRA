// platform/platform_frame.cpp -- shared frame buffer + palette + test pattern.
#include "platform_frame.h"

#include <string.h>

namespace openra_port {

bool FrameBuffer::Init(int w, int h)
{
    if (w <= 0 || h <= 0)
        return false;
    // One allocation, bounded (M0 test pattern only; real budgets arrive with
    // the M3 tile/sprite caches). 640x480 = 300 KB.
    pixels = new uint8_t[w * h];
    width = w;
    height = h;
    paletteGen = 0;
    Clear(0);
    for (int i = 0; i < kFramePaletteSize; ++i)
        palette[i] = kPaletteTransparent;
    return true;
}

void FrameBuffer::Shutdown()
{
    delete[] pixels;
    pixels = NULL;
    width = 0;
    height = 0;
}

void FrameBuffer::Clear(uint8_t index)
{
    if (pixels != NULL)
        memset(pixels, index, (size_t)width * (size_t)height);
}

void FrameBuffer::SetPaletteColor(int index, uint32_t rrggbb)
{
    if (index < 0 || index >= kFramePaletteSize)
        return;
    if (palette[index] == rrggbb)
        return;
    palette[index] = rrggbb;
    MarkPaletteDirty();
}

// The M0 hello-world picture: 8 hue bars over a dark background with a slow
// moving bright column, so a human eye (or a screenshot) can see the frame
// pace and that the palette landed. Replaced by the real renderer in M3.
void FrameBuffer::DrawTestPattern(uint32_t frameIndex)
{
    if (pixels == NULL)
        return;

    // Palette: 0 = black (transparent/clear), 1..8 = bars, 9 = moving column.
    SetPaletteColor(0, 0x101010);
    static const uint32_t bars[8] = {
        0xE00000, 0xE08000, 0xE0E000, 0x00E000,
        0x00E0E0, 0x0040E0, 0xA000E0, 0xE00080
    };
    for (int i = 0; i < 8; ++i)
        SetPaletteColor(1 + i, bars[i]);
    SetPaletteColor(9, 0xFFFFFF);
    SetPaletteColor(10, 0x404040);

    const int barW = width / 8;
    for (int y = 0; y < height; ++y)
    {
        uint8_t* row = pixels + y * width;
        for (int x = 0; x < width; ++x)
        {
            const int bar = x / barW;
            if (bar < 8)
                row[x] = (uint8_t)(1 + bar);
            else
                row[x] = 10;
        }
    }

    // Moving column: one pixel per frame at 50 Hz, wraps at the right edge.
    const int colX = (int)(frameIndex % (uint32_t)width);
    for (int y = 0; y < height; ++y)
        pixels[y * width + colX] = 9;
}

} // namespace openra_port
