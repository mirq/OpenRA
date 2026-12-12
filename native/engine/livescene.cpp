// engine/livescene.cpp -- see livescene.h.
#include "livescene.h"

#include <stdio.h>

namespace openra_port {

namespace {

// Position on a path that goes 0..range and back, `pos` pixels along it (range >= 1).
int Bounce(uint32_t pos, uint32_t range)
{
    const uint32_t period = 2 * range;
    pos %= period;
    return pos <= range ? int(pos) : int(period - pos);
}

uint32_t Gcd(uint32_t a, uint32_t b)
{
    while (b != 0)
    {
        const uint32_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

} // namespace

bool LiveScene::Load(const char* packPath, FrameBuffer& fb, char* err, size_t errLen)
{
    err[0] = '\0';
    if (!pack_.Load(packPath, err, errLen, 16384))
        return false;
    if (!LoadPaletteFromPack(pack_, fb, err, errLen))
        return false;
    if (!terrain_.Load(pack_, err, errLen))
        return false;
    if (!sprites_.Load(pack_, err, errLen))
        return false;
    if (WorldW() < kViewW || WorldH() < kViewH)
    {
        snprintf(err, errLen, "world %dx%d smaller than the %dx%d view", WorldW(), WorldH(), kViewW, kViewH);
        return false;
    }
    // A pack without cursors is fine (the sweep scenes); a broken set is not.
    if (!cursors_.Load(pack_, err, errLen) && errLen && err[0])
        return false;
    loaded_ = true;
    return true;
}

uint32_t LiveScene::CycleFrames() const
{
    const uint32_t periodX = uint32_t(WorldW() - kViewW);   // 2 px per frame there and back
    const uint32_t periodY = 2 * uint32_t(WorldH() - kViewH); // 1 px per frame there and back
    return periodX / Gcd(periodX, periodY) * periodY;
}

void LiveScene::Scroll(uint32_t frame, int* sx, int* sy) const
{
    const int rangeX = WorldW() - kViewW;
    const int rangeY = WorldH() - kViewH;
    *sx = rangeX > 0 ? Bounce(2 * frame, uint32_t(rangeX)) : 0;
    *sy = rangeY > 0 ? Bounce(frame, uint32_t(rangeY)) : 0;
}

void LiveScene::DrawFrame(FrameBuffer& fb, uint32_t frame)
{
    int sx, sy;
    Scroll(frame, &sx, &sy);
    DrawAt(fb, sx, sy);
}

void LiveScene::DrawTerrainAt(FrameBuffer& fb, int sx, int sy)
{
    fb.Clear(0); // uncovered pixels (world smaller than the view at this offset)
    DrawTileMap(fb, terrain_.tilePtrs, terrain_.tileW, terrain_.tileH, terrain_.cells, terrain_.cols,
                terrain_.rows, sx, sy);
}

void LiveScene::DrawAt(FrameBuffer& fb, int sx, int sy)
{
    DrawTerrainAt(fb, sx, sy);
    for (int i = 0; i < sprites_.placeCount; ++i)
    {
        const SpriteFrame& f = sprites_.frames[sprites_.placeSprite[i]];
        uint8_t lut[256];
        BuildPlayerLutRange(sprites_.placePlayer[i] == 255 ? -1 : sprites_.placePlayer[i], 240, 16, 128, lut);
        BlitSprite(fb, f.pixels, f.w, f.h, sprites_.placeX[i] - sx, sprites_.placeY[i] - sy, lut);
    }
}

} // namespace openra_port
