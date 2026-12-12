// engine/render.cpp -- M3 indexed renderer primitives; see render.h.
#include "render.h"

#include <math.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace openra_port {

namespace {

void SetErr(char* err, size_t errLen, const char* msg)
{
    if (err && errLen)
        snprintf(err, errLen, "%s", msg);
}

uint16_t ReadU16At(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }

} // namespace

bool LoadPaletteFromPack(const PackFile& pack, FrameBuffer& fb, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("palette");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_PAL8 || pack.EntrySize(idx) != 768)
    {
        SetErr(err, errLen, "palette entry missing or wrong size");
        return false;
    }
    uint8_t pal[768];
    if (!pack.ReadEntryConst(idx, pal, sizeof(pal)))
    {
        SetErr(err, errLen, "palette read failed");
        return false;
    }
    for (int i = 0; i < kFramePaletteSize; ++i)
        fb.SetPaletteColor(i, (uint32_t(pal[i * 3]) << 16) |
                              (uint32_t(pal[i * 3 + 1]) << 8) | pal[i * 3 + 2]);
    return true;
}

bool LoadTileFromPack(const PackFile& pack, const char* name, uint8_t* out,
                      int& w, int& h, char* err, size_t errLen)
{
    const int idx = pack.FindEntry(name);
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_TIL8)
    {
        SetErr(err, errLen, "tile entry missing");
        return false;
    }
    const uint32_t size = pack.EntrySize(idx);
    if (size < 4)
    {
        SetErr(err, errLen, "tile entry too small");
        return false;
    }
    // Bounded single-tile workspace (1 MiB covers any sane 8-bit tile).
    static uint8_t buffer[4 + 1024 * 1024];
    if (!pack.ReadEntryConst(idx, buffer, size))
    {
        SetErr(err, errLen, "tile read failed");
        return false;
    }
    w = ReadU16At(buffer);
    h = ReadU16At(buffer + 2);
    if (w <= 0 || h <= 0 || 4u + uint32_t(w) * h != size)
    {
        SetErr(err, errLen, "tile dimensions inconsistent");
        return false;
    }
    memcpy(out, buffer + 4, size_t(w) * h);
    return true;
}

bool RenderScreenFromPack(const PackFile& pack, FrameBuffer& fb,
                          uint8_t** tiles, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("screen");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_SCRN || pack.EntrySize(idx) != 38)
    {
        SetErr(err, errLen, "screen entry missing or wrong size");
        return false;
    }
    uint8_t screen[38];
    if (!pack.ReadEntryConst(idx, screen, sizeof(screen)))
    {
        SetErr(err, errLen, "screen read failed");
        return false;
    }

    const int viewW = ReadU16At(screen);
    const int viewH = ReadU16At(screen + 2);
    const int tileW = ReadU16At(screen + 4);
    const int tileH = ReadU16At(screen + 6);
    const int cols = ReadU16At(screen + 8);
    const int rows = ReadU16At(screen + 10);
    const int tileCount = ReadU16At(screen + 12);

    if (viewW != fb.width || viewH != fb.height)
    {
        SetErr(err, errLen, "screen view does not match framebuffer");
        return false;
    }
    if (cols * tileW != viewW || rows * tileH != viewH || tileCount == 0 || !tiles)
    {
        SetErr(err, errLen, "screen grid inconsistent");
        return false;
    }

    fb.Clear(0);
    for (int cy = 0; cy < rows; ++cy)
    {
        for (int cx = 0; cx < cols; ++cx)
        {
            const int t = ReadU16At(screen + 14 + 2 * (cy * cols + cx));
            if (t >= tileCount || !tiles[t])
            {
                SetErr(err, errLen, "screen references unknown tile");
                return false;
            }
            const uint8_t* tile = tiles[t];
            const int dstX = cx * tileW;
            const int dstY = cy * tileH;
            for (int ty = 0; ty < tileH; ++ty)
            {
                uint8_t* dst = fb.pixels + size_t(dstY + ty) * fb.width + dstX;
                const uint8_t* src = tile + ty * tileW;
                for (int tx = 0; tx < tileW; ++tx)
                    if (src[tx] != 0) // transparency index: keep destination
                        dst[tx] = src[tx];
            }
        }
    }
    return true;
}

void BuildPlayerLutRange(int player, int first, int count, int bankBase, uint8_t lut[256])
{
    for (int i = 0; i < 256; ++i)
        lut[i] = uint8_t(i);
    if (player < 0 || player > 7)
        return;
    for (int i = 0; i < count; ++i)
        lut[first + i] = uint8_t(bankBase + count * player + i);
}

namespace {

float SrgbToLinear(float c)
{
    return c <= 0.04045f ? c / 12.92f : float(pow((double(c) + 0.055) / 1.055, 2.4));
}

float LinearToSrgb(float c)
{
    return c <= 0.0031308f ? c * 12.92f : float(1.055 * pow(double(c), 1.0 / 2.4) - 0.055);
}

float Clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

} // namespace

void PlayerColourBank(unsigned rrggbb, const uint8_t ramp[48], uint8_t out[48])
{
    // Color.RgbToHsv of the colour's linear RGB
    const float r = SrgbToLinear(float((rrggbb >> 16) & 255) / 255.0f), g = SrgbToLinear(float((rrggbb >> 8) & 255) / 255.0f),
                b = SrgbToLinear(float(rrggbb & 255) / 255.0f);
    const float mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    const float delta = mx - mn;
    float hue = 0, sat = 0;
    const float colourValue = mx;
    if (delta != 0.0f)
    {
        float h;
        if (r == mx)
            h = (g - b) / (6 * delta);
        else if (g == mx)
            h = (b - r) / (6 * delta) + 1 / 3.0f;
        else
            h = (r - g) / (6 * delta) + 2 / 3.0f;
        hue = h - float(int(h));
        if (hue < 0)
            hue += 1;
        sat = delta / mx;
    }
    for (int i = 0; i < 16; ++i)
    {
        // the original entry's brightness (linear), then Color.HsvToRgb(hue, saturation, value * colourValue)
        const float orR = SrgbToLinear(float(ramp[3 * i]) / 255.0f), orG = SrgbToLinear(float(ramp[3 * i + 1]) / 255.0f),
                    orB = SrgbToLinear(float(ramp[3 * i + 2]) / 255.0f);
        const float ov = orR > orG ? (orR > orB ? orR : orB) : (orG > orB ? orG : orB);
        const float v = ov * colourValue;
        const float px = fabsf(hue * 6.0f - 3.0f);
        const float py = fabsf(float(fmod(double(hue) + 2.0 / 3.0, 1.0)) * 6.0f - 3.0f);
        const float pz = fabsf(float(fmod(double(hue) + 1.0 / 3.0, 1.0)) * 6.0f - 3.0f);
        const float lr = v * (1.0f + (Clamp01(px - 1.0f) - 1.0f) * sat);
        const float lg = v * (1.0f + (Clamp01(py - 1.0f) - 1.0f) * sat);
        const float lb = v * (1.0f + (Clamp01(pz - 1.0f) - 1.0f) * sat);
        const float cs[3] = { lr, lg, lb };
        for (int k = 0; k < 3; ++k)
        {
            const float sv = LinearToSrgb(cs[k]) * 255.0f + 0.5f;
            out[3 * i + k] = uint8_t(sv < 0 ? 0 : (sv > 255 ? 255 : int(sv)));
        }
    }
}

void BuildPlayerLut(int player, uint8_t lut[256])
{
    BuildPlayerLutRange(player, kRemapFirst, kRemapCount, kPlayerBankFirst, lut);
}

void DrawTileMap(FrameBuffer& fb, const uint8_t* const* tiles, int tileW, int tileH,
                 const uint16_t* map, int cols, int rows, int scrollX, int scrollY)
{
    const int worldW = cols * tileW;
    const int worldH = rows * tileH;
    for (int y = 0; y < fb.height; ++y)
    {
        const int wy = y + scrollY;
        if (wy < 0 || wy >= worldH)
            continue;
        const int ty = wy / tileH;
        const int py = wy % tileH;
        uint8_t* dst = fb.pixels + size_t(y) * fb.width;
        // Visible world-x range for this row, then copy tile-wide spans.
        int x = scrollX < 0 ? -scrollX : 0;
        while (x < fb.width)
        {
            const int wx = x + scrollX;
            if (wx >= worldW)
                break;
            const int tx = wx / tileW;
            const int px = wx % tileW;
            int span = tileW - px;
            if (x + span > fb.width)
                span = fb.width - x;
            const uint8_t* src = tiles[map[ty * cols + tx]] + py * tileW + px;
            for (int i = 0; i < span; ++i)
                dst[x + i] = src[i];
            x += span;
        }
    }
}

void BlitSprite(FrameBuffer& fb, const uint8_t* pixels, int w, int h, int x, int y, const uint8_t* lut)
{
    const int x0 = x < 0 ? -x : 0;
    const int y0 = y < 0 ? -y : 0;
    const int x1 = (x + w > fb.width) ? fb.width - x : w;
    const int y1 = (y + h > fb.height) ? fb.height - y : h;
    for (int sy = y0; sy < y1; ++sy)
    {
        const uint8_t* src = pixels + sy * w;
        uint8_t* dst = fb.pixels + size_t(y + sy) * fb.width + x;
        for (int sx = x0; sx < x1; ++sx)
        {
            const uint8_t p = src[sx];
            if (p != 0)
                dst[sx] = lut ? lut[p] : p;
        }
    }
}

void DrawText(FrameBuffer& fb, const uint8_t* font, const uint8_t* text, int count, int x, int y, uint8_t colour)
{
    for (int c = 0; c < count; ++c)
    {
        const int ch = text[c];
        if (ch < 32 || ch > 127)
            continue;
        const uint8_t* glyph = font + (ch - 32) * 8;
        for (int gy = 0; gy < 8; ++gy)
        {
            const int dy = y + gy;
            if (dy < 0 || dy >= fb.height)
                continue;
            for (int gx = 0; gx < 8; ++gx)
            {
                const int dx = x + c * 8 + gx;
                if ((glyph[gy] & (0x80 >> gx)) && dx >= 0 && dx < fb.width)
                    fb.pixels[size_t(dy) * fb.width + dx] = colour;
            }
        }
    }
}

TerrainMap::~TerrainMap()
{
    free(tilePixels);
    free(cells);
    free(tilePtrs);
}

bool TerrainMap::Load(const PackFile& pack, char* err, size_t errLen)
{
    const int mi = pack.FindEntry("map");
    if (mi < 0 || pack.EntryType(mi) != PACK_TYPE_D2KM)
    {
        SetErr(err, errLen, "terrain map entry missing");
        return false;
    }
    const uint32_t msize = pack.EntrySize(mi);
    if (msize < 10 || msize > 4u * 1024 * 1024)
    {
        SetErr(err, errLen, "terrain map entry size invalid");
        return false;
    }
    uint8_t* mbuf = static_cast<uint8_t*>(malloc(msize));
    if (!mbuf || !pack.ReadEntryConst(mi, mbuf, msize))
    {
        free(mbuf);
        SetErr(err, errLen, "terrain map read failed");
        return false;
    }
    cols = ReadU16At(mbuf);
    rows = ReadU16At(mbuf + 2);
    tileW = ReadU16At(mbuf + 4);
    tileH = ReadU16At(mbuf + 6);
    tileCount = ReadU16At(mbuf + 8);
    if (cols <= 0 || rows <= 0 || tileW <= 0 || tileH <= 0 || tileCount <= 0 || tileCount > 4096 ||
        msize != 10u + 2u * uint32_t(cols) * uint32_t(rows))
    {
        free(mbuf);
        SetErr(err, errLen, "terrain map header inconsistent");
        return false;
    }

    cells = static_cast<uint16_t*>(malloc(sizeof(uint16_t) * size_t(cols) * rows));
    const size_t tileBytes = size_t(tileW) * tileH;
    tilePixels = static_cast<uint8_t*>(malloc(tileBytes * tileCount));
    tilePtrs = static_cast<const uint8_t**>(malloc(sizeof(uint8_t*) * tileCount));
    if (!cells || !tilePixels || !tilePtrs)
    {
        free(mbuf);
        SetErr(err, errLen, "out of memory");
        return false;
    }
    for (int i = 0; i < cols * rows; ++i)
    {
        const int slot = ReadU16At(mbuf + 10 + 2 * i);
        if (slot >= tileCount)
        {
            free(mbuf);
            SetErr(err, errLen, "terrain map references a missing tile");
            return false;
        }
        cells[i] = uint16_t(slot);
    }
    free(mbuf);

    for (int t = 0; t < tileCount; ++t)
    {
        char name[16];
        snprintf(name, sizeof(name), "t%d", t);
        int w = 0, h = 0;
        if (!LoadTileFromPack(pack, name, tilePixels + tileBytes * t, w, h, err, errLen))
            return false;
        if (w != tileW || h != tileH)
        {
            SetErr(err, errLen, "tile size differs from map tile size");
            return false;
        }
        tilePtrs[t] = tilePixels + tileBytes * t;
    }
    return true;
}

SpriteSet::~SpriteSet()
{
    for (int i = 0; i < frameCount; ++i)
        free(frames[i].pixels);
    free(frames);
    free(placeSprite);
    free(placeX);
    free(placeY);
    free(placePlayer);
}

static int16_t ReadS16At(const uint8_t* p) { return int16_t(uint16_t((p[0] << 8) | p[1])); }

bool SpriteSet::Load(const PackFile& pack, char* err, size_t errLen)
{
    const int li = pack.FindEntry("layout");
    if (li < 0 || (pack.EntryType(li) != PACK_TYPE_SLAY && pack.EntryType(li) != PACK_TYPE_SLA2))
    {
        SetErr(err, errLen, "sprite layout entry missing");
        return false;
    }
    const uint32_t lsize = pack.EntrySize(li);
    if (lsize < 2 || lsize > 1024 * 1024)
    {
        SetErr(err, errLen, "sprite layout size invalid");
        return false;
    }
    uint8_t* lb = static_cast<uint8_t*>(malloc(lsize));
    if (!lb || !pack.ReadEntryConst(li, lb, lsize))
    {
        free(lb);
        SetErr(err, errLen, "sprite layout read failed");
        return false;
    }
    placeCount = ReadU16At(lb);
    int stride = 0;
    if (lsize == 2u + 6u * uint32_t(placeCount))
        stride = 6; // SLAY: no per-placement player
    else if (lsize == 2u + 7u * uint32_t(placeCount))
        stride = 7; // SLA2: + u8 player bank (255 = no remap)
    if (stride == 0)
    {
        free(lb);
        SetErr(err, errLen, "sprite layout size inconsistent");
        return false;
    }
    placeSprite = static_cast<int*>(malloc(sizeof(int) * placeCount));
    placeX = static_cast<int*>(malloc(sizeof(int) * placeCount));
    placeY = static_cast<int*>(malloc(sizeof(int) * placeCount));
    placePlayer = static_cast<int*>(malloc(sizeof(int) * placeCount));
    int maxSprite = -1;
    for (int i = 0; i < placeCount; ++i)
    {
        placeSprite[i] = ReadU16At(lb + 2 + stride * i);
        placeX[i] = ReadS16At(lb + 4 + stride * i);
        placeY[i] = ReadS16At(lb + 6 + stride * i);
        placePlayer[i] = stride == 7 ? lb[8 + stride * i] : 255;
        if (placeSprite[i] > maxSprite)
            maxSprite = placeSprite[i];
    }
    free(lb);

    // Every frame the pack has (mission packs carry more than the layout places: actor images).
    frameCount = maxSprite + 1;
    for (char name[16];; ++frameCount)
    {
        snprintf(name, sizeof(name), "s%d", frameCount);
        if (pack.FindEntry(name) < 0)
            break;
    }
    frames = static_cast<SpriteFrame*>(calloc(size_t(frameCount), sizeof(SpriteFrame)));
    for (int s = 0; s < frameCount; ++s)
    {
        char name[16];
        snprintf(name, sizeof(name), "s%d", s);
        const int idx = pack.FindEntry(name);
        if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_SPR8 || pack.EntrySize(idx) < 8)
        {
            SetErr(err, errLen, "sprite frame entry missing");
            return false;
        }
        const uint32_t size = pack.EntrySize(idx);
        uint8_t* buf = static_cast<uint8_t*>(malloc(size));
        if (!buf || !pack.ReadEntryConst(idx, buf, size))
        {
            free(buf);
            SetErr(err, errLen, "sprite frame read failed");
            return false;
        }
        const int w = ReadU16At(buf), h = ReadU16At(buf + 2);
        if (w <= 0 || h <= 0 || 8u + uint32_t(w) * uint32_t(h) != size)
        {
            free(buf);
            SetErr(err, errLen, "sprite frame dimensions inconsistent");
            return false;
        }
        frames[s].w = w;
        frames[s].h = h;
        frames[s].ox = ReadS16At(buf + 4);
        frames[s].oy = ReadS16At(buf + 6);
        frames[s].pixels = static_cast<uint8_t*>(malloc(size_t(w) * h));
        memcpy(frames[s].pixels, buf + 8, size_t(w) * h);
        free(buf);
    }
    return true;
}

} // namespace openra_port
