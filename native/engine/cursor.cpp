// engine/cursor.cpp -- see cursor.h.
#include "cursor.h"

#include <stdio.h>
#include <stdlib.h>

#include "render.h"

namespace openra_port {

namespace {
const char* const kNames[CURSOR_COUNT] = {
    "cur.default",
    "cur.scroll-t", "cur.scroll-tr", "cur.scroll-r", "cur.scroll-br",
    "cur.scroll-b", "cur.scroll-bl", "cur.scroll-l", "cur.scroll-tl",
    "cur.scroll-t-blocked", "cur.scroll-tr-blocked", "cur.scroll-r-blocked", "cur.scroll-br-blocked",
    "cur.scroll-b-blocked", "cur.scroll-bl-blocked", "cur.scroll-l-blocked", "cur.scroll-tl-blocked",
    "cur.select", "cur.move", "cur.move-blocked", "cur.attack", "cur.generic-blocked",
    "cur.enter", "cur.enter-blocked", "cur.guard", "cur.capture", "cur.deploy", "cur.deploy-blocked",
    "cur.sell", "cur.sell-blocked", "cur.repair", "cur.repair-blocked", "cur.powerdown", "cur.powerdown-blocked"
};

int16_t ReadS16(const uint8_t* p) { return int16_t(PackFile::ReadU16(p)); }
}

CursorSet::CursorSet() : loaded_(false)
{
    for (int i = 0; i < CURSOR_COUNT; ++i)
    {
        cursors_[i].data = NULL;
        cursors_[i].frames = 0;
    }
}

CursorSet::~CursorSet()
{
    for (int i = 0; i < CURSOR_COUNT; ++i)
        free(cursors_[i].data);
}

bool CursorSet::Load(const PackFile& pack, char* err, size_t errLen)
{
    if (errLen)
        err[0] = 0;
    if (pack.FindEntry(kNames[CURSOR_DEFAULT]) < 0)
        return false;
    for (int i = 0; i < CURSOR_COUNT; ++i)
    {
        const int idx = pack.FindEntry(kNames[i]);
        if (idx < 0 && i > CURSOR_GENERIC_BLOCKED)
            continue; // package D cursors: optional
        const uint32_t size = idx < 0 ? 0 : pack.EntrySize(idx);
        Cursor& c = cursors_[i];
        if (size < 2 || size > 256 * 1024 || pack.EntryType(idx) != PACK_TYPE_CUR8 ||
            (c.data = static_cast<uint8_t*>(malloc(size))) == NULL || !pack.ReadEntryConst(idx, c.data, size))
        {
            snprintf(err, errLen, "cursor entry %s missing or unreadable", kNames[i]);
            return false;
        }
        c.frames = PackFile::ReadU16(c.data);
        uint32_t at = 2;
        for (int f = 0; f < c.frames && f < 16; ++f)
        {
            if (at + 8 > size)
                break;
            c.offsets[f] = at;
            at += 8 + uint32_t(PackFile::ReadU16(c.data + at + 4)) * PackFile::ReadU16(c.data + at + 6);
        }
        if (c.frames < 1 || c.frames > 16 || at != size)
        {
            snprintf(err, errLen, "cursor entry %s inconsistent", kNames[i]);
            return false;
        }
    }
    loaded_ = true;
    return true;
}

void CursorSet::Draw(FrameBuffer& fb, int id, unsigned anim, int mx, int my) const
{
    if (!loaded_ || id < 0 || id >= CURSOR_COUNT)
        return;
    const Cursor& c = cursors_[cursors_[id].frames > 0 ? id : int(CURSOR_DEFAULT)];
    const uint8_t* f = c.data + c.offsets[anim % unsigned(c.frames)];
    BlitSprite(fb, f + 8, PackFile::ReadU16(f + 4), PackFile::ReadU16(f + 6),
               mx + ReadS16(f), my + ReadS16(f + 2), NULL);
}

} // namespace openra_port
