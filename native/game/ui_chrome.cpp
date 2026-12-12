// game/ui_chrome.cpp -- package D: the in-game UI chrome (see game.h "package D").
//
//  * the pack's "chromeart" entry (PackBuilder D2kChromeArt): decoration art, Selectable bounds, the placement
//    overlay and the support power icons;
//  * selection decorations: OpenRA.Mods.Common/Traits/Render/SelectionDecorations.cs (box, bars and the IDecoration
//    list: WithDecoration (rank), WithBuildingRepairDecoration, WithTextDecoration "PRIMARY",
//    WithStoresResourcesPipsDecoration / WithResourceStoragePipsDecoration, WithSpriteControlGroupDecoration);
//  * frozen actors: OpenRA.Game/Traits/World/FrozenActorLayer.cs (enemy buildings seen once, drawn under the fog);
//  * the building placement preview: OpenRA.Mods.D2k/Traits/Buildings/D2kActorPreviewPlaceBuildingPreview.cs;
//  * the support power icons: OpenRA.Mods.Common/Widgets/SupportPowersWidget.cs.
// Everything here reads the simulation and draws; nothing here changes it. No allocation after the pack is loaded.
#include "game.h"

#include <stdio.h>
#include <string.h>

#include "../engine/log.h"
#include "../engine/render.h"

namespace openra_port {

namespace {

const int kScreenH = LiveScene::kViewH;
const char* const kBankPlayers[] = { "Atreides", "Harkonnen", "Ordos" };

// Util.IndexFacing: the sprite whose facing is nearest (game.cpp has the same, file-local).
int FacingIdx(int facing, int n)
{
    const int step = 1024 / n;
    return facing < 0 ? 0 : (((facing + step / 2) & 1023) / step) % n;
}

// Big-endian reads from the entry buffer, bounds-checked by the caller (Reader::ok).
struct Reader
{
    const uint8_t* b;
    size_t n, p;
    bool ok;
    Reader(const uint8_t* buf, size_t len) : b(buf), n(len), p(0), ok(true) {}
    bool Need(size_t k)
    {
        if (!ok || p + k > n)
            ok = false;
        return ok;
    }
    int U8() { return Need(1) ? b[p++] : 0; }
    int S8() { return int(int8_t(U8())); }
    int U16() { return Need(2) ? (p += 2, (b[p - 2] << 8) | b[p - 1]) : 0; }
    int S16() { return int(int16_t(U16())); }
    std::string Str()
    {
        const int len = U8();
        std::string s;
        if (Need(size_t(len)))
        {
            s.assign(reinterpret_cast<const char*>(b + p), size_t(len));
            p += size_t(len);
        }
        return s;
    }
};

// 4x4 ordered dither: a pixel shows where its threshold is under level / 16.
const uint8_t kBayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };

} // namespace

Game::PackageD::PackageD()
    : imgGroups(-1), imgPipEmpty(-1), imgPipGreen(-1), imgRepair(-1), imgValid(-1), imgInvalid(-1), imgUnsafe(-1), imgPowerOff(-1),
      mode(MODE_NONE), frame(0), lastGroup(-1), lastGroupFrame(-1000), lastClickFrame(-1000), lastClickActor(-1),
      baseCycle(0), harvesterCycle(0)
{
    for (int i = 0; i < 4; ++i)
        imgRank[i] = -1;
    for (int g = 0; g < 10; ++g)
        groups[g].reserve(256);
    powerKey.reserve(48);
    tiles.reserve(64);
}

// ---------------------------------------------------------------- the pack entry

bool Game::LoadChromeArt(const PackFile& pack)
{
    // All or nothing: a failure anywhere leaves no art, no types and no image indexes behind.
    struct Rollback
    {
        PackageD& d;
        bool done;
        explicit Rollback(PackageD& pd) : d(pd), done(false) { Reset(); }
        void Reset()
        {
            d.images.clear();
            d.types.clear();
            d.px.clear();
            d.typeOf.clear();
            d.imgGroups = d.imgPipEmpty = d.imgPipGreen = d.imgRepair = d.imgValid = d.imgInvalid = d.imgUnsafe = d.imgPowerOff = -1;
            for (int i = 0; i < 4; ++i)
                d.imgRank[i] = -1;
        }
        ~Rollback()
        {
            if (!done)
                Reset();
        }
    } rollback(pd_);
    const int idx = pack.FindEntry("chromeart");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_CHR1)
        return false;
    std::vector<uint8_t> buf(pack.EntrySize(idx));
    if (buf.size() < 5 || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
        return false;
    Reader r(&buf[0], buf.size());
    if (r.U8() != 1)
        return false;
    const int imageCount = r.U16();
    for (int i = 0; i < imageCount && r.ok; ++i)
    {
        ChromeImage im;
        im.name = r.Str();
        im.alpha = r.U8();
        const int frames = r.U8();
        for (int f = 0; f < frames && r.ok; ++f)
        {
            ChromeFrame fr;
            fr.ox = r.S16();
            fr.oy = r.S16();
            fr.w = r.U16();
            fr.h = r.U16();
            fr.off = pd_.px.size();
            const size_t bytes = size_t(fr.w) * size_t(fr.h);
            if (!r.Need(bytes) || bytes > 65536)
                return false;
            pd_.px.insert(pd_.px.end(), r.b + r.p, r.b + r.p + bytes);
            r.p += bytes;
            im.frames.push_back(fr);
        }
        if (im.frames.empty()) // every image has a frame: the draw code indexes frames[0]
            return false;
        pd_.images.push_back(im);
    }
    const int typeCount = r.U16();
    for (int t = 0; t < typeCount && r.ok; ++t)
    {
        ChromeType ct = ChromeType(); // value-initialised: every number 0
        ct.type = r.Str();
        ct.flags = r.U8();
        if (ct.flags & 1)
        {
            ct.boundsN = r.U8();
            if (ct.boundsN != 2 && ct.boundsN != 4)
                return false;
            for (int k = 0; k < ct.boundsN; ++k)
                ct.bounds[k] = r.S16();
        }
        if (ct.flags & 2)
        {
            ct.decoN = r.U8();
            if (ct.decoN != 2 && ct.decoN != 4)
                return false;
            for (int k = 0; k < ct.decoN; ++k)
                ct.deco[k] = r.S16();
        }
        if (ct.flags & 4)
        {
            ct.cgPos = r.U8();
            ct.cgMx = r.S8();
            ct.cgMy = r.S8();
        }
        if (ct.flags & 8)
        {
            ct.rankPos = r.U8();
            ct.rankMx = r.S8();
            ct.rankMy = r.S8();
        }
        if (ct.flags & 16)
            ct.repairPos = r.U8();
        if (ct.flags & 32)
        {
            ct.primPos = r.U8();
            ct.primMx = r.S8();
            ct.primMy = r.S8();
        }
        if (ct.flags & 64)
        {
            ct.pipKind = r.U8();
            ct.pipPos = r.U8();
            ct.pipMx = r.S8();
            ct.pipMy = r.S8();
            ct.pipCount = r.U8();
            if (ct.pipCount < 1)
                return false;
        }
        pd_.types.push_back(ct);
    }
    if (!r.ok || r.p != r.n)
        return false;
    pd_.imgGroups = ChromeImageIndex("pips.groups");
    pd_.imgPipEmpty = ChromeImageIndex("pips.pip-empty");
    pd_.imgPipGreen = ChromeImageIndex("pips.pip-green");
    pd_.imgRank[0] = ChromeImageIndex("rank.rank-veteran-1");
    pd_.imgRank[1] = ChromeImageIndex("rank.rank-veteran-2");
    pd_.imgRank[2] = ChromeImageIndex("rank.rank-veteran-3");
    pd_.imgRank[3] = ChromeImageIndex("rank.rank-elite");
    pd_.imgRepair = ChromeImageIndex("allyrepair.repair");
    pd_.imgPowerOff = ChromeImageIndex("poweroff.offline"); // simgaps
    pd_.imgValid = ChromeImageIndex("overlay.build-valid");
    pd_.imgInvalid = ChromeImageIndex("overlay.build-invalid");
    pd_.imgUnsafe = ChromeImageIndex("overlay.build-unsafe");
    // the frames the draw code indexes: ten group digits, the two wrench frames
    if ((pd_.imgGroups >= 0 && pd_.images[size_t(pd_.imgGroups)].frames.size() < 10) ||
        (pd_.imgRepair >= 0 && pd_.images[size_t(pd_.imgRepair)].frames.size() < 2))
    {
        return false;
    }
    pd_.typeOf.reserve(world_ ? world_->Actors().capacity() + 64 : 1024);
    pd_.groupOf.reserve(world_ ? world_->Actors().capacity() + 64 : 1024);
    rollback.done = true;
    LogLine("game: chrome art: %u images, %u types", (unsigned)pd_.images.size(), (unsigned)pd_.types.size());
    return true;
}

int Game::ChromeImageIndex(const char* name) const
{
    for (size_t i = 0; i < pd_.images.size(); ++i)
        if (pd_.images[i].name == name)
            return int(i);
    return -1;
}

// A chrome frame, top-left at (x, y); pixels beyond the view width `clipW` are dropped. A sequence alpha under 255
// is dithered.
void Game::BlitChrome(FrameBuffer& fb, int image, int frame, int x, int y, int clipW) const
{
    if (image < 0 || size_t(image) >= pd_.images.size())
        return;
    const ChromeImage& im = pd_.images[size_t(image)];
    if (im.frames.empty())
        return;
    const ChromeFrame& f = im.frames[size_t(frame < 0 ? 0 : frame) % im.frames.size()];
    const uint8_t* src = &pd_.px[f.off];
    const int level = im.alpha * 16 / 255;
    for (int j = 0; j < f.h; ++j)
    {
        const int py = y + j;
        if (py < 0 || py >= fb.height)
            continue;
        uint8_t* dst = fb.pixels + size_t(py) * fb.width;
        for (int i = 0; i < f.w; ++i)
        {
            const int px = x + i;
            const uint8_t v = src[j * f.w + i];
            if (v && px >= 0 && px < clipW && px < fb.width && (level >= 16 || kBayer[py & 3][px & 3] < level))
                dst[px] = v;
        }
    }
}

int Game::ChromeTypeOf(size_t index)
{
    while (pd_.typeOf.size() < world_->Actors().size())
        pd_.typeOf.push_back(-2);
    int& t = pd_.typeOf[index];
    if (t == -2)
    {
        t = -1;
        const std::string& type = world_->Actors()[index].type;
        for (size_t k = 0; k < pd_.types.size(); ++k)
            if (pd_.types[k].type == type)
                t = int(k);
    }
    return t;
}

// ---------------------------------------------------------------- selection bounds

// Interactable.Bounds / DecorationBounds: WDist sizes (1024 = 1 cell, 32 px), centred on the actor's screen
// position, plus the optional offset; without them the sprite's rectangle (the auto bounds of the body).
bool Game::SelectionBounds(const SimWorld::Actor& a, bool decoration, int* x, int* y, int* w, int* h)
{
    if (!a.inWorld)
        return false;
    const size_t index = size_t(&a - &world_->Actors()[0]);
    const int ti = ChromeTypeOf(index);
    if (ti >= 0)
    {
        const ChromeType& ct = pd_.types[size_t(ti)];
        const int* b = NULL;
        int n = 0;
        if (decoration && ct.decoN)
        {
            b = ct.deco;
            n = ct.decoN;
        }
        else if (ct.boundsN)
        {
            b = ct.bounds;
            n = ct.boundsN;
        }
        if (b)
        {
            const int sw = b[0] * 32 / 1024, sh = b[1] * 32 / 1024;
            const int cx = (a.pos.x - world_->BoundsX() * 1024) * 32 / 1024 - camera_.x;
            const int cy = (a.pos.y - a.pos.z - world_->BoundsY() * 1024) * 32 / 1024 - camera_.y;
            *w = sw;
            *h = sh;
            *x = cx - sw / 2 + (n > 2 ? b[2] * 32 / 1024 : 0);
            *y = cy - sh / 2 + (n > 2 ? b[3] * 32 / 1024 : 0);
            return true;
        }
    }
    return ActorRect(a, x, y, w, h);
}

// ---------------------------------------------------------------- annotations

namespace {

// SelectionDecorations.GetDecorationPosition + GetDecorationMargin: where a decoration is anchored.
void DecorationOrigin(int pos, int mx, int my, int bx, int by, int bw, int bh, int* ox, int* oy)
{
    switch (pos)
    {
        case 0: *ox = bx + mx; *oy = by + my; break;                   // TopLeft
        case 1: *ox = bx + bw - mx; *oy = by + my; break;              // TopRight
        case 2: *ox = bx + mx; *oy = by + bh - my; break;              // BottomLeft
        case 3: *ox = bx + bw - mx; *oy = by + bh - my; break;         // BottomRight
        case 4: *ox = bx + bw / 2; *oy = by + my; break;               // Top
        default: *ox = bx + bw / 2; *oy = by + bh / 2; break;          // centre
    }
}

} // namespace

void Game::DrawChromeAnnotations(FrameBuffer& fb)
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const uint8_t white = ui_.Colour(COLOUR_WHITE);
    const int tick = world_->WorldTick();
    // each actor's control group, marked once per frame (the first group that lists it, as GetControlGroupForActor)
    pd_.groupOf.assign(actors.size(), -1);
    for (int g = 9; g >= 0; --g)
        for (size_t k = 0; k < pd_.groups[g].size(); ++k)
            if (size_t(pd_.groups[g][k]) < pd_.groupOf.size())
                pd_.groupOf[size_t(pd_.groups[g][k])] = int8_t(g);
    for (size_t i = 0; i < actors.size(); ++i)
    {
        const SimWorld::Actor& a = actors[i];
        if (!a.inWorld || a.ownerIndex != localIndex_ || ImageFor(i) < 0)
            continue;
        int bx, by, bw, bh;
        if (!SelectionBounds(a, true, &bx, &by, &bw, &bh))
            continue;
        if (bx >= kMapViewW + 40 || by >= kScreenH + 40 || bx + bw < -40 || by + bh < -40)
            continue;
        const bool selected = i < unitSelected_.size() && unitSelected_[i];
        if (selected)
        {
            // SelectionBoxAnnotationRenderable: 4 px corners; SelectionBarsAnnotationRenderable: the health bar.
            for (int c = 0; c < 4; ++c)
                for (int d = 0; d < 4; ++d)
                {
                    const int px[4] = { bx + d, bx + bw - 1 - d, bx + d, bx + bw - 1 - d };
                    const int py[4] = { by, by, by + bh - 1, by + bh - 1 };
                    const int qx[4] = { bx, bx + bw - 1, bx, bx + bw - 1 };
                    const int qy[4] = { by + d, by + d, by + bh - 1 - d, by + bh - 1 - d };
                    if (px[c] >= 0 && px[c] < kMapViewW && py[c] >= 0 && py[c] < fb.height)
                        fb.pixels[size_t(py[c]) * fb.width + px[c]] = white;
                    if (qx[c] >= 0 && qx[c] < kMapViewW && qy[c] >= 0 && qy[c] < fb.height)
                        fb.pixels[size_t(qy[c]) * fb.width + qx[c]] = white;
                }
            DrawHealthBar(fb, a, bx, by, bw);
        }
        const int ti = ChromeTypeOf(i);
        if (ti < 0)
            continue;
        const ChromeType& ct = pd_.types[size_t(ti)];
        int ox, oy;
        // WithDecoration rank: rank-veteran 1..3 draw the veteran chevrons, rank 4 (elite) its own sprite.
        if ((ct.flags & 8) && world_->Rank(a) >= 1)
        {
            const int rank = world_->Rank(a);
            const int image = pd_.imgRank[rank >= 4 ? 3 : rank - 1];
            if (image >= 0)
            {
                const ChromeFrame& f = pd_.images[size_t(image)].frames[0];
                DecorationOrigin(ct.rankPos, ct.rankMx, ct.rankMy, bx, by, bw, bh, &ox, &oy);
                BlitChrome(fb, image, 0, ox - f.w / 2 + f.ox, oy - f.h / 2 + f.oy, kMapViewW);
            }
        }
        // WithBuildingRepairDecoration: the wrench while someone repairs (it animates only while paying).
        if ((ct.flags & 16) && !a.repairers.empty() && pd_.imgRepair >= 0)
        {
            const int frame = world_->RepairActive(a) ? (tick * 40 / 300) & 1 : 0; // Tick: 300 ms, 40 ms per tick
            const ChromeFrame& f = pd_.images[size_t(pd_.imgRepair)].frames[size_t(frame)];
            DecorationOrigin(ct.repairPos, 0, 0, bx, by, bw, bh, &ox, &oy);
            if (world_->PoweredDown(a))
                ox -= 10; // WithBuildingRepairDecoration Offsets: powerdown: -10, 0
            BlitChrome(fb, pd_.imgRepair, frame, ox - f.w / 2 + f.ox, oy - f.h / 2 + f.oy, kMapViewW);
        }
        // WithDecoration@POWERDOWN (^DisableOnLowPowerOrPowerDown): the "offline" sign at the centre of the decoration
        // bounds while powered down (Tick 160 ms; repairing shifts it by 10, 0)
        if (world_->PoweredDown(a) && pd_.imgPowerOff >= 0 && !pd_.images[size_t(pd_.imgPowerOff)].frames.empty())
        {
            const ChromeImage& im = pd_.images[size_t(pd_.imgPowerOff)];
            const int frame = int((tick * 40 / 160) % long(im.frames.size()));
            const ChromeFrame& f = im.frames[size_t(frame)];
            ox = bx + bw / 2 + (a.repairers.empty() ? 0 : 10);
            oy = by + bh / 2;
            BlitChrome(fb, pd_.imgPowerOff, frame, ox - f.w / 2 + f.ox, oy - f.h / 2 + f.oy, kMapViewW);
        }
        if (!selected)
            continue; // the rest RequiresSelection
        if ((ct.flags & 32) && world_->IsPrimaryBuilding(a))
        {
            // WithTextDecoration "PRIMARY" (TinyBold, centred on the anchor)
            const char* text = "PRIMARY";
            DecorationOrigin(ct.primPos, ct.primMx, ct.primMy, bx, by, bw, bh, &ox, &oy);
            ui_.Text(fb, FONT_TINY_BOLD, text, ox - ui_.TextWidth(FONT_TINY_BOLD, text) / 2,
                     oy - ui_.LineHeight(FONT_TINY_BOLD) / 2, COLOUR_WHITE);
        }
        if ((ct.flags & 64) && pd_.imgPipEmpty >= 0 && pd_.imgPipGreen >= 0)
        {
            // Pips: a row from the anchor, each as wide as the empty pip; full ones by the contents / capacity.
            const ChromeFrame& f = pd_.images[size_t(pd_.imgPipEmpty)].frames[0];
            DecorationOrigin(ct.pipPos, ct.pipMx, ct.pipMy, bx, by, bw, bh, &ox, &oy);
            ox -= f.w / 2;
            oy -= f.h / 2;
            int contents = 0, capacity = 0;
            if (ct.pipKind == 1 && a.eco >= 0)
            {
                contents = a.harvContents;
                capacity = world_->EcoOf(a).harvCapacity;
            }
            else if (ct.pipKind == 2)
            {
                contents = world_->PlayerResources(localIndex_);
                capacity = world_->PlayerResourceCapacity(localIndex_);
            }
            for (int k = 0; k < ct.pipCount; ++k)
            {
                const bool full = ct.pipKind == 1 ? int64_t(k) * capacity / ct.pipCount < contents
                                                  : int64_t(contents) * ct.pipCount > int64_t(k) * capacity;
                const int image = full ? pd_.imgPipGreen : pd_.imgPipEmpty;
                BlitChrome(fb, image, 0, ox + pd_.images[size_t(image)].frames[0].ox, oy + pd_.images[size_t(image)].frames[0].oy, kMapViewW);
                ox += f.w;
            }
        }
        if ((ct.flags & 4) && pd_.imgGroups >= 0)
        {
            // WithSpriteControlGroupDecoration: the control group's digit sprite
            const int g = i < pd_.groupOf.size() ? pd_.groupOf[i] : int8_t(-1);
            if (g >= 0)
            {
                const ChromeFrame& f = pd_.images[size_t(pd_.imgGroups)].frames[size_t(g)];
                DecorationOrigin(ct.cgPos, ct.cgMx, ct.cgMy, bx, by, bw, bh, &ox, &oy);
                BlitChrome(fb, pd_.imgGroups, g, ox - f.w / 2 + f.ox, oy - f.h / 2 + f.oy, kMapViewW);
            }
        }
    }
}

// ---------------------------------------------------------------- frozen actors

// FrozenActorLayer: an actor the player saw and cannot see now (FrozenUnderFog: the buildings) stays on the map as
// the image of the last time it was seen; under the fog it is drawn, darkened by DrawShroud, below every live actor.
// gaps-ui: the image is the record of the sprites DrawActors blitted for the actor while it was visible (body frame,
// damage-state art, overlays, fire, turret, the low-power darkening), captured every frame it is seen (FrozenSnap, a
// fixed array per actor): the state at the moment it went under the fog. Its colour is FrozenActor.Owner's.
// shortcut: an actor already frozen when a save is replayed (never drawn live in this run) has no record and
// shows its sprite now (facing / frame), as before. A building sold or destroyed out of sight stays until the player
// sees its place again (as OpenRA), and a building captured out of sight shows its new owner's colour.
// Frozen actors cannot be targeted or selected (the hook for that: ModifiedUnitOrder, game/controls.cpp).
void Game::DrawFrozenActors(FrameBuffer& fb)
{
    if (localIndex_ < 0)
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    for (size_t i = 0; i < actors.size(); ++i)
    {
        const SimWorld::Actor& a = actors[i];
        if (a.eco < 0 || a.ownerIndex == localIndex_ || Seen(a))
            continue;
        bool visible = false, valid = false;
        int hp = 0, frozenOwner = -1;
        if (!world_->FrozenState(localIndex_, a, &visible, &valid, &hp, &frozenOwner) || !valid || !visible)
            continue;
        const int image = ImageFor(i);
        if (image < 0)
            continue;
        int bank = -1; // the colour of the owner when it was last seen (FrozenActor.Owner)
        for (int b = 0; b < 3; ++b)
            if (frozenOwner >= 0 && strcmp(world_->PlayerName(frozenOwner), kBankPlayers[b]) == 0)
                bank = b;
        uint8_t lut[256], plain[256];
        BuildPlayerLutRange(bank, 240, 16, 128, lut);
        if (i < frozenSnap_.size() && frozenSnap_[i].n > 0)
        {
            const FrozenSnap& snap = frozenSnap_[i];
            if (snap.tintAlpha > 0)
            {
                EnsureBldTint(fb, snap.tintAlpha);
                for (int k = 1; k < 256; ++k)
                    lut[k] = bldTint_[lut[k]];
            }
            for (int k = 0; k < 256; ++k)
                plain[k] = uint8_t(k);
            for (int l = 0; l < snap.n; ++l)
            {
                const FrozenLayer& fl = snap.l[l];
                const int x = snap.wx - camera_.x + fl.dx, y = snap.wy - camera_.y + fl.dy;
                if (x >= kMapViewW || y >= kScreenH || x + fl.f->w < 0 || y + fl.f->h < 0)
                    continue;
                BlitSprite(fb, fl.f->pixels, fl.f->w, fl.f->h, x, y, fl.plain ? plain : lut);
            }
            continue;
        }
        const std::vector<int>& facings = images_[size_t(image)];
        const int wall = world_->WallConnections(a);
        const int k = wall >= 0 ? wall : FacingIdx(a.facing, int(facings.size()));
        const SpriteFrame& f = mission_->Sprites().frames[facings[size_t(k) % facings.size()]];
        const int x = (a.pos.x - world_->BoundsX() * 1024) * 32 / 1024 - camera_.x + f.ox;
        const int y = (a.pos.y - a.pos.z - world_->BoundsY() * 1024) * 32 / 1024 - camera_.y + f.oy;
        if (x >= kMapViewW || y >= kScreenH || x + f.w < 0 || y + f.h < 0)
            continue;
        BlitSprite(fb, f.pixels, f.w, f.h, x, y, lut);
    }
}

// The frozen actor whose recorded image covers the screen point (the topmost in actor order); only actors DrawFrozenActors
// draws (under the fog, valid), by the bounding box of their recorded sprites.
int Game::FrozenActorAt(int screenX, int screenY) const
{
    if (localIndex_ < 0)
        return -1;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    int found = -1;
    for (size_t i = 0; i < actors.size() && i < frozenSnap_.size(); ++i)
    {
        const SimWorld::Actor& a = actors[i];
        const FrozenSnap& snap = frozenSnap_[i];
        bool visible = false, valid = false;
        int hp = 0;
        if (snap.n == 0 || a.eco < 0 || a.ownerIndex == localIndex_ || Seen(a) ||
            !world_->FrozenState(localIndex_, a, &visible, &valid, &hp) || !valid || !visible)
            continue;
        for (int l = 0; l < snap.n; ++l)
        {
            const FrozenLayer& fl = snap.l[l];
            const int x = snap.wx - camera_.x + fl.dx, y = snap.wy - camera_.y + fl.dy;
            if (screenX >= x && screenX < x + fl.f->w && screenY >= y && screenY < y + fl.f->h)
            {
                found = int(i);
                break;
            }
        }
    }
    return found;
}

// ---------------------------------------------------------------- stance bar

// STANCE_BAR of ingame-player.yaml (Container 138 x 26, four Buttons 29 x 26 with the 16 x 16 stance-icons at 6, 5)
// and StanceSelectorLogic: a button is disabled while no selected own actor has an enabled AutoTarget with stances,
// highlighted while any of them has that stance, and a click orders SetUnitStance on every one of them (ORDER_STANCE ->
// SimWorld::IssueSetStance, recorded in saves). Icons: ui.pack "stance-<aa|df|rf|hf>[-d|-h]" (chrome.yaml
// stance-icons / stance-icons-highlighted). shortcuts: the bar sits at the bottom right of the map view (the command
// bar it stands on in OpenRA is not ported), over a plain dark box; no tooltips (Alt+A/S/D/F are the hotkeys).
static const int kStanceW = 29, kStanceH = 26, kStanceBoxX = (640 - 226) - 4 * kStanceW - 6, kStanceBoxY = kScreenH - kStanceH - 6;
static const int kStanceOfButton[4] = { 3, 2, 1, 0 };
static const char* const kStanceNames[4] = { "aa", "df", "rf", "hf" }; // ui.pack names: stance-<aa|df|rf|hf>[-d|-h] (panel names are short)

int Game::StanceBarAt(int x, int y) const
{
    if (!world_ || localIndex_ < 0 || y < kStanceBoxY || y >= kStanceBoxY + kStanceH || x < kStanceBoxX ||
        x >= kStanceBoxX + 4 * kStanceW)
        return -1;
    return (x - kStanceBoxX) / kStanceW;
}

void Game::DrawStanceBar(FrameBuffer& fb)
{
    if (localIndex_ < 0)
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    bool any = false;
    int have = 0; // bit per stance of the selection
    for (size_t i = 0; i < actors.size() && i < unitSelected_.size(); ++i)
        if (unitSelected_[i] && actors[i].inWorld && actors[i].owner == localPlayer_ && world_->HasAutoTarget(actors[i]))
        {
            any = true;
            have |= 1 << actors[i].stance;
        }
    const uint8_t dark = Ui::NearestColour(fb, 12, 12, 12), edge = Ui::NearestColour(fb, 80, 70, 50);
    for (int y = 0; y < kStanceH; ++y)
        for (int x = 0; x < 4 * kStanceW; ++x)
        {
            const bool border = y == 0 || y == kStanceH - 1 || x == 0 || x == 4 * kStanceW - 1;
            fb.pixels[size_t(kStanceBoxY + y) * fb.width + kStanceBoxX + x] = border ? edge : dark;
        }
    for (int b = 0; b < 4; ++b)
    {
        char name[40];
        const bool highlighted = (have >> kStanceOfButton[b]) & 1;
        snprintf(name, sizeof(name), "stance-%s%s", kStanceNames[b], !any ? "-d" : highlighted ? "-h" : "");
        ui_.Image(fb, name, kStanceBoxX + b * kStanceW + 6, kStanceBoxY + 5);
    }
}

void Game::StanceBarClick(int button)
{
    if (button < 0 || button > 3)
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    CPos none = CPos::Make(0, 0, 0);
    for (size_t i = 0; i < actors.size() && i < unitSelected_.size(); ++i)
        if (unitSelected_[i] && actors[i].inWorld && actors[i].owner == localPlayer_ && world_->HasAutoTarget(actors[i]))
            QueueOrder(ORDER_STANCE, int(i), kStanceOfButton[button], none, NULL);
}

// ---------------------------------------------------------------- placement

// PlaceBuildingOrderGenerator + D2kActorPreviewPlaceBuildingPreview: the footprint's valid / unsafe tiles under
// the building preview (drawn at PreviewAlpha 0.65), the invalid ones over it.
void Game::DrawPlacement(FrameBuffer& fb, const InputState& in)
{
    std::vector<CVec>& tiles = pd_.tiles; // scratch: no allocation per frame
    if (!world_->BuildingTiles(placing_.c_str(), &tiles))
        return;
    const int cx = (in.mouseX + camera_.x) / 32, cy = (in.mouseY + camera_.y) / 32;
    const CPos topLeft = CPos::Make(cx + world_->BoundsX(), cy + world_->BoundsY(), 0);
    if (pd_.imgValid < 0 || pd_.imgInvalid < 0 || pd_.imgUnsafe < 0)
    {
        // a pack without the chrome art: the old checkered tint
        const bool ok = world_->CanPlaceBuilding(localIndex_, placing_.c_str(), topLeft);
        const uint8_t colour = ok ? Ui::NearestColour(fb, 50, 205, 50) : Ui::NearestColour(fb, 255, 0, 0);
        for (size_t t = 0; t < tiles.size(); ++t)
        {
            const int x0 = (cx + tiles[t].x) * 32 - camera_.x, y0 = (cy + tiles[t].y) * 32 - camera_.y;
            for (int y = 0; y < 32; ++y)
                for (int x = (y & 1); x < 32; x += 2)
                    if (x0 + x >= 0 && x0 + x < kMapViewW && y0 + y >= 0 && y0 + y < kScreenH)
                        fb.pixels[size_t(y0 + y) * fb.width + x0 + x] = colour;
        }
        return;
    }
    enum { kMaxTiles = 64 };
    int kind[kMaxTiles], tx[kMaxTiles], ty[kMaxTiles];
    int n = 0;
    const bool checkUnsafe = world_->PlacementChecksUnsafe(localIndex_);
    for (size_t t = 0; t < tiles.size() && n < kMaxTiles; ++t, ++n)
    {
        kind[n] = world_->PlacementCellType(localIndex_, placing_.c_str(), topLeft,
                                            CPos::Make(topLeft.X() + tiles[t].x, topLeft.Y() + tiles[t].y, 0), checkUnsafe);
        tx[n] = (cx + tiles[t].x) * 32 - camera_.x;
        ty[n] = (cy + tiles[t].y) * 32 - camera_.y;
    }
    // Overlay sprites are 32x32 with their own offset: centred on the cell centre (sprite offset - size / 2).
    for (int pass = 0; pass < 3; ++pass)
    {
        if (pass == 1)
        {
            // the preview: the type's image at the placed centre, 65 % opaque
            WPos centre;
            int image = -1;
            for (size_t t = 0; t < typeImage_.size(); ++t)
                if (typeImage_[t].first == placing_)
                    image = typeImage_[t].second;
            if (image >= 0 && world_->PlacementPos(placing_.c_str(), topLeft, &centre))
            {
                const std::vector<int>& facings = images_[size_t(image)];
                const SpriteFrame& f = mission_->Sprites().frames[facings[0]];
                const int px = (centre.x - world_->BoundsX() * 1024) * 32 / 1024 - camera_.x + f.ox;
                const int py = (centre.y - centre.z - world_->BoundsY() * 1024) * 32 / 1024 - camera_.y + f.oy;
                int bank = -1;
                for (int b = 0; b < 3; ++b)
                    if (localPlayer_ == kBankPlayers[b])
                        bank = b;
                uint8_t lut[256];
                BuildPlayerLutRange(bank, 240, 16, 128, lut);
                for (int j = 0; j < f.h; ++j)
                {
                    const int y = py + j;
                    if (y < 0 || y >= fb.height)
                        continue;
                    for (int i = 0; i < f.w; ++i)
                    {
                        const int x = px + i;
                        const uint8_t v = f.pixels[j * f.w + i];
                        if (v && x >= 0 && x < kMapViewW && kBayer[y & 3][x & 3] < 10)
                            fb.pixels[size_t(y) * fb.width + x] = lut[v];
                    }
                }
            }
            continue;
        }
        for (int k = 0; k < n; ++k)
        {
            if ((pass == 0) == (kind[k] == 1))
                continue; // pass 0: valid and unsafe; pass 2: invalid
            const int image = kind[k] == 1 ? pd_.imgInvalid : kind[k] == 2 ? pd_.imgUnsafe : pd_.imgValid;
            const ChromeFrame& f = pd_.images[size_t(image)].frames[0];
            BlitChrome(fb, image, 0, tx[k] + 16 - f.w / 2 + f.ox, ty[k] + 16 - f.h / 2 + f.oy, kMapViewW);
        }
    }
}

// ---------------------------------------------------------------- support powers

// SupportPowersWidget (ingame-player.yaml SUPPORT_POWERS at 10, 10; IconSize 60x48, IconMargin 10, IconSpriteOffset
// -1,-1; ReadyText / TinyBold overlay): one icon per power, the charge clock over it, READY or the time left.
static const int kPowerX = 10, kPowerY = 10, kPowerW = 60, kPowerH = 48, kPowerStride = 58;

int Game::PowerButtonAt(int x, int y) const
{
    if (!world_ || localIndex_ < 0 || x < kPowerX || x >= kPowerX + kPowerW || y < kPowerY)
        return -1;
    const int i = (y - kPowerY) / kPowerStride;
    return i < world_->SupportPowerCount(localIndex_) && (y - kPowerY) % kPowerStride < kPowerH ? i : -1;
}

void Game::DrawSupportPowers(FrameBuffer& fb)
{
    for (int i = 0; localIndex_ >= 0 && i < world_->SupportPowerCount(localIndex_); ++i)
    {
        int left = 0, total = 0;
        bool ready = false, targeted = false;
        if (!world_->SupportPowerAt(localIndex_, i, &pd_.powerKey, &left, &total, &ready, &targeted))
            continue;
        const int x = kPowerX, y = kPowerY + i * kPowerStride;
        const char* icon = pd_.powerKey == "NukePowerInfoOrder" ? "icon.deathhand" :
                           pd_.powerKey == "ProduceActorPower.Fremen" ? "icon.fremen" :
                           pd_.powerKey == "ProduceActorPower.Saboteur" ? "icon.saboteur" :
                           pd_.powerKey == "AirstrikePowerInfoOrder" ? "icon.ornistrike" : NULL;
        const int image = icon ? ChromeImageIndex(icon) : -1; // 4 short compares of a handful of names
        if (image < 0)
        {
            // no art for this power: a text button
            ui_.Panel(fb, "dialog", x, y, kPowerW, kPowerH);
            ui_.Text(fb, FONT_BOLD, pd_.powerKey.c_str(), x, y + 16, ready ? COLOUR_WHITE : COLOUR_GREY, ALIGN_CENTER, kPowerW);
        }
        else
        {
            const ChromeFrame& f = pd_.images[size_t(image)].frames[0];
            // DrawSpriteCentered at pos + IconSize / 2 + IconSpriteOffset
            BlitChrome(fb, image, 0, x + kPowerW / 2 - 1 - f.w / 2 + f.ox, y + kPowerH / 2 - 1 - f.h / 2 + f.oy, fb.width);
        }
        // the clock: (TotalTicks - RemainingTicks) * (Length - 1) / TotalTicks, darkening where it covers
        if (!clock_.empty())
        {
            const int fr = total == 0 ? int(clock_.size()) - 1 : (total - left) * (int(clock_.size()) - 1) / total;
            const ClockFrame& cf = clock_[size_t(fr < 0 ? 0 : fr)];
            const int cx = x + kPowerW / 2 - 1 - cf.w / 2, cy = y + kPowerH / 2 - 1 - cf.h / 2;
            for (int j = 0; j < cf.h; ++j)
                for (int k = 0; k < cf.w; ++k)
                    if (cf.mask[size_t(j) * cf.w + k] && cy + j >= 0 && cy + j < fb.height && cx + k >= 0 && cx + k < fb.width)
                    {
                        uint8_t& px = fb.pixels[size_t(cy + j) * fb.width + cx + k];
                        px = darkLut_[2][px];
                    }
        }
        char text[24];
        if (ready)
            snprintf(text, sizeof(text), "%s", ui_.Str("supportpowers-support-powers-palette.ready", "READY"));
        else
        {
            const int secs = left > 0 ? (left * 40 + 999) / 1000 : 0; // WidgetUtils.FormatTime: whole seconds, 40 ms ticks
            snprintf(text, sizeof(text), "%02d:%02d", secs / 60, secs % 60);
        }
        ui_.Text(fb, FONT_TINY_BOLD, text, x + kPowerW / 2 - 1 - ui_.TextWidth(FONT_TINY_BOLD, text) / 2,
                 y + kPowerH / 2 - 1 - ui_.LineHeight(FONT_TINY_BOLD) / 2, powerTarget_ == pd_.powerKey ? COLOUR_YELLOW : COLOUR_WHITE);
    }
}

} // namespace openra_port
