// engine/shroud.cpp -- SimWorld's visibility model (see simworld.h): OpenRA's per-player Shroud
// with fog (OpenRA.Game/Traits/Player/Shroud.cs), the actors' RevealsShroud sources
// (OpenRA.Mods.Common/Traits/AffectsShroud.cs, RevealsShroud.cs), HiddenUnderFog
// (Traits/Modifiers/HiddenUnderFog.cs), FrozenUnderFog (Traits/Modifiers/FrozenUnderFog.cs) with the
// FrozenActorLayer (OpenRA.Game/Traits/Player/FrozenActorLayer.cs) and Target.Recalculate
// (OpenRA.Mods.Common/TargetExtensions.cs). The rules come from the "shroud" entry (PackBuilder
// D2kShroud.cs), which refuses everything not modelled here (explored map, fog off, generated
// shroud, conditional / modified reveal ranges, visibility modifiers).
//
// The map is flat and rectangular (checked by PackBuilder), so a projected cell (PPos) is the cell.
#include "simworld.h"
#include "../script/mission.h"

#include <algorithm>
#include <stdlib.h>
#include <string.h>

namespace openra_port {

namespace {

struct ShroudReader
{
    const uint8_t* p;
    const uint8_t* end;
    bool ok;

    bool Need(size_t n)
    {
        if (!ok || size_t(end - p) < n)
            ok = false;
        return ok;
    }
    int U8() { return Need(1) ? *p++ : 0; }
    std::string Str()
    {
        const int n = U8();
        if (!Need(size_t(n)))
            return std::string();
        const std::string s(reinterpret_cast<const char*>(p), size_t(n));
        p += n;
        return s;
    }
    int S16()
    {
        if (!Need(2))
            return 0;
        const int v = int16_t(PackFile::ReadU16(p));
        p += 2;
        return v;
    }
    int U16()
    {
        if (!Need(2))
            return 0;
        const int v = PackFile::ReadU16(p);
        p += 2;
        return v;
    }
    int32_t S32()
    {
        if (!Need(4))
            return 0;
        const int32_t v = int32_t(PackFile::ReadU32(p));
        p += 4;
        return v;
    }
};

enum { CELL_SHROUD = 0, CELL_FOG = 1, CELL_VISIBLE = 2 };
enum { VIS_FOOTPRINT = 0, VIS_CENTER = 1, VIS_GROUND = 2 };   // VisibilityType
enum { DEFAULT_VISIBLE = 0, HIDDEN_UNDER_FOG = 1, FROZEN_UNDER_FOG = 2 };

// pos - new WVec(0, pos.Z, pos.Z): the position projected into the shroud plane.
WPos Projected(const WPos& pos) { return WPos::Make(pos.x, pos.y - pos.z, 0); }

} // namespace

// "shroud" SHR1: the layout is documented in PackBuilder/D2kShroud.cs.
bool SimWorld::LoadShroud(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("shroud");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_SHR2)
    {
        snprintf(err, errLen, "shroud entry missing (rebuild the mission pack)");
        return false;
    }
    std::vector<uint8_t> buf(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "shroud entry unreadable");
        return false;
    }
    ShroudReader r = { &buf[0], &buf[0] + buf.size(), true };
    const int version = r.U8();
    if (version != 5 && version != 6)
    {
        snprintf(err, errLen, "shroud entry version %d unknown (rebuild the mission pack)", version);
        return false;
    }
    if (r.U8() != int(shroud_.size()) || shroud_.size() > 32)
        r.ok = false;
    const size_t cells = size_t(mapW_) * mapH_;
    for (size_t p = 0; p < shroud_.size(); ++p)
    {
        PlayerShroud& s = shroud_[p];
        const int flags = r.U8();
        s.isBot = (flags & 1) != 0;
        s.fogOff = false;
        s.playable = version >= 6 ? (flags & 2) != 0 : !s.isBot; // v5: no Playable byte
        s.visibleCount.assign(cells, 0);
        s.explored.assign(cells, 0);
        s.resolved.assign(cells, CELL_SHROUD);
        s.changes.clear();
    }
    if (r.U16() != int(actors_.size()))
        r.ok = false;
    reveal_.resize(actors_.size());
    size_t records = actors_.size();
    for (size_t i = 0; r.ok; ++i)
    {
        if (i == actors_.size())
        {
            // The templates' records (plan P6: actors created at runtime, see economy.cpp).
            templateReveal_.resize(size_t(r.U8()));
            records = actors_.size() + templateReveal_.size();
        }
        if (i >= records)
            break;
        Reveal& v = i < actors_.size() ? reveal_[i] : templateReveal_[i - actors_.size()];
        v.reveals = r.U8() != 0;
        v.range = v.minRange = v.threshold = v.type = v.relationships = 0;
        v.altRange = -1;
        v.altActive = false;
        v.airPair = false;
        v.airState = 0;
        v.extGated = false;
        v.extCondition.clear();
        v.extPermanent = 0;
        v.extExpiries.clear();
        if (v.reveals)
        {
            v.range = r.S32();
            v.minRange = r.S32();
            v.threshold = r.S32();
            v.type = r.U8();
            v.relationships = r.U8();
            if (v.type > VIS_GROUND)
                r.ok = false;
            const int variant = r.U8(); // v4: 1 the low-power variant (the outpost); v5: 2 the carryall's airborne pair
            if (variant > 3)
                r.ok = false;
            if (variant == 3)
            {
                // SHR2: gated by an ExternalCondition (campaign vision_provider): no cells while no token is held
                v.extGated = true;
                v.extCondition = r.Str();
                v.altRange = 0;
                v.altActive = true;
            }
            else if (variant != 0)
                v.altRange = r.S32();
            v.airPair = variant == 2;
        }
        v.onDeath = r.U8() != 0;
        v.deathDuration = v.deathRadius = v.deathRelationships = 0;
        if (v.onDeath)
        {
            v.deathDuration = r.S32();
            v.deathRadius = r.S32();
            v.deathRelationships = r.U8();
        }
        v.onFire = r.U8() != 0; // RevealOnFire (v3)
        v.fireDuration = v.fireRadius = v.fireRelationships = 0;
        if (v.onFire)
        {
            v.fireDuration = r.S32();
            v.fireRadius = r.S32();
            v.fireRelationships = r.U8();
        }
        v.visibility = r.U8();
        v.visRelationships = v.visType = 0;
        if (v.visibility == HIDDEN_UNDER_FOG)
        {
            v.visRelationships = r.U8();
            v.visType = r.U8();
            if (v.visType > VIS_GROUND)
                r.ok = false;
        }
        else if (v.visibility == FROZEN_UNDER_FOG)
        {
            v.visRelationships = r.U8();
            const int n = r.U8();
            for (int k = 0; k < n; ++k)
            {
                const int x = r.S16(), y = r.S16();
                v.footprint.push_back(CPos::Make(x, y, 0));
            }
        }
        else if (v.visibility == 3) // HiddenUnderShroud
        {
            v.visRelationships = r.U8();
            v.visType = r.U8();
            if (v.visType > VIS_GROUND)
                r.ok = false;
        }
        else if (v.visibility != DEFAULT_VISIBLE)
            r.ok = false;
        v.addedTo = 0;
        v.rangeCached = false; // AffectsShroud.cachedRange starts at WDist.Zero
        v.cachedPos = WPos::Make(0, 0, 0);
        v.cachedLocation = CPos::Make(0, 0, 0);
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "shroud entry inconsistent");
        return false;
    }

    // FrozenUnderFog.Created: a FrozenActor per player, Visible (nothing is resolved yet), not valid.
    const size_t players = shroud_.size();
    frozen_.resize(actors_.size() * players);
    for (size_t i = 0; i < actors_.size(); ++i)
        for (size_t p = 0; p < players; ++p)
        {
            Frozen& f = frozen_[i * players + p];
            f.visible = true;
            f.removed = reveal_[i].visibility != FROZEN_UNDER_FOG;
            f.owner = -1;
            f.hp = -1;
            f.targetTypes = 0;
            f.center = actors_[i].pos;
        }

    return true; // the map actors' sources: LoadEconomy (their RevealsShroud@lowpower state needs the power)
}

// Shroud.ProjectedCellsInRange(map, pos, minRange, maxRange) -> cell indices inside Map.Bounds (the
// only cells AddSource counts). FindTilesInAnnulus(projected cell, minRange / 1024, r, true): the
// ring of an offset is ceil(sqrt(x^2 + y^2)) (MapGrid.TilesByDistance); the order is irrelevant here
// (the cells only feed counters).
void SimWorld::ProjectedCellsInRange(WPos pos, int minRange, int maxRange, std::vector<int>* out) const
{
    const int r = (maxRange + 1023 + 512) / 1024;
    const int minRing = minRange / 1024;
    const int64_t minLimit = int64_t(minRange) * minRange, maxLimit = int64_t(maxRange) * maxRange;
    const WPos projectedPos = Projected(pos);
    const CPos center = CellContaining(projectedPos);
    for (int j = -r; j <= r; ++j)
        for (int i = -r; i <= r; ++i)
        {
            const int d2 = i * i + j * j;
            int ring = int(ISqrt64(uint64_t(d2)));
            if (ring * ring < d2)
                ++ring;
            if (ring < minRing || ring > r)
                continue;
            const int x = center.X() + i, y = center.Y() + j;
            if (x < bounds_[0] || y < bounds_[1] || x >= bounds_[0] + bounds_[2] || y >= bounds_[1] + bounds_[3])
                continue;
            const int64_t dist = WPos::Diff(CenterOfCell(CPos::Make(x, y, 0)), projectedPos).HorizontalLengthSquared();
            if (dist <= maxLimit && (dist == 0 || dist > minLimit))
                out->push_back(y * mapW_ + x);
        }
}

// Plan P6: an actor created at runtime (economy.cpp CreateActor) gets its template's record (the
// FrozenUnderFog footprint moved to its location) and, per player, FrozenUnderFog.Created's
// FrozenActor (visible, not valid).
void SimWorld::ShroudActorCreated(Actor& a, int tmpl, CPos location)
{
    Reveal v = templateReveal_[size_t(tmpl)];
    for (size_t k = 0; k < v.footprint.size(); ++k)
        v.footprint[k] = CPos::Make(v.footprint[k].X() + location.X(), v.footprint[k].Y() + location.Y(), 0);
    reveal_.push_back(v);
    bool anyVisible = false;
    for (size_t p = 0; p < shroud_.size(); ++p)
    {
        Frozen f;
        f.visible = true; // FrozenActor's constructor: UpdateVisibility against the resolved shroud
        for (size_t k = 0; k < v.footprint.size() && v.visibility == FROZEN_UNDER_FOG; ++k)
            if (FogVisible(int(p), v.footprint[k]))
            {
                f.visible = false;
                anyVisible = true;
                break;
            }
        f.removed = v.visibility != FROZEN_UNDER_FOG;
        f.owner = -1;
        f.hp = -1;
        f.targetTypes = 0;
        f.center = a.pos;
        frozen_.push_back(f);
        if (!f.removed)
            FrozenPartitionAdd(int(p), a.index); // FrozenActorLayer.Add
    }
    // FrozenUnderFog.Created: a frame end task refreshes the state the players already see.
    if (anyVisible)
        QueueFrameTask(FT_FROZEN_REFRESH, a.index, 0);
}

// FrozenUnderFog.Created's frame end task: UpdateFrozenActor (FrozenActor.RefreshState) for every
// player that sees the actor.
void SimWorld::ShroudRefreshFrozen(const Actor& a)
{
    for (size_t p = 0; p < shroud_.size(); ++p)
    {
        Frozen& f = frozen_[size_t(a.index) * shroud_.size() + p];
        if (f.removed || f.visible)
            continue;
        const CombatInfo& c = CombatOf(a);
        f.owner = a.ownerIndex;
        f.targetTypes = c.targetTypes;
        f.positions = c.targetablePositions;
        if (f.positions.empty())
            f.positions.push_back(a.pos);
        f.hp = a.hp;
    }
}

// FrozenUnderFog.OnOwnerChanged: UpdateFrozenActor (RefreshState) of the old owner's frozen actor, whatever its
// visibility (the actor is out of the world here: ChangeOwnerSync, capture.cpp).
void SimWorld::ShroudOwnerChanged(const Actor& a, int oldOwner)
{
    if (reveal_[size_t(a.index)].visibility != FROZEN_UNDER_FOG)
        return;
    Frozen& f = frozen_[size_t(a.index) * shroud_.size() + size_t(oldOwner)];
    const CombatInfo& c = CombatOf(a);
    f.owner = a.ownerIndex;
    f.targetTypes = c.targetTypes;
    f.positions = c.targetablePositions;
    if (f.positions.empty())
        f.positions.push_back(a.pos);
    f.hp = a.hp;
}

void SimWorld::ShroudAddMapActors()
{
    // AffectsShroud.AddedToWorld (the map actors were added at their tick-0 positions;
    // called by LoadEconomy once the RevealsShroud@lowpower states are known).
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        Reveal& v = reveal_[i];
        if (!a.inWorld || !v.reveals)
            continue;
        v.cachedLocation = CellContaining(Projected(a.pos));
        v.cachedPos = a.pos;
        AddShroudSources(a);
    }
}

// AffectsShroud.AddedToWorld (RevealsShroud)
void SimWorld::ShroudAddedToWorld(Actor& a)
{
    Reveal& v = reveal_[size_t(a.index)];
    if (!v.reveals)
        return;
    v.cachedLocation = CellContaining(Projected(a.pos));
    v.cachedPos = a.pos;
    if (v.airPair)
        v.airState = a.cruising ? 2 : a.airborne ? 1 : 0; // CachedTraitDisabled of RevealsShroud@lifting_low / _high
    else if (v.extGated)
        v.altActive = v.extPermanent + int(v.extExpiries.size()) == 0;
    else if (v.altRange >= 0)
        v.altActive = ActorDisabled(a); // CachedTraitDisabled: "disabled" = lowpower || powerdown
    AddShroudSources(a);
}

// RevealsShroud.RemovedFromWorld; FrozenUnderFog.Disposing invalidates the owner's frozen actor.
void SimWorld::ShroudRemovedFromWorld(Actor& a)
{
    RemoveShroudSources(a);
    if (reveal_[size_t(a.index)].visibility == FROZEN_UNDER_FOG)
        frozen_[size_t(a.index) * shroud_.size() + size_t(a.ownerIndex)].owner = -1;
}

void SimWorld::RemoveShroudSources(Actor& a)
{
    Reveal& v = reveal_[size_t(a.index)];
    for (size_t p = 0; p < shroud_.size(); ++p)
        if (v.addedTo & (uint32_t(1) << p))
            for (size_t c = 0; c < v.cells.size(); ++c)
                shroud_[p].visibleCount[size_t(v.cells[c])]--;
    v.addedTo = 0;
}

// AffectsShroud.UpdateShroudCells: ProjectedCells(self), then per player RemoveSource + AddSource
// (RevealsShroud: only players the owner has a ValidRelationships relationship with).
void SimWorld::AddShroudSources(Actor& a)
{
    Reveal& v = reveal_[size_t(a.index)];
    RemoveShroudSources(a);
    v.cells.clear();
    const int range = RevealRangeNow(v); // the enabled RevealsShroud's Range
    if (range > v.minRange)
    {
        if (v.type == VIS_FOOTPRINT)
        {
            for (size_t c = 0; c < a.occupied.size(); ++c)
                ProjectedCellsInRange(CenterOfCell(a.occupied[c]), v.minRange, range, &v.cells);
            std::sort(v.cells.begin(), v.cells.end()); // the HashSet union
            v.cells.erase(std::unique(v.cells.begin(), v.cells.end()), v.cells.end());
        }
        else
        {
            // GroundPosition: minus DistanceAboveTerrain, i.e. z = 0 on the flat map.
            const WPos pos = v.type == VIS_GROUND ? WPos::Make(a.pos.x, a.pos.y, 0) : a.pos;
            ProjectedCellsInRange(pos, v.minRange, range, &v.cells);
        }
    }
    for (size_t p = 0; p < shroud_.size(); ++p)
    {
        if ((v.relationships & Relationship(a.ownerIndex, int(p))) == 0)
            continue;
        PlayerShroud& s = shroud_[p];
        for (size_t c = 0; c < v.cells.size(); ++c)
        {
            s.visibleCount[size_t(v.cells[c])]++;
            s.explored[size_t(v.cells[c])] = 1;
        }
        v.addedTo |= uint32_t(1) << p;
    }
}

// AffectsShroud.Tick of a RevealsShroud pair (!disabled / disabled): the cells change when the
// condition does (GrantConditionOnPowerState@LOWPOWER follows PowerManager's isLowPower). cachedRange
// starts at zero (AddedToWorld does not set it): the first Tick in the world recomputes the cells
// from the footprint of that moment (a unit that started moving in the activity pass reveals both cells).
void SimWorld::ShroudRevealTick(Actor& a)
{
    Reveal& v = reveal_[size_t(a.index)];
    if (!a.inWorld || !v.reveals)
        return;
    if (v.airPair)
    {
        // Two RevealsShroud (Range 2c512 RequiresCondition !airborne, 1c256 !cruising), both GroundPosition: one
        // source with the larger enabled range reveals the same cells (visibility is count > 0). Each trait's
        // Tick updates when its CachedTraitDisabled changes (or its cachedRange is still the initial zero).
        const int state = a.cruising ? 2 : a.airborne ? 1 : 0;
        if ((v.rangeCached || state == 2) && state == v.airState)
            return;
        v.rangeCached = true;
        v.airState = state;
        AddShroudSources(a);
        return;
    }
    if (v.extGated)
    {
        // ExternalCondition.Tick (before RevealsShroud in the trait order): tokens with Expires < WorldTick are revoked
        size_t expired = 0;
        while (expired < v.extExpiries.size() && v.extExpiries[expired] < worldTick_)
            ++expired;
        v.extExpiries.erase(v.extExpiries.begin(), v.extExpiries.begin() + long(expired));
    }
    const bool disabled = v.extGated ? v.extPermanent + int(v.extExpiries.size()) == 0
                                     : v.altRange >= 0 ? ActorDisabled(a) : v.altActive;
    if (v.rangeCached && disabled == v.altActive)
        return;
    v.rangeCached = true;
    v.altActive = disabled;
    AddShroudSources(a);
}

// ExternalCondition.GrantCondition(self, source, duration) of the condition gating the actor's RevealsShroud: a
// permanent token, or a timed one expiring at WorldTick + duration (kept in ascending order).
int SimWorld::GrantRevealCondition(int actor, const char* condition, int duration)
{
    Reveal& v = reveal_[size_t(actor)];
    if (!v.reveals || !v.extGated || v.extCondition != condition)
        return -1;
    if (duration > 0)
    {
        const int expires = worldTick_ + duration;
        std::vector<int>::iterator it = v.extExpiries.begin();
        while (it != v.extExpiries.end() && *it < expires)
            ++it;
        v.extExpiries.insert(it, expires);
    }
    else
        v.extPermanent++;
    return ++revealTokens_;
}

// AffectsShroud.CenterPositionChanged (Mobile.SetCenterPosition -> INotifyCenterPositionChanged).
void SimWorld::ShroudCenterPositionChanged(Actor& a)
{
    Reveal& v = reveal_[size_t(a.index)];
    if (!a.inWorld || !v.reveals)
        return;
    const CPos location = CellContaining(Projected(a.pos));
    const bool dirty = v.threshold > 0 &&
        WPos::Diff(a.pos, v.cachedPos).LengthSquared() > int64_t(v.threshold) * v.threshold;
    if (!dirty && v.cachedLocation.bits == location.bits)
        return;
    v.cachedLocation = location;
    v.cachedPos = a.pos;
    AddShroudSources(a);
}

// AffectsShroud.MovementTypeChanged(MovementType.None): recalculated at the final stop position.
void SimWorld::ShroudMovementStopped(Actor& a)
{
    Reveal& v = reveal_[size_t(a.index)];
    if (!a.inWorld || !v.reveals)
        return;
    v.cachedLocation = CellContaining(Projected(a.pos));
    v.cachedPos = a.pos;
    AddShroudSources(a);
}

// The player actors' ITicks (lower ActorIDs than every map actor, so they run after the activity
// pass and before the map actors' traits): Shroud.Tick resolves the cells, then FrozenActorLayer.Tick
// updates the frozen actors whose footprint changed (recomputing all of them gives the same result:
// UpdateVisibility only reads the resolved cells) and drops the dead ones that are not shown.
void SimWorld::ShroudTick()
{
    const size_t players = shroud_.size();
    for (size_t p = 0; p < players; ++p)
    {
        PlayerShroud& s = shroud_[p];
        s.changes.clear();
        for (int y = bounds_[1]; y < bounds_[1] + bounds_[3]; ++y)
            for (int x = bounds_[0]; x < bounds_[0] + bounds_[2]; ++x)
            {
                const size_t c = size_t(y) * mapW_ + x;
                // Shroud.UpdateCell (no generated shroud, no passive visibility)
                const uint8_t type = !s.explored[c] ? CELL_SHROUD : s.visibleCount[c] > 0 ? CELL_VISIBLE : CELL_FOG;
                if (type != s.resolved[c])
                {
                    s.resolved[c] = type;
                    s.changes.push_back(CPos::Make(x, y, 0));
                }
            }

        for (size_t i = 0; i < actors_.size(); ++i)
        {
            Frozen& f = frozen_[i * players + p];
            if (f.removed)
                continue;
            const Actor& a = actors_[i];
            // FrozenActor.UpdateVisibility
            const bool wasVisible = f.visible;
            f.visible = true;
            const std::vector<CPos>& fp = reveal_[i].footprint;
            for (size_t k = 0; k < fp.size(); ++k)
                if (FogVisible(int(p), fp[k])) // GetVisibility: the resolved fog state, Disabled or not
                {
                    f.visible = false;
                    break;
                }
            // FrozenUnderFog.OnVisibilityChanged: RefreshState when the actor becomes visible.
            if (f.visible != wasVisible && !f.visible)
            {
                const CombatInfo& c = CombatOf(a);
                f.owner = a.ownerIndex;
                f.targetTypes = c.targetTypes;
                f.positions = c.targetablePositions;
                if (f.positions.empty())
                    f.positions.push_back(a.pos);
                f.hp = a.hp;
            }
            // FrozenActorLayer.Tick: frozenActor.Actor == null once the actor is dead.
            if (!f.visible && (a.isDead || !a.inWorld))
            {
                f.removed = true;
                FrozenPartitionRemove(int(p), int(i));
            }
        }
    }
}

// RevealOnDeath.Killed: at the frame end, before the actor is disposed, a RevealShroudEffect at its
// position, while the owner's WinState is Undefined (the mission script's objectives; no script: always).
void SimWorld::ShroudActorKilled(const Actor& a)
{
    const Reveal& v = reveal_[size_t(a.index)];
    if (!v.onDeath)
        return;
    // RevealOnDeath.Killed: only while the owner's WinState is Undefined.
    if (script_ && script_->WinState(a.ownerIndex) != MissionScript::WIN_UNDEFINED)
        return;
    RevealEffect e;
    e.pos = a.pos;
    e.owner = a.ownerIndex;
    e.radius = v.deathRadius;
    e.relationships = v.deathRelationships;
    e.duration = v.deathDuration;
    e.ticks = 0;
    e.addedTo = 0;
    e.seq = ++effectSeq_; // World.Add order (the effect pass ticks in it)
    revealEffects_.push_back(e);
}

// RevealShroudEffect.Tick (delay 0): the cells are added on its first tick and removed after
// `duration` ticks (then the effect removes itself at the frame end).
// One per call (TickEffectPass: World.Add order); true when done (the pass drops it afterwards).
bool SimWorld::TickRevealEffect(size_t i)
{
    {
        RevealEffect& e = revealEffects_[i];
        if (e.ticks == 0 && e.radius != 0)
        {
            ProjectedCellsInRange(e.pos, 0, e.radius, &e.cells);
            for (size_t p = 0; p < shroud_.size(); ++p)
                if (e.relationships & Relationship(e.owner, int(p)))
                {
                    for (size_t c = 0; c < e.cells.size(); ++c)
                    {
                        shroud_[p].visibleCount[size_t(e.cells[c])]++;
                        shroud_[p].explored[size_t(e.cells[c])] = 1;
                    }
                    e.addedTo |= uint32_t(1) << p;
                }
        }
        const bool done = e.ticks == e.duration;
        if (done)
            for (size_t p = 0; p < shroud_.size(); ++p)
                if (e.addedTo & (uint32_t(1) << p))
                    for (size_t c = 0; c < e.cells.size(); ++c)
                        shroud_[p].visibleCount[size_t(e.cells[c])]--;
        e.ticks++;
        return done;
    }
}

int SimWorld::PlayerIndex(const char* name) const
{
    for (size_t p = 0; p < shroud_.size(); ++p)
        if (shroud_[p].name == name)
            return int(p);
    return -1;
}

bool SimWorld::InShroudBounds(CPos cell) const
{
    return cell.X() >= bounds_[0] && cell.Y() >= bounds_[1] && cell.X() < bounds_[0] + bounds_[2] && cell.Y() < bounds_[1] + bounds_[3];
}

// Shroud.GetVisibility(puv) & Visible: the resolved state, with Shroud.Disabled too (FrozenActor.UpdateVisibility).
bool SimWorld::FogVisible(int player, CPos cell) const
{
    if (shroud_[size_t(player)].fogOff) // Shroud.GetVisibility without fog: every cell of the map is Visible
        return InShroudBounds(cell);
    if (cell.X() < 0 || cell.Y() < 0 || cell.X() >= mapW_ || cell.Y() >= mapH_)
        return false;
    return shroud_[size_t(player)].resolved[size_t(cell.Y()) * mapW_ + cell.X()] == CELL_VISIBLE;
}

// Shroud.IsVisible(PPos): FogEnabled is false while Disabled (DevVisibility): every cell of the map bounds is visible.
bool SimWorld::IsVisible(int player, CPos cell) const
{
    if (NoFog(player)) // !FogEnabled: Disabled, or the fog option off
        return InShroudBounds(cell);
    return FogVisible(player, cell);
}

// Shroud.ExploreAll: every cell of Map.ProjectedCells (the bounds) explored; resolved at the next Shroud.Tick.
void SimWorld::ExploreAll(int player)
{
    PlayerShroud& s = shroud_[size_t(player)];
    for (int y = bounds_[1]; y < bounds_[1] + bounds_[3]; ++y)
        for (int x = bounds_[0]; x < bounds_[0] + bounds_[2]; ++x)
            s.explored[size_t(y) * mapW_ + x] = 1;
}

// Shroud.ResetExploration: explored = a source sees the cell now (resolved at the next Shroud.Tick).
void SimWorld::ResetExploration(int player)
{
    PlayerShroud& s = shroud_[size_t(player)];
    for (int y = bounds_[1]; y < bounds_[1] + bounds_[3]; ++y)
        for (int x = bounds_[0]; x < bounds_[0] + bounds_[2]; ++x)
            s.explored[size_t(y) * mapW_ + x] = s.visibleCount[size_t(y) * mapW_ + x] > 0 ? 1 : 0;
}

bool SimWorld::IsExplored(int player, CPos cell) const
{
    if (shroud_[size_t(player)].disabled) // Shroud.IsExplored: Disabled -> map.Contains(puv)
        return InShroudBounds(cell);
    if (cell.X() < 0 || cell.Y() < 0 || cell.X() >= mapW_ || cell.Y() >= mapH_)
        return false;
    return shroud_[size_t(player)].resolved[size_t(cell.Y()) * mapW_ + cell.X()] != CELL_SHROUD;
}

// HiddenUnderFog.IsVisibleInner with fog enabled.
bool SimWorld::HiddenUnderFogVisible(const Actor& a, int player) const
{
    const Reveal& v = reveal_[size_t(a.index)];
    // !Shroud.FogEnabled (Disabled): HiddenUnderShroud.IsVisibleInner, IsVisible / IsExplored both read "in the bounds"
    const bool fog = !NoFog(player);
    if (v.visType == VIS_FOOTPRINT)
    {
        for (size_t c = 0; c < a.occupied.size(); ++c)
            if (fog ? IsVisible(player, a.occupied[c]) : IsExplored(player, a.occupied[c]))
                return true;
        return false;
    }
    const WPos pos = v.visType == VIS_GROUND ? WPos::Make(a.pos.x, a.pos.y, 0) : a.pos;
    const CPos c = CellContaining(Projected(pos));
    return fog ? IsVisible(player, c) : IsExplored(player, c);
}

bool SimWorld::CanBeViewedByPlayer(const Actor& a, int player) const
{
    if (a.info >= 0 && CombatOf(a).cloak && !CloakVisible(a, player))
        return false; // the IVisibilityModifiers first (Cloak)
    const Reveal& v = reveal_[size_t(a.index)];
    if (v.visibility == DEFAULT_VISIBLE)
        return true;
    if (v.visRelationships & Relationship(a.ownerIndex, player))
        return true;
    if (v.visibility == HIDDEN_UNDER_FOG)
        return HiddenUnderFogVisible(a, player);
    if (v.visibility == 3)
    {
        // HiddenUnderShroud.IsVisibleInner (plan P6: the spice bloom): explored instead of visible.
        // Its Footprint is the Immobile's cell, which the native ActorMap leaves out (economy.cpp).
        if (v.visType == VIS_FOOTPRINT)
        {
            if (a.occupied.empty())
                return IsExplored(player, a.cell);
            for (size_t c = 0; c < a.occupied.size(); ++c)
                if (IsExplored(player, a.occupied[c]))
                    return true;
            return false;
        }
        const WPos pos = v.visType == VIS_GROUND ? WPos::Make(a.pos.x, a.pos.y, 0) : a.pos;
        return IsExplored(player, CellContaining(Projected(pos)));
    }
    if (NoFog(player))
    {
        // FrozenUnderFog.IsVisibleInner with !FogEnabled: Shroud.AnyExplored(footprint)
        for (size_t k = 0; k < v.footprint.size(); ++k)
            if (IsExplored(player, v.footprint[k]))
                return true;
        return false;
    }
    // FrozenUnderFog: frozenStates[byPlayer].IsVisible == !FrozenActor.Visible
    return !frozen_[size_t(a.index) * shroud_.size() + size_t(player)].visible;
}

const SimWorld::Frozen* SimWorld::FrozenOf(int player, int actor) const
{
    const Frozen& f = frozen_[size_t(actor) * shroud_.size() + size_t(player)];
    return f.removed ? NULL : &f;
}

bool SimWorld::FrozenState(int player, const Actor& a, bool* visible, bool* valid, int* hp, int* owner) const
{
    const Frozen* f = FrozenOf(player, a.index);
    if (!f)
        return false;
    *visible = f->visible;
    *valid = f->owner >= 0;
    *hp = f->owner >= 0 ? f->hp : -1;
    if (owner)
        *owner = f->owner;
    return true;
}

SimTarget SimWorld::RecalculateTarget(const SimTarget& t, int viewer, bool* targetIsHiddenActor) const
{
    *targetIsHiddenActor = false;
    // (no actor is ever replaced: no Transforms in the supported rules)
    if (t.type == SimTarget::FROZEN)
    {
        const Frozen& f = frozen_[size_t(t.actor) * shroud_.size() + size_t(t.viewer)];
        const Actor& a = actors_[size_t(t.actor)];
        const bool alive = !a.isDead; // FrozenActor.Actor: null once the actor is dead
        // Bot-controlled units aren't yet capable of understanding visibility changes (C#)
        if (shroud_[size_t(viewer)].isBot)
            return alive ? ActorTarget(t.actor) : SimTarget::Invalid();
        if (!f.visible || f.owner < 0)
            return alive && CanBeViewedByPlayer(a, viewer) ? ActorTarget(t.actor) : SimTarget::Invalid();
        return t;
    }
    if (shroud_[size_t(viewer)].isBot)
        return t;
    if (t.type == SimTarget::ACTOR && TargetValid(t) && !CanBeViewedByPlayer(actors_[size_t(t.actor)], viewer))
    {
        if (FrozenOf(viewer, t.actor))
            return SimTarget::FromFrozen(t.actor, viewer);
        *targetIsHiddenActor = true;
    }
    return t;
}

// OpenRA.WorldHarness's lines: per player "S <name> <visible> <explored> <FNV-1a of the visible
// cell indices>" over Map.Bounds, row-major; then per player, per frozen actor in ID order
// "F <name> <id> <Visible> <IsValid> <HP or -1>".
void SimWorld::WriteShroudTrace(FILE* f) const
{
    for (size_t p = 0; p < shroud_.size(); ++p)
    {
        int visible = 0, explored = 0;
        uint32_t hash = 2166136261u;
        for (int y = bounds_[1]; y < bounds_[1] + bounds_[3]; ++y)
            for (int x = bounds_[0]; x < bounds_[0] + bounds_[2]; ++x)
            {
                const CPos c = CPos::Make(x, y, 0);
                if (IsExplored(int(p), c))
                    ++explored;
                if (IsVisible(int(p), c))
                {
                    ++visible;
                    hash = (hash ^ uint32_t(y * mapW_ + x)) * 16777619u;
                }
            }
        fprintf(f, "S %s %d %d %lu\n", shroud_[p].name.c_str(), visible, explored, (unsigned long)hash);
#ifndef WARPUP
        // Debug aid (as the harness's WORLDHARNESS_CELLS): "V <player> u,v ..." (not compared).
        if (getenv("WORLDHARNESS_CELLS"))
        {
            fprintf(f, "V %s", shroud_[p].name.c_str());
            for (int y = bounds_[1]; y < bounds_[1] + bounds_[3]; ++y)
                for (int x = bounds_[0]; x < bounds_[0] + bounds_[2]; ++x)
                    if (IsVisible(int(p), CPos::Make(x, y, 0)))
                        fprintf(f, " %d,%d", x, y);
            fprintf(f, "\n");
        }
#endif
    }
    for (size_t p = 0; p < shroud_.size(); ++p)
        for (size_t i = 0; i < actors_.size(); ++i)
        {
            bool visible, valid;
            int hp;
            if (FrozenState(int(p), actors_[i], &visible, &valid, &hp))
                fprintf(f, "F %s %lu %d %d %d\n", shroud_[p].name.c_str(), (unsigned long)actors_[i].id, visible ? 1 : 0,
                        valid ? 1 : 0, hp);
        }
}

int SimWorld::SightRange(const Actor& a) const
{
    const Reveal& v = reveal_[size_t(a.index)];
    return v.reveals ? RevealRangeNow(v) : 2048;
}

// RevealsShroud.Range of the enabled trait (AffectsShroud.Range: zero while CachedTraitDisabled).
int SimWorld::RevealRangeNow(const Reveal& v)
{
    if (v.airPair)
        return v.airState == 0 ? v.range : v.airState == 1 ? v.altRange : 0;
    return v.altActive ? v.altRange : v.range;
}

} // namespace openra_port
