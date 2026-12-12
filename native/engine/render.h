// engine/render.h -- M3 indexed renderer primitives (tile cache + blit).
//
// The renderer draws into the shared 8-bit FrameBuffer (platform_frame.h).
// Palette upload happens through FrameBuffer::SetPaletteColor + Present.
// Index 0 is the transparency index: blits leave the destination untouched.

#ifndef OPENRA_NATIVE_ENGINE_RENDER_H
#define OPENRA_NATIVE_ENGINE_RENDER_H

#include "pack.h"
#include "../platform/platform_frame.h"

namespace openra_port {

// Load the fixture palette ("palette" entry) into a FrameBuffer.
bool LoadPaletteFromPack(const PackFile& pack, FrameBuffer& fb, char* err, size_t errLen);

// Load one TIL8 tile ("name": u16 w, u16 h, pixels) into out (w*h bytes).
bool LoadTileFromPack(const PackFile& pack, const char* name, uint8_t* out,
                      int& w, int& h, char* err, size_t errLen);

// Compose the "screen" entry (u16 viewW, viewH, tileW, tileH, cols, rows,
// tileCount, then cols*rows u16 tile indices) into fb. tiles is an array of
// tileCount pointers to w*h pixel buffers. Transparent pixels keep the
// destination. Returns false (with err) on any structural violation.
bool RenderScreenFromPack(const PackFile& pack, FrameBuffer& fb,
                          uint8_t** tiles, char* err, size_t errLen);

// ---- M3 slice 2: scrolling terrain, clipped sprites with player colour, glyph text ----
//
// Player colour on an 8-bit screen: the content pipeline (PackBuilder, host) computes one bank of
// 16 palette slots per player with the real PlayerColorRemap and the sprite's remap range
// (kRemapFirst..kRemapFirst+15) is redirected into that bank at blit time through a 256-entry
// LUT. No colour maths runs on the Amiga.
static const int kRemapFirst = 16;
static const int kRemapCount = 16;
static const int kPlayerBankFirst = 32; // bank p starts at slot 32 + 16 * p

// Builds the blit LUT for `player` (0..7); player < 0 or > 7 gives the identity LUT.
// (fixture form: remap range 16..31 -> banks at 32; the real-content scene uses the
// parameterized form with first=240, count=16, bankBase=128)
void BuildPlayerLut(int player, uint8_t lut[256]);
void BuildPlayerLutRange(int player, int first, int count, int bankBase, uint8_t lut[256]);

// OpenRA's PlayerColorRemap (OpenRA.Game/Graphics/PlayerColorRemap.cs) for the d2k ramp: the colour `rrggbb` chosen in the lobby applied to
// the 16 original palette entries 240..255 (`ramp`: 16 * RGB). Hue and saturation of the colour (in linear light), the brightness of
// each original entry; out: 16 * RGB (the player's palette bank).
void PlayerColourBank(unsigned rrggbb, const uint8_t ramp[48], uint8_t out[48]);

// Opaque copy of the visible part of a tile map scrolled by (scrollX, scrollY) pixels (may be
// negative / past the edge; uncovered pixels keep the destination). map = cols*rows tile indices.
void DrawTileMap(FrameBuffer& fb, const uint8_t* const* tiles, int tileW, int tileH,
                 const uint16_t* map, int cols, int rows, int scrollX, int scrollY);

// Sprite blit at (x, y), clipped to the framebuffer; index 0 transparent; lut may be NULL.
void BlitSprite(FrameBuffer& fb, const uint8_t* pixels, int w, int h, int x, int y, const uint8_t* lut);

// 8x8 1bpp glyph atlas (ASCII 32..127, 8 bytes per glyph, MSB = left pixel), clipped.
void DrawText(FrameBuffer& fb, const uint8_t* font, const uint8_t* text, int count, int x, int y, uint8_t colour);

// ---- Real-terrain pack ("D2KM" map entry + "t<N>" tiles), PackBuilder `d2kmap` ----
struct TerrainMap
{
    int cols, rows, tileW, tileH, tileCount;
    uint8_t* tilePixels;   // tileCount * tileW * tileH, malloc'd
    uint16_t* cells;       // cols * rows tile slots (<= 4096 unique tiles)
    const uint8_t** tilePtrs; // tileCount pointers into tilePixels

    TerrainMap() : cols(0), rows(0), tileW(0), tileH(0), tileCount(0), tilePixels(NULL), cells(NULL), tilePtrs(NULL) {}
    ~TerrainMap();
    // Reads "map" and every "t<N>"; hard-fails (err) on any structural violation.
    bool Load(const PackFile& pack, char* err, size_t errLen);
};

// ---- Real sprites ("SPR8" frames + "SLAY" layout), PackBuilder `d2ksprites` ----
struct SpriteFrame
{
    int w, h, ox, oy;      // ox/oy = upstream Frame.Offset (kept; placement is pre-resolved in the layout)
    uint8_t* pixels;       // w*h indexed, malloc'd
};

struct SpriteSet
{
    int frameCount;
    SpriteFrame* frames;
    int placeCount;
    int* placeSprite;      // placeCount entries
    int* placeX;
    int* placeY;
    int* placePlayer;      // SLA2 layouts: bank per placement (255 = no remap); SLAY: all 255
    // placeX / placeY are the sprite's top-left in WORLD coordinates for SLA2 packs
    // (PackBuilder `d2kmap ... banks`); the caller applies the scroll offset.

    SpriteSet() : frameCount(0), frames(NULL), placeCount(0), placeSprite(NULL), placeX(NULL), placeY(NULL), placePlayer(NULL) {}
    ~SpriteSet();
    bool Load(const PackFile& pack, char* err, size_t errLen);
};

} // namespace openra_port

#endif // OPENRA_NATIVE_ENGINE_RENDER_H
