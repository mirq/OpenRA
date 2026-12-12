// game/render_units.cpp -- package C: unit animations. Cosmetic only: reads the simulation's state, never
// changes it, draws nothing the simulation depends on.
//
// Reference (OpenRA.Mods.Common/Traits/Render/):
//   WithInfantryBody.cs   stand / run / attack / idle animations and the TakeCover prone variants. The simulation
//                         already ports its state machine (SimActor::wibState 0 Idle, 1 Attacking, 2 Moving,
//                         3 Waiting, 4 IdleAnimating, `anim` for the PlayThen animations, `idleSequence`);
//                         a repeating "run" has no callback, so its frame is counted here from the state change.
//   WithDockingAnimation.cs + WithSpriteBody.cs   the harvester's dock (forwards), dock-loop, undock (backwards)
//   WithHarvestOverlay.cs one "harvest" puff per harvested load (WithHarvestOverlay.Harvested -> PlayThen)
//   WithShadow.cs         the body's silhouette at ground level, 55 % black (aircraft, aircraft husks)
//   WithAttackOverlay.cs  sandworm mouth + sand, PlayThen from the start of an attack
//   WithMakeAnimation.cs  sandworm.script: the "mouth" sequence as its body while its Mobile is paused
//   WithFacingSpriteBody.cs / WithSpriteBody.cs   a body sequence with several frames (ornithopter) repeats
//   OpenRA.Mods.Common/Traits/Cloak.cs  ModifyRender: a cloaked actor the viewer may see is drawn at alpha 0.55
//                         (hidden ones never get here: SimWorld::CanBeViewedByPlayer)
//
// Shortcuts (8-bit indexed screen, no blending): translucency (cloak 0.55, harvest / sand Alpha 0.5) is a
// screen-space checkerboard (every other pixel); the shadow darkens what is under it through a 45 % brightness
// palette map; the sand / mouth / harvest sheets with RGBA frames take the nearest base palette slot (PackBuilder).
// gaps-ui: the carried unit's shadow under a carryall (DrawCargoShadow), WithIdleAnimation's lightning on the worm.
// WithMuzzleOverlay (not part of this package), WithAttackOverlay Delay (none in d2k).
#include "game.h"

#include <string.h>

#include "../engine/log.h"

namespace openra_port {

namespace {

// The roles PackBuilder D2kUnitArt writes (keep in step with its header comment).
enum UnitRole
{
    R_STAND = 0, R_RUN = 1, R_ATTACK = 2, R_PRONE_STAND = 3, R_PRONE_RUN = 4, R_PRONE_ATTACK = 5,
    R_DOCK = 6, R_DOCK_LOOP = 7, R_HARVEST = 8, R_OVERLAY_A = 9, R_OVERLAY_B = 10, R_IDLE = 12, R_BODY = 20,
    R_COUNT = 24
};
enum { F_SHADOW = 1, F_CLOAK = 2, F_INFANTRY = 4 };
enum { BODY_DOCK_KIND = 1, BODY_UNDOCK_KIND = 2 }; // SimActor::bodyAfterKind (engine/harvest.cpp)

// Util.IndexFacing: the sprite whose facing is nearest.
int FacingOf(int facing, int n)
{
    if (n <= 1 || facing < 0)
        return 0;
    const int step = 1024 / n;
    return (((facing + step / 2) & 1023) / step) % n;
}

// Opaque pixels of a sprite, skipping the other pixels of a checkerboard when `dither` (screen-space parity).
void BlitMasked(FrameBuffer& fb, const SpriteFrame& f, int x, int y, const uint8_t* lut, bool dither)
{
    if (!dither)
    {
        BlitSprite(fb, f.pixels, f.w, f.h, x, y, lut);
        return;
    }
    const int x0 = x < 0 ? -x : 0, y0 = y < 0 ? -y : 0;
    const int x1 = x + f.w > fb.width ? fb.width - x : f.w;
    const int y1 = y + f.h > fb.height ? fb.height - y : f.h;
    for (int sy = y0; sy < y1; ++sy)
    {
        const uint8_t* src = f.pixels + sy * f.w;
        uint8_t* dst = fb.pixels + size_t(y + sy) * fb.width + x;
        for (int sx = x0 + (((x + x0 + y + sy) & 1) ? 1 : 0); sx < x1; sx += 2)
            if (src[sx] != 0)
                dst[sx] = lut ? lut[src[sx]] : src[sx];
    }
}

// WithShadow: every opaque pixel of the sprite darkens the map pixel under it.
void BlitShadow(FrameBuffer& fb, const SpriteFrame& f, int x, int y, const uint8_t* shade)
{
    const int x0 = x < 0 ? -x : 0, y0 = y < 0 ? -y : 0;
    const int x1 = x + f.w > fb.width ? fb.width - x : f.w;
    const int y1 = y + f.h > fb.height ? fb.height - y : f.h;
    for (int sy = y0; sy < y1; ++sy)
    {
        const uint8_t* src = f.pixels + sy * f.w;
        uint8_t* dst = fb.pixels + size_t(y + sy) * fb.width + x;
        for (int sx = x0; sx < x1; ++sx)
            if (src[sx] != 0)
                dst[sx] = shade[dst[sx]];
    }
}

} // namespace

bool Game::LoadUnitArt(const PackFile& pack)
{
    unitArt_.clear();
    unitView_.clear();
    shadowLutGen_ = 0xFFFFFFFFu; // built at the first shadow
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        if (pack.EntryType(int(e)) != PACK_TYPE_UAR1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.size() < 2 || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            return false;
        UnitArtInfo art;
        art.type = pack.EntryName(int(e)) + 5; // after "uart."
        if (!ArtWanted(art.type))
            continue;
        for (int r = 0; r < R_COUNT; ++r)
            art.role[r] = -1;
        art.flags = b[0];
        const int count = b[1];
        size_t p = 2;
        for (int i = 0; i < count; ++i)
        {
            if (p + 5 > b.size())
                return false;
            const int role = b[p];
            UnitAnimArt an;
            an.tickMs = PackFile::ReadU16(&b[p + 1]);
            an.facings = b[p + 3];
            an.length = b[p + 4];
            p += 5;
            const size_t n = size_t(an.facings) * an.length;
            if (role >= R_COUNT || an.facings == 0 || an.length == 0 || an.tickMs <= 0 || p + 2 * n > b.size())
                return false;
            for (size_t k = 0; k < n; ++k)
            {
                const int s = PackFile::ReadU16(&b[p + 2 * k]);
                if (s >= mission_->Sprites().frameCount)
                    return false;
                an.sprites.push_back(s);
            }
            p += 2 * n;
            art.role[role] = int(art.anims.size());
            art.anims.push_back(an);
        }
        if (p != b.size())
            return false;
        unitArt_.push_back(art);
    }
    return true;
}

void Game::EnsureShadowLut(FrameBuffer& fb)
{
    if (shadowLutGen_ == fb.paletteGen)
        return;
    shadowLutGen_ = fb.paletteGen;
    for (int i = 0; i < 256; ++i)
        shadowLut_[i] = Ui::NearestColour(fb, int((fb.palette[i] >> 16) & 255) * 45 / 100,
                                          int((fb.palette[i] >> 8) & 255) * 45 / 100,
                                          int(fb.palette[i] & 255) * 45 / 100);
}

// gaps-ui: WithShadow clones every non-decoration renderable of the carrier, including Carryall.Render's preview of the
// carried unit, and offsets the clones down by the carrier's height (the same offset as the carrier's own shadow).
// (x, y): where the cargo sprite `g` is drawn (the preview's own LocalOffset included). Does nothing for carriers
// without WithShadow.
void Game::DrawCargoShadow(FrameBuffer& fb, size_t carrier, const SpriteFrame& g, int x, int y)
{
    const SimWorld::Actor& a = world_->Actors()[carrier];
    const std::string cargoKey = a.type + ArtSuffix(a);
    for (size_t t = 0; t < unitArt_.size(); ++t)
        if (unitArt_[t].type == a.type || unitArt_[t].type == cargoKey)
        {
            if (!(unitArt_[t].flags & F_SHADOW))
                return;
            EnsureShadowLut(fb);
            BlitShadow(fb, g, x, y + a.pos.z * 32 / 1024, shadowLut_);
            return;
        }
}

void Game::DrawUnitBody(FrameBuffer& fb, size_t index, const SpriteFrame& stand, int x, int y, const uint8_t* lut)
{
    if (unitArt_.empty())
    {
        BlitLayer(fb, stand, x, y, lut);
        return;
    }
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    if (unitView_.size() < actors.size())
    {
        UnitView none;
        none.art = -2;
        none.state = -1;
        none.stateStart = 0;
        none.contents = -1;
        none.harvestStart = -1;
        none.wormWas = false;
        none.wormStart = -1;
        none.bodyStart = -1;
        none.lightTick = none.lightStart = -1;
        none.lightLeft = 0;
        none.lightSeq = -1;
        unitView_.resize(actors.size(), none);
    }
    const SimWorld::Actor& a = actors[index];
    UnitView& v = unitView_[index];
    if (v.art == -2)
    {
        v.art = -1;
        const std::string key = a.type + ArtSuffix(a);
        for (size_t t = 0; t < unitArt_.size(); ++t)
            if (unitArt_[t].type == a.type || unitArt_[t].type == key)
                v.art = int(t);
    }
    if (v.art < 0)
    {
        BlitLayer(fb, stand, x, y, lut);
        return;
    }
    const UnitArtInfo& art = unitArt_[size_t(v.art)];
    SpriteFrame* const frames = mission_->Sprites().frames;
    const int ax = x - stand.ox, ay = y - stand.oy; // the actor's anchor: the stand sprite is drawn at anchor + its offset

    // ---- which sprite is the body now
    int sprite = -1;
    if ((art.flags & F_INFANTRY) && art.role[R_STAND] >= 0)
    {
        // WithInfantryBody: prone only exists with TakeCover (the prone roles are written together)
        const bool prone = a.isProne && art.role[R_PRONE_STAND] >= 0;
        int role = prone ? R_PRONE_STAND : R_STAND;
        long frame = 0;
        if (a.wibState == 2 && art.role[prone ? R_PRONE_RUN : R_RUN] >= 0)
        {
            role = prone ? R_PRONE_RUN : R_RUN;
            // PlayRepeating restarts at frame 0 whenever the state or the prone prefix changes
            const int key = 2 * 2 + (prone ? 1 : 0);
            if (v.state != key)
            {
                v.state = key;
                v.stateStart = simTick_;
            }
            const UnitAnimArt& an = art.anims[size_t(art.role[role])];
            frame = (simTick_ - v.stateStart) * 40 / an.tickMs % an.length;
        }
        else
        {
            v.state = -1;
            if (a.wibState == 1 && art.role[prone ? R_PRONE_ATTACK : R_ATTACK] >= 0)
            {
                role = prone ? R_PRONE_ATTACK : R_ATTACK;
                frame = a.anim.frame; // PlayThen(attack): the simulation steps it with Animation.Tick(40)
            }
            else if (a.wibState == 4 && !prone && a.idleSequence >= 0 && a.idleSequence < 8 &&
                     art.role[R_IDLE + a.idleSequence] >= 0)
            {
                role = R_IDLE + a.idleSequence;
                frame = a.anim.frame;
            }
        }
        const UnitAnimArt& an = art.anims[size_t(art.role[role])];
        if (frame < 0)
            frame = 0;
        if (frame >= an.length)
            frame = an.length - 1;
        sprite = an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length + size_t(frame)];
    }
    else if (art.role[R_DOCK] >= 0 && a.body.hasTickFunc && a.body.then &&
             (a.bodyAfterKind == BODY_DOCK_KIND || a.bodyAfterKind == BODY_UNDOCK_KIND))
    {
        // WithDockingAnimation: dock forwards, undock backwards (PlayCustomAnimationBackwards: same timing)
        const UnitAnimArt& an = art.anims[size_t(art.role[R_DOCK])];
        long frame = a.body.frame < 0 ? 0 : a.body.frame >= an.length ? an.length - 1 : a.body.frame;
        if (a.bodyAfterKind == BODY_UNDOCK_KIND)
            frame = an.length - 1 - frame;
        sprite = an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length + size_t(frame)];
    }
    else if (art.role[R_DOCK_LOOP] >= 0 && a.reservedHost >= 0 && a.reservedHost < int(actors.size()) &&
             actors[size_t(a.reservedHost)].dockedClient == int(index))
    {
        // the dock-loop while the refinery unloads (the client is the dock host's dockedClient)
        const UnitAnimArt& an = art.anims[size_t(art.role[R_DOCK_LOOP])];
        sprite = an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length + size_t((simTick_ * 40 / an.tickMs) % an.length)];
    }
    else if (a.mobilePaused && art.role[R_OVERLAY_A] >= 0 && (art.flags & F_INFANTRY) == 0 && a.body.frame >= 0)
    {
        // WithMakeAnimation of sandworm.script: the "mouth" sequence while its Mobile is paused (Actor::body)
        const UnitAnimArt& an = art.anims[size_t(art.role[R_OVERLAY_A])];
        sprite = an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length +
                            size_t(a.body.frame >= an.length ? an.length - 1 : a.body.frame)];
    }
    else if (art.role[R_BODY] >= 0)
    {
        // WithFacingSpriteBody: PlayRepeating(idle) of a multi-frame sequence (the ornithopter's rotor)
        const UnitAnimArt& an = art.anims[size_t(art.role[R_BODY])];
        if (v.bodyStart < 0)
            v.bodyStart = simTick_; // first seen: the actor's own animation phase
        sprite = an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length +
                            size_t(((simTick_ - v.bodyStart) * 40 / an.tickMs) % an.length)];
    }
    // ---- WithIdleAnimation (sandworm lightning, additive in OpenRA): every Interval ticks (160 in d2k; PackBuilder checks) a
    // random one of Sequences plays once as the body, while !attacking (TraitDisabled cancels it; the countdown only runs
    // enabled). shortcuts: the countdown starts at the actor's first draw and the sequence pick is a hash of the tick (OpenRA:
    // Game.CosmeticRandom), additive blending is a plain draw in the nearest palette slots.
    if (!(art.flags & F_INFANTRY) && art.role[R_IDLE] >= 0)
    {
        enum { kIdleInterval = 160 };
        if (v.lightTick < 0)
        {
            v.lightTick = simTick_;
            v.lightLeft = kIdleInterval;
        }
        long dt = simTick_ - v.lightTick;
        v.lightTick = simTick_;
        if (a.wormAttacking)
            v.lightSeq = -1;
        else
            for (; dt > 0; --dt)
                if (--v.lightLeft <= 0)
                {
                    int n = 0;
                    while (n < 8 && art.role[R_IDLE + n] >= 0)
                        ++n;
                    v.lightLeft = kIdleInterval;
                    v.lightSeq = int(((unsigned long)(simTick_ * 2654435761UL + index * 40503UL) >> 8) % (unsigned long)n);
                    v.lightStart = simTick_;
                }
        if (v.lightSeq >= 0)
        {
            const UnitAnimArt& an = art.anims[size_t(art.role[R_IDLE + v.lightSeq])];
            const long frame = (simTick_ - v.lightStart) * 40 / an.tickMs;
            if (frame >= an.length)
                v.lightSeq = -1;
            else
                sprite = an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length + size_t(frame)];
        }
    }
    const SpriteFrame& body = sprite >= 0 ? frames[sprite] : stand;

    // ---- WithShadow: the silhouette at ground level (OffsetBy(-height)), under the body
    if (art.flags & F_SHADOW)
    {
        EnsureShadowLut(fb);
        const int lift = a.pos.z * 32 / 1024; // pixels above the ground
        BlitShadow(fb, body, ax + body.ox, ay + body.oy + lift, shadowLut_);
    }

    // ---- the body; Cloak.ModifyRender: alpha 0.55 while cloaked and visible to the local player
    const bool cloaked = (art.flags & F_CLOAK) && a.info >= 0 && world_->Cloaked(a);
    BlitMasked(fb, body, ax + body.ox, ay + body.oy, lut, cloaked);

    // ---- WithHarvestOverlay: one play of "harvest" per load harvested (an increase of the contents)
    if (art.role[R_HARVEST] >= 0)
    {
        // WithHarvestOverlay.Harvested: ignored while the puff still plays ("if (visible) return")
        if (v.contents >= 0 && a.harvContents > v.contents && v.harvestStart < 0)
            v.harvestStart = simTick_;
        v.contents = a.harvContents;
        const UnitAnimArt& an = art.anims[size_t(art.role[R_HARVEST])];
        if (v.harvestStart >= 0)
        {
            const long frame = (simTick_ - v.harvestStart) * 40 / an.tickMs;
            if (frame < an.length)
            {
                const SpriteFrame& o = frames[an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length + size_t(frame)]];
                BlitMasked(fb, o, ax + o.ox, ay + o.oy, lut, true);
            }
            else
                v.harvestStart = -1;
        }
    }

    // ---- WithAttackOverlay (sandworm): the mouth, then the sand, played once from the start of an attack
    if (art.role[R_OVERLAY_A] >= 0)
    {
        if (a.wormAttacking && !v.wormWas)
            v.wormStart = simTick_;
        v.wormWas = a.wormAttacking;
        if (v.wormStart >= 0)
        {
            bool any = false;
            for (int r = R_OVERLAY_A; r <= R_OVERLAY_B; ++r)
            {
                if (art.role[r] < 0)
                    continue;
                const UnitAnimArt& an = art.anims[size_t(art.role[r])];
                const long frame = (simTick_ - v.wormStart) * 40 / an.tickMs;
                if (frame >= an.length)
                    continue;
                any = true;
                const SpriteFrame& o = frames[an.sprites[size_t(FacingOf(a.facing, an.facings)) * an.length + size_t(frame)]];
                BlitMasked(fb, o, ax + o.ox, ay + o.oy, lut, r == R_OVERLAY_B); // sand: Alpha 0.5
            }
            if (!any)
                v.wormStart = -1;
        }
    }
}

} // namespace openra_port
