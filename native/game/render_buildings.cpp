// game/render_buildings.cpp -- package A: how a building is drawn beyond its idle sprite, bibs and idle overlays.
//
// Reference (OpenRA.Mods.Common/Traits/Render unless noted), art by PackBuilder D2kBuildingArt ("bld.<image>", BLD1):
//   WithMakeAnimation.cs + WithSpriteBody.cs: the body plays its "make" sequence (frames forward; a sale backwards,
//     Reverse) while build-incomplete; the sim's body animation (Actor::body) supplies the frame.
//   RenderSprites.NormalizeSequence (RenderSprites.cs): the body / make / production / repair art of the damage state.
//   mods D2k Traits/Render/WithCrumbleOverlay.cs: "crumble-overlay" plays once when the make animation has finished.
//   WithBuildingPlacedOverlay.cs: "crane-overlay" plays once on the producer (the Building queue's MostLikelyProducer)
//     when a building was placed. WithProductionOverlay.cs: loops while the producer produces. WithDockedOverlay.cs:
//     plays while a harvester is docked. D2k WithDeliveryOverlay.cs: while a starport delivery is under way.
//     WithRepairOverlay.cs: while a unit is repaired on the pad. WithSupportPowerActivationOverlay.cs: once on activation.
//   WithDamageOverlay.cs: the fire; its state (delay, loop count, frames) is the simulation's (Actor::overlays).
//   Modifiers/WithColoredOverlay.cs (^DisableOnLowPower, 000000B4 while "disabled" = lowpower || powerdown): a black tint of alpha
//     B4 over every non-decoration renderable of the actor; here the actor's sprites go through a darkening LUT.
//
// shortcuts (each also in the log): animation phases of looping overlays count from the sim tick 0 (production) or from
// the tick the condition began (docked, delivery, repair), not from OpenRA's Animation objects; the repair overlay loops
// while the pad repairs (OpenRA restarts it on every ResupplyTick); the support-power overlay starts when one of the
// owner's powers stops being ready; the placed overlay also fires for a deployed mcv's new construction yard (it
// cannot be told from a placed building) and goes to the producer even when that building is the new one; powerdown
// (ToggleConditionOnOrder) is not modelled by the sim, so only low power darkens; additive art (fire) is drawn opaque
// over its non-dark pixels (no palette blending on the 8-bit screen); the overlay ZOffsets are not used: all overlays
// follow their building's draw order.
#include "game.h"

#include <string.h>

#include "../engine/log.h"
#include "../engine/pack.h"
#include "../engine/render.h"

namespace openra_port {

namespace {

enum { kLayerCrumble = 1, kLayerPlaced = 2, kLayerProduction = 3, kLayerDocked = 4, kLayerDelivery = 5, kLayerRepair = 6,
       kLayerPower = 7 };
enum { kFlagNotHeavy = 1, kFlagNoRemap = 2 };
enum { kMaxLayers = 8 };

// The variant RenderSprites.NormalizeSequence picks for a damage state bit: the first whose state is reached, else the plain one.
template <class V>
const V* PickVariant(const std::vector<V>& variants, int state)
{
    for (size_t k = 0; k + 1 < variants.size(); ++k)
        if (state >= variants[k].state)
            return &variants[k];
    return &variants.back();
}

} // namespace

// One BLD1 entry (the layout is in PackBuilder D2kBuildingArt.cs); false when it is malformed.
bool Game::ParseBuildingArt(const std::vector<uint8_t>& b, BldArt* artOut)
{
    size_t p = 0;
    const int frameCount = mission_->Sprites().frameCount;
    BldArt& art = *artOut;
    art.hasBody = art.hasMake = art.colored = false;
    art.tintAlpha = 0;
    if (b[p++] != 1)
        return false;
    // Local readers (no lambdas / exceptions: the WarpOS C++ subset).
    struct VarSetReader
    {
        static bool Read(const std::vector<uint8_t>& b, size_t& p, int frameCount, BldVarSet* v)
        {
            if (p + 3 > b.size())
                return false;
            v->tickMs = PackFile::ReadU16(&b[p]);
            const int variants = b[p + 2];
            p += 3;
            if (v->tickMs <= 0 || variants == 0)
                return false;
            for (int k = 0; k < variants; ++k)
            {
                if (p + 2 > b.size())
                    return false;
                OverlayVariant var;
                var.state = b[p];
                const int frames = b[p + 1];
                p += 2;
                if (frames == 0 || p + size_t(frames) * 2 > b.size())
                    return false;
                for (int f = 0; f < frames; ++f)
                {
                    const int s = PackFile::ReadU16(&b[p + 2 * size_t(f)]);
                    if (s >= frameCount)
                        return false;
                    var.frames.push_back(s);
                }
                p += size_t(frames) * 2;
                v->variants.push_back(var);
            }
            return v->variants.back().state == 0;
        }
    };
    if (p >= b.size())
        return false;
    art.hasBody = b[p++] != 0;
    if (art.hasBody && !VarSetReader::Read(b, p, frameCount, &art.body))
        return false;
    if (p >= b.size())
        return false;
    art.hasMake = b[p++] != 0;
    if (art.hasMake && !VarSetReader::Read(b, p, frameCount, &art.make))
        return false;
    if (p >= b.size())
        return false;
    const int layers = b[p++];
    if (layers > kMaxLayers)
        return false;
    for (int l = 0; l < layers; ++l)
    {
        if (p + 3 > b.size())
            return false;
        BldLayer layer;
        layer.kind = b[p];
        layer.flags = b[p + 1];
        const size_t qlen = b[p + 2];
        p += 3;
        if (layer.kind < kLayerCrumble || layer.kind > kLayerPower || p + qlen > b.size())
            return false;
        layer.queue.assign(reinterpret_cast<const char*>(&b[p]), qlen);
        p += qlen;
        if (p + 4 > b.size())
            return false;
        layer.dx = int16_t(PackFile::ReadU16(&b[p]));
        layer.dy = int16_t(PackFile::ReadU16(&b[p + 2]));
        p += 4;
        if (!VarSetReader::Read(b, p, frameCount, &layer.vars))
            return false;
        art.layers.push_back(layer);
    }
    if (p >= b.size())
        return false;
    const int damage = b[p++];
    for (int d = 0; d < damage; ++d)
    {
        if (p >= b.size())
            return false;
        if (p + 5 > b.size())
            return false;
        BldDamage dm;
        dm.dx = int16_t(PackFile::ReadU16(&b[p + 1])); // b[p]: flags (additive)
        dm.dy = int16_t(PackFile::ReadU16(&b[p + 3]));
        p += 5;
        for (int k = 0; k < 3; ++k)
        {
            if (p >= b.size())
                return false;
            const int n = b[p++];
            if (p + size_t(n) * 2 > b.size())
                return false;
            for (int f = 0; f < n; ++f)
            {
                const int s = PackFile::ReadU16(&b[p + 2 * size_t(f)]);
                if (s >= frameCount)
                    return false;
                dm.frames[k].push_back(s);
            }
            p += size_t(n) * 2;
        }
        art.damage.push_back(dm);
    }
    if (p >= b.size())
        return false;
    art.colored = b[p++] != 0;
    if (art.colored)
    {
        if (p + 4 != b.size())
            return false;
        art.tintAlpha = b[p + 3]; // black tint (000000B4): the colour channels are all 0 in d2k
        if (b[p] != 0 || b[p + 1] != 0 || b[p + 2] != 0)
            art.colored = false; // only a black tint is darkened here
        p += 4;
    }
    return p == b.size();
}

bool Game::LoadBuildingArt(const PackFile& pack)
{
    bldArt_.clear();
    bld_.clear();
    bldList_.clear();
    bldById_.clear();
    bldByType_.clear();
    bldTintAlpha_ = -1;
    bldTintGen_ = 0;
    frozenSnap_.clear(); // gaps-ui: a new mission's actors
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        if (pack.EntryType(int(e)) != PACK_TYPE_BLD1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.size() < 2 || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            continue;
        const char* name = pack.EntryName(int(e));
        BldArt art;
        if (strlen(name) < 5 || !ParseBuildingArt(b, &art))
        {
            LogLine("game: building art entry %.40s is malformed, skipped", name);
            continue;
        }
        art.image = name + 4; // after "bld."
        if (!ArtWanted(art.image))
            continue;
        bldArt_.push_back(art);
    }

    // Which actor draws which art: the tick-0 actors by id ("actimg"), the runtime types by type ("typeimg").
    const int ai = pack.FindEntry("actimg");
    if (ai >= 0 && pack.EntryType(ai) == PACK_TYPE_AIM1)
    {
        std::vector<uint8_t> b(pack.EntrySize(ai));
        if (b.size() < 3 || !pack.ReadEntryConst(ai, &b[0], b.size()))
            return false;
        size_t p = 1 + b[0];
        if (p + 2 > b.size())
            return false;
        const int count = PackFile::ReadU16(&b[p]);
        p += 2;
        for (int i = 0; i < count; ++i)
        {
            if (p + 5 > b.size())
                return false;
            const uint32_t id = PackFile::ReadU32(&b[p]);
            const size_t len = b[p + 4];
            p += 5;
            if (p + len > b.size())
                return false;
            const std::string image(reinterpret_cast<const char*>(&b[p]), len);
            p += len;
            for (size_t k = 0; k < bldArt_.size(); ++k)
                if (bldArt_[k].image == image)
                    bldById_.push_back(std::make_pair(id, int(k)));
        }
    }
    // typeimg: skirmish packs have a list per faction when they differ (see Game::LoadImages): keys "<type>#<faction>" per faction in the
    // game, plain keys from the local faction's list.
    const int passes = skFactions_.empty() ? 1 : 1 + int(skFactions_.size());
    for (int pass = 0; pass < passes; ++pass)
    {
        const std::string faction = pass == 0 ? skLocalFaction_ : skFactions_[size_t(pass - 1)];
        int ti = skFactions_.empty() ? -1 : pack.FindEntry(("typeimg#" + faction).c_str());
        if (ti < 0 && pass > 0)
            continue;
        if (ti < 0)
            ti = pack.FindEntry("typeimg");
        if (ti < 0 || pack.EntryType(ti) != PACK_TYPE_TIM1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(ti));
        if (b.size() < 2 || !pack.ReadEntryConst(ti, &b[0], b.size()))
            return false;
        size_t p = 2;
        for (int i = 0, n = PackFile::ReadU16(&b[0]); i < n; ++i)
        {
            std::string str[2];
            for (int k = 0; k < 2; ++k)
            {
                if (p >= b.size() || p + 1 + b[p] > b.size())
                    return false;
                str[k].assign(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
                p += 1 + b[p];
            }
            const std::string split = str[1] + "#" + faction;
            for (size_t k = 0; k < bldArt_.size(); ++k)
                if (bldArt_[k].image == str[1] || (!skFactions_.empty() && bldArt_[k].image == split))
                    bldByType_.push_back(std::make_pair(pass == 0 ? str[0] : str[0] + "#" + faction, int(k)));
        }
    }
    return true;
}

// After each sim tick: new actors get their art; the overlay conditions are read from the sim (read-only queries).
void Game::BuildingsTick()
{
    if (bldArt_.empty() || !world_)
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const size_t first = bld_.size();
    while (bld_.size() < actors.size())
    {
        const SimWorld::Actor& a = actors[bld_.size()];
        BldActor s;
        memset(&s, 0, sizeof(s));
        s.art = -1;
        for (size_t k = 0; k < bldById_.size(); ++k)
            if (bldById_[k].first == a.id)
                s.art = bldById_[k].second;
        if (s.art < 0)
        {
            const std::string suffix = ArtSuffix(a), key = a.type + suffix;
            for (size_t k = 0; k < bldByType_.size(); ++k)
                if (bldByType_[k].first == a.type)
                    s.art = bldByType_[k].second;
            if (!suffix.empty())
                for (size_t k = 0; k < bldByType_.size(); ++k)
                    if (bldByType_[k].first == key)
                        s.art = bldByType_[k].second;
        }
        if (s.art >= 0)
        {
            bldList_.push_back(bld_.size());
            s.wasIncomplete = a.buildIncomplete;
        }
        bld_.push_back(s);
    }
    // A building placed at runtime (WithMakeAnimation begins at once): PlaceBuilding.ResolveOrder ->
    // INotifyBuildingPlaced on the Building queue's MostLikelyProducer (WithBuildingPlacedOverlay).
    for (size_t i = first; i < actors.size(); ++i)
    {
        if (bld_[i].art < 0 || !actors[i].buildIncomplete || actors[i].ownerIndex < 0 || simTick_ == 0)
            continue;
        const int producer = world_->MostLikelyProducer(actors[i].ownerIndex, "Building");
        if (producer < 0 || bld_[size_t(producer)].art < 0)
            continue;
        const BldArt& pa = bldArt_[size_t(bld_[size_t(producer)].art)];
        for (size_t l = 0; l < pa.layers.size(); ++l)
            if (pa.layers[l].kind == kLayerPlaced)
            {
                bld_[size_t(producer)].start[l] = simTick_;
                bld_[size_t(producer)].active |= 1u << l;
            }
    }

    for (size_t n = 0; n < bldList_.size(); ++n)
    {
        const size_t i = bldList_[n];
        const SimWorld::Actor& a = actors[i];
        BldActor& s = bld_[i];
        if (!a.inWorld || a.isDead)
            continue;
        const BldArt& art = bldArt_[size_t(s.art)];
        const bool madeNow = s.wasIncomplete && !a.buildIncomplete;
        s.wasIncomplete = a.buildIncomplete;
        for (size_t l = 0; l < art.layers.size(); ++l)
        {
            const BldLayer& layer = art.layers[l];
            const uint32_t bit = 1u << l;
            const bool was = (s.active & bit) != 0;
            bool now = was;
            switch (layer.kind)
            {
            case kLayerCrumble:
                if (madeNow)
                {
                    s.start[l] = simTick_;
                    now = true;
                }
                break;
            case kLayerProduction:
                now = !a.buildIncomplete && world_->IsProducingAt(a, layer.queue.c_str());
                break;
            case kLayerDocked:
                now = a.dockedClient >= 0;
                break;
            case kLayerDelivery:
                now = world_->IsDelivering(a);
                break;
            case kLayerRepair:
                now = world_->IsRepairingUnit(a);
                break;
            case kLayerPower:
            {
                uint32_t ready = 0;
                int ticksLeft, total;
                bool isReady, targeted;
                for (int k = 0, c = world_->SupportPowerCount(a.ownerIndex); k < c && k < 32; ++k)
                    if (world_->SupportPowerAt(a.ownerIndex, k, &bldKey_, &ticksLeft, &total, &isReady, &targeted) && isReady)
                        ready |= 1u << k;
                if (s.powerReady & ~ready) // a power that was ready is not: it was activated
                {
                    s.start[l] = simTick_;
                    now = true;
                }
                s.powerReady = ready;
                break;
            }
            default:
                break;
            }
            // Overlays that play once end after their sequence.
            if (now && (layer.kind == kLayerCrumble || layer.kind == kLayerPlaced || layer.kind == kLayerPower))
            {
                const BldVarSet& v = layer.vars;
                const OverlayVariant* shown = PickVariant(v.variants, world_->DamageBitOf(a)); // the variant drawn
                if ((simTick_ - s.start[l]) * 40 >= long(v.tickMs) * long(shown->frames.size()))
                    now = false;
            }
            else if (now && !was && (layer.kind == kLayerDocked || layer.kind == kLayerDelivery || layer.kind == kLayerRepair))
                s.start[l] = simTick_;
            if (now)
                s.active |= bit;
            else
                s.active &= ~bit;
        }
    }
}

// gaps-ui: bldTint_ (palette index -> darkened by alpha) for the palette now.
void Game::EnsureBldTint(FrameBuffer& fb, int alpha)
{
    if (bldTintGen_ == fb.paletteGen && bldTintAlpha_ == alpha)
        return;
    bldTintGen_ = fb.paletteGen;
    bldTintAlpha_ = alpha;
    const int keep = 255 - alpha; // lerp(colour, black, alpha / 255)
    for (int i = 0; i < 256; ++i)
        bldTint_[i] = i == 0 ? 0 : Ui::NearestColour(fb, int((fb.palette[i] >> 16) & 255) * keep / 255,
                                                     int((fb.palette[i] >> 8) & 255) * keep / 255,
                                                     int(fb.palette[i] & 255) * keep / 255);
}

// gaps-ui: a sprite of an actor's body; recorded for FrozenActorLayer while frozenRec_ is set (DrawActors).
void Game::BlitLayer(FrameBuffer& fb, const SpriteFrame& f, int x, int y, const uint8_t* lut, bool plain)
{
    if (frozenRec_ && frozenRec_->n < int(kFrozenLayers))
    {
        FrozenLayer& l = frozenRec_->l[frozenRec_->n++];
        l.f = &f;
        l.dx = int16_t(x - frozenRecX_);
        l.dy = int16_t(y - frozenRecY_);
        l.plain = plain ? 1 : 0;
    }
    BlitSprite(fb, f.pixels, f.w, f.h, x, y, lut);
}

bool Game::DrawBuildingBody(FrameBuffer& fb, size_t index, int x, int y, const SpriteFrame& idle, uint8_t* lut)
{
    const int artIndex = BuildingArtOf(index);
    if (artIndex < 0)
        return false;
    const BldArt& art = bldArt_[size_t(artIndex)];
    const BldActor& s = bld_[index];
    const SimWorld::Actor& a = world_->Actors()[index];
    const int state = world_->DamageBitOf(a);
    const SpriteFrame* frames = mission_->Sprites().frames;

    // The body's art: the make frame while build-incomplete, else the damage state's idle sequence.
    const SpriteFrame* body = &idle;
    bool reverse = false;
    const int makeFrame = a.buildIncomplete ? world_->BuildingMakeFrame(a, &reverse) : -1;
    const BldVarSet* set = NULL;
    int frame = 0;
    if (makeFrame >= 0 && art.hasMake)
    {
        set = &art.make;
        frame = makeFrame;
    }
    else if (!a.buildIncomplete && art.hasBody)
    {
        set = &art.body;
        frame = int(simTick_ * 40 / art.body.tickMs);
    }
    if (set)
    {
        const OverlayVariant* v = PickVariant(set->variants, state);
        const int n = int(v->frames.size());
        if (set == &art.make)
        {
            frame = frame >= n ? n - 1 : frame;
            if (reverse)
                frame = n - 1 - frame; // PlayCustomAnimationBackwards: the sequence from its last frame
        }
        else
            frame %= n;
        body = &frames[v->frames[size_t(frame)]];
    }

    // ^DisableOnLowPower's WithColoredOverlay: the actor's sprites darkened while "disabled" (the owner's power is low,
    // or the actor is powered down: ^DisableOnLowPowerOrPowerDown's GrantCondition@IDISABLE).
    if (art.colored && a.ownerIndex >= 0 && world_->ActorDisabled(a))
    {
        EnsureBldTint(fb, art.tintAlpha);
        for (int i = 1; i < 256; ++i)
            lut[i] = bldTint_[lut[i]];
        if (frozenRec_)
            frozenRec_->tintAlpha = art.tintAlpha; // gaps-ui: the frozen image is darkened as last seen
    }

    // The body at the idle frame's anchor (x - idle.ox) plus its own offset.
    const int ax = x - idle.ox, ay = y - idle.oy;
    const int bx = ax + body->ox, by = ay + body->oy;
    BlitLayer(fb, *body, bx, by, lut);
    DrawOverlays(fb, index, bx, by, *body, lut);

    uint8_t plain[256];
    bool havePlain = false;
    // The overlay layers wait for the make animation (RequiresCondition !build-incomplete); WithDamageOverlay has no such condition.
    for (size_t l = 0; l < art.layers.size() && !a.buildIncomplete; ++l)
    {
        const BldLayer& layer = art.layers[l];
        if (!(s.active & (1u << l)) || ((layer.flags & kFlagNotHeavy) && state >= 8))
            continue;
        const BldVarSet& vs = layer.vars;
        const OverlayVariant* v = PickVariant(vs.variants, state);
        const long n = long(v->frames.size());
        long f;
        if (layer.kind == kLayerProduction)
            f = (simTick_ * 40 / vs.tickMs) % n;
        else if (layer.kind == kLayerDocked || layer.kind == kLayerDelivery || layer.kind == kLayerRepair)
            f = ((simTick_ - s.start[l]) * 40 / vs.tickMs) % n;
        else
        {
            f = (simTick_ - s.start[l]) * 40 / vs.tickMs;
            if (f >= n)
                continue;
        }
        const SpriteFrame& g = frames[v->frames[size_t(f)]];
        const uint8_t* use = lut;
        if (layer.flags & kFlagNoRemap) // a non-player palette (the conyard's crane, Palette: d2k)
        {
            if (!havePlain)
            {
                for (int i = 0; i < 256; ++i)
                    plain[i] = uint8_t(i);
                havePlain = true;
            }
            use = plain;
        }
        BlitLayer(fb, g, ax + layer.dx + g.ox, ay + layer.dy + g.oy, use, use != lut);
    }

    // WithDamageOverlay: the simulation's overlay state (it also draws SharedRandom for the delays and loop counts).
    if (!a.overlays.empty() && a.overlays.size() == art.damage.size())
        for (size_t k = 0; k < a.overlays.size(); ++k)
        {
            const SimWorld::Actor::OverlayState& o = a.overlays[k];
            if (!o.playing || o.seq < 0 || o.seq > 2)
                continue;
            const std::vector<int>& fl = art.damage[k].frames[o.seq];
            if (o.frame < 0 || size_t(o.frame) >= fl.size())
                continue;
            const SpriteFrame& g = frames[fl[size_t(o.frame)]];
            BlitLayer(fb, g, ax + art.damage[k].dx + g.ox, ay + art.damage[k].dy + g.oy, lut);
        }
    return true;
}

} // namespace openra_port
