// engine/cursor.h -- the software mouse pointer.
//
// Frames come from MOUSE.R16 via `PackBuilder d2kmap ... mission` as "cur.<name>" CUR8 entries
// (u16 count, count * (i16 ox, i16 oy, u16 w, u16 h, indexed pixels); ox/oy = top-left relative
// to the mouse position, as OpenRA's CursorManager places them). Drawn last into the frame: the
// 16 px hardware sprite cannot show these cursors.
#ifndef OPENRA_NATIVE_ENGINE_CURSOR_H
#define OPENRA_NATIVE_ENGINE_CURSOR_H

#include <stddef.h>
#include <stdint.h>

#include "pack.h"
#include "../platform/platform_frame.h"

namespace openra_port {

// Order matters: the eight scroll directions run clockwise from the top (t, tr, r, ... tl),
// followed by their blocked forms.
enum CursorId
{
    CURSOR_DEFAULT = 0,
    CURSOR_SCROLL = 1,
    CURSOR_SCROLL_BLOCKED = 9,
    CURSOR_SELECT = 17,
    CURSOR_MOVE = 18,
    CURSOR_MOVE_BLOCKED = 19,
    CURSOR_ATTACK = 20,
    CURSOR_GENERIC_BLOCKED = 21,
    // package D: optional (a pack without them draws the default pointer there)
    CURSOR_ENTER = 22,
    CURSOR_ENTER_BLOCKED = 23,
    CURSOR_GUARD = 24,
    CURSOR_CAPTURE = 25,
    CURSOR_DEPLOY = 26,
    CURSOR_DEPLOY_BLOCKED = 27,
    CURSOR_SELL = 28,
    CURSOR_SELL_BLOCKED = 29,
    CURSOR_REPAIR = 30,
    CURSOR_REPAIR_BLOCKED = 31,
    CURSOR_POWERDOWN = 32,         // simgaps: nopower.shp (cursors.yaml powerdown / powerdown-blocked)
    CURSOR_POWERDOWN_BLOCKED = 33,
    CURSOR_COUNT = 34
};

class CursorSet
{
public:
    CursorSet();
    ~CursorSet();

    // False without an error text when the pack has no cursors at all; false with one when it is
    // broken or only some are present.
    bool Load(const PackFile& pack, char* err, size_t errLen);
    bool Loaded() const { return loaded_; }

    // Draws cursor `id`, animation frame `anim` (wraps), with the pointer at (mx, my).
    void Draw(FrameBuffer& fb, int id, unsigned anim, int mx, int my) const;

private:
    struct Cursor
    {
        uint8_t* data; // the entry payload
        int frames;
        uint32_t offsets[16];
    };

    Cursor cursors_[CURSOR_COUNT];
    bool loaded_;
};

} // namespace openra_port

#endif
