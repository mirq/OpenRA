// engine/livescene.h -- a real-content scene pack drawn live while the view scrolls.
//
// The pack is produced by `PackBuilder d2kmap ... banks` (terrain + sprites + per-player colour
// banks, see PackBuilder/D2kMap.cs). The scroll offset is a pure function of the frame number, so
// every runner shows the same picture on a given frame; frame 50 is exactly the static
// `--d2kscene` view (scroll 100,50), which ties the live path to the parity-checked one.
#ifndef OPENRA_NATIVE_ENGINE_LIVESCENE_H
#define OPENRA_NATIVE_ENGINE_LIVESCENE_H

#include <stddef.h>
#include <stdint.h>

#include "cursor.h"
#include "pack.h"
#include "render.h"
#include "../platform/platform_frame.h"

namespace openra_port {

class LiveScene
{
public:
    static const int kViewW = 640;
    static const int kViewH = 480;
    static const uint32_t kStaticViewFrame = 50; // scroll (100,50)

    LiveScene() : loaded_(false) {}

    // Loads the pack and installs its palette into `fb`. Opens no display.
    bool Load(const char* packPath, FrameBuffer& fb, char* err, size_t errLen);
    // Installs this scene's pack palette in fb again (after a game with runtime player colours changed the banks).
    bool RestorePalette(FrameBuffer& fb, char* err, size_t errLen) { return LoadPaletteFromPack(pack_, fb, err, errLen); }
    bool Loaded() const { return loaded_; }

    int WorldW() const { return terrain_.tileW * terrain_.cols; }
    int WorldH() const { return terrain_.tileH * terrain_.rows; }
    int TileCount() const { return terrain_.tileCount; }
    int SpriteCount() const { return sprites_.frameCount; }
    int PlacementCount() const { return sprites_.placeCount; }

    // Frames after which both scroll axes are back at their start.
    uint32_t CycleFrames() const;

    // Horizontal: 2 px per frame, bouncing at both map edges. Vertical: 1 px per frame.
    // Together the two sweep the whole map once per CycleFrames().
    void Scroll(uint32_t frame, int* sx, int* sy) const;

    // Clears to index 0, draws the terrain at Scroll(frame), then the placements (world
    // coordinates) with their player's colour bank.
    void DrawFrame(FrameBuffer& fb, uint32_t frame);

    // Only the terrain (the game draws the actors itself).
    void DrawTerrainAt(FrameBuffer& fb, int sx, int sy);
    const SpriteSet& Sprites() const { return sprites_; }

    // Mouse pointers carried by the pack (mission packs only).
    const CursorSet& Cursors() const { return cursors_; }

    // The same picture at an explicit scroll (world px of the view's top-left corner).
    void DrawAt(FrameBuffer& fb, int sx, int sy);

private:
    PackFile pack_;
    TerrainMap terrain_;
    SpriteSet sprites_;
    CursorSet cursors_;
    bool loaded_;
};

} // namespace openra_port

#endif
