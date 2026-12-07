// engine/spatial.cpp -- the order in which OpenRA's spatial queries visit actors.
//   OpenRA.Mods.Common/Traits/World/ActorMap.cs (position bins: AddPosition / RemovePosition /
//   UpdatePosition, Tick, ActorsInBox), OpenRA.Game/WorldUtils.cs (FindActorsInCircle),
//   OpenRA.Game/Primitives/SpatiallyPartitioned.cs + OpenRA.Game/Traits/Player/FrozenActorLayer.cs
//   (frozen actors per player: Add / Remove, FrozenActorsInCircle).
//
// ActorMap: every actor that occupies space sits in one bin (BinSize 10 cells) by the CenterPosition it
// had at the ActorMap's last Tick (the world actor's first ITick). Position changes are collected in
// two sets during the tick (World.AddToMaps / UpdateMaps / RemoveFromMaps) and applied there: removals
// first (List.RemoveAll in every bin), then the additions in the order they were first made (the
// HashSet is cleared every tick, so its enumeration order is its insertion order). Stale entries are
// kept as OpenRA keeps them (ActorsInBox skips actors not in the world).
//
// Frozen actors: one SpatiallyPartitioned<FrozenActor> per player whose bins are Dictionaries; a .NET
// Dictionary enumerates its entry array, and Remove frees a slot that the next Add reuses (last freed
// first). InBox yields an item once, at the first bin (row-major) where it intersects the box.
#include "simworld.h"

#include "../script/mission.h"

namespace openra_port {

static const int kBinSize = 10; // ActorMapInfo.BinSize, FrozenActorLayerInfo.BinSize (d2k: defaults)

static int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Exts.IntegerDivisionRoundingAwayFromZero
static int DivAway(int a, int b)
{
    const int q = a / b;
    if (a % b == 0)
        return q;
    return ((a < 0) == (b < 0)) ? q + 1 : q - 1;
}

void SimWorld::InitSpatial()
{
    binCols_ = mapW_ / kBinSize + 1; // ActorMap: CellCoordToBinIndex(MapSize) + 1
    binRows_ = mapH_ / kBinSize + 1;
    posBins_.assign(size_t(binCols_ * binRows_), std::vector<int>());
    binAdd_.clear();
    binAddFlag_.clear();
    binRemoveFlag_.clear();
    binRemoveAny_ = false;

    fbCols_ = DivAway(mapW_, kBinSize); // SpatiallyPartitioned(width, height, binSize)
    fbRows_ = DivAway(mapH_, kBinSize);
    frozenBins_.assign(shroud_.size(), std::vector<FrozenBin>(size_t(fbCols_ * fbRows_)));
}

void SimWorld::GrowSpatialFlags(int index)
{
    if (binAddFlag_.size() <= size_t(index))
    {
        binAddFlag_.resize(size_t(index) + 1, 0);
        binRemoveFlag_.resize(size_t(index) + 1, 0);
    }
}

// ActorMap.AddPosition
void SimWorld::MapsAddPosition(int index)
{
    GrowSpatialFlags(index);
    if (binAddFlag_[size_t(index)])
        return;
    binAddFlag_[size_t(index)] = 1;
    binAdd_.push_back(index);
}

// ActorMap.RemovePosition
void SimWorld::MapsRemovePosition(int index)
{
    GrowSpatialFlags(index);
    binRemoveFlag_[size_t(index)] = 1;
    binRemoveAny_ = true;
}

// World.UpdateMaps -> ActorMap.UpdatePosition (only while the actor is in the world)
void SimWorld::MapsUpdatePosition(const Actor& a)
{
    if (!a.inWorld)
        return;
    MapsRemovePosition(a.index);
    MapsAddPosition(a.index);
}

// ActorMap.ITick.Tick, the position half (cell triggers: script/mission.cpp).
void SimWorld::ActorMapTick()
{
    if (binRemoveAny_)
    {
        for (size_t b = 0; b < posBins_.size(); ++b)
        {
            std::vector<int>& bin = posBins_[b];
            size_t o = 0;
            for (size_t i = 0; i < bin.size(); ++i)
                if (!binRemoveFlag_[size_t(bin[i])])
                    bin[o++] = bin[i];
            if (o != bin.size()) // removed > 0: the bin's proximity triggers are dirty
                ProximityDirtyBin(int(b) / binCols_, int(b) % binCols_);
            bin.resize(o);
        }
        for (size_t i = 0; i < binRemoveFlag_.size(); ++i)
            binRemoveFlag_[i] = 0;
        binRemoveAny_ = false;
    }

    for (size_t i = 0; i < binAdd_.size(); ++i)
    {
        const Actor& a = actors_[size_t(binAdd_[i])];
        const int col = Clamp(a.pos.x / 1024 / kBinSize, 0, binCols_ - 1);
        const int row = Clamp(a.pos.y / 1024 / kBinSize, 0, binRows_ - 1);
        posBins_[size_t(row * binCols_ + col)].push_back(a.index);
        binAddFlag_[size_t(a.index)] = 0;
        ProximityDirtyBin(row, col);
    }
    binAdd_.clear();

    // the cell triggers, then the proximity triggers, in id order
    CellTriggerTick();
    ProximityTick();
}

// ActorMap.AddCellTrigger: the footprint's cells in the map get the trigger in cellTriggerInfluence; dirty
// (it notifies the actors already inside). Ids come from the counter the proximity triggers share.
int SimWorld::AddCellTrigger(const std::vector<CPos>& cells, int entryRef, int exitRef)
{
    CellTrigger t;
    t.footprint = cells;
    t.dirty = true;
    t.influencing = true;
    t.entryRef = entryRef;
    t.exitRef = exitRef;
    t.id = nextTriggerId_++;
    cellTriggers_.push_back(t);
    map_.TrackTouched();
    return t.id;
}

// ActorMap.RemoveCellTrigger: out of cellTriggerInfluence only (the dictionary keeps it: it never gets dirty again).
void SimWorld::RemoveCellTrigger(int id)
{
    for (size_t i = 0; i < cellTriggers_.size(); ++i)
        if (cellTriggers_[i].id == id)
            cellTriggers_[i].influencing = false;
}

// ActorMap.AddInfluence / RemoveInfluence: Dirty for the triggers of every touched cell (in the map).
void SimWorld::CellTriggersDirty()
{
    std::vector<uint32_t>& touched = map_.Touched();
    for (size_t k = 0; k < touched.size(); ++k)
    {
        CPos c;
        c.bits = int32_t(touched[k]);
        if (!InMap(c))
            continue;
        for (size_t i = 0; i < cellTriggers_.size(); ++i)
        {
            CellTrigger& t = cellTriggers_[i];
            if (!t.influencing)
                continue;
            for (size_t f = 0; f < t.footprint.size(); ++f)
                if (t.footprint[f].bits == c.bits)
                    t.dirty = true;
        }
    }
    touched.clear();
}

// CellTrigger.Tick: currentActors = Footprint.SelectMany(ActorMap.GetActorsAt) (HashSet, insertion order; each
// cell's influence list newest first, disposed actors skipped), then onActorEntered for the new ones.
void SimWorld::CellTriggerTick()
{
    for (size_t i = 0; i < cellTriggers_.size(); ++i)
    {
        CellTriggersDirty();
        if (!cellTriggers_[i].dirty)
            continue;
        const std::vector<int> old = cellTriggers_[i].current;
        std::vector<int> now;
        std::vector<uint32_t> ids;
        std::vector<int> subs;
        for (size_t f = 0; f < cellTriggers_[i].footprint.size(); ++f)
        {
            map_.GetInfluenceAt(cellTriggers_[i].footprint[f], &ids, &subs);
            for (size_t k = 0; k < ids.size(); ++k)
            {
                const int a = int(ids[k]) - 1;
                if (Disposed(actors_[size_t(a)]))
                    continue;
                bool dup = false;
                for (size_t j = 0; j < now.size() && !dup; ++j)
                    dup = now[j] == a;
                if (!dup)
                    now.push_back(a);
            }
        }
        cellTriggers_[i].current = now;
        const int entryRef = cellTriggers_[i].entryRef, exitRef = cellTriggers_[i].exitRef, id = cellTriggers_[i].id;
        if (entryRef != -2 && script_)
            for (size_t k = 0; k < now.size(); ++k)
            {
                bool was = false;
                for (size_t j = 0; j < old.size() && !was; ++j)
                    was = old[j] == now[k];
                if (!was)
                    script_->ProximityCallback(entryRef, now[k], id);
            }
        if (exitRef != -2 && script_)
            for (size_t k = 0; k < old.size(); ++k) // onActorExited: the old actors (insertion order) no longer inside
            {
                bool still = false;
                for (size_t j = 0; j < now.size() && !still; ++j)
                    still = now[j] == old[k];
                if (!still)
                    script_->ProximityCallback(exitRef, old[k], id);
            }
        CellTriggersDirty(); // callbacks that changed influence dirty the triggers at once ...
        cellTriggers_[i].dirty = false; // ... but this one ends clean (Dirty = false after its callbacks)
    }
}

// ActorMap.AddProximityTrigger (vRange 0): registered in BinsInBox(pos - range, pos + range); dirty.
int SimWorld::AddProximityTrigger(WPos pos, int range, int entryRef, int exitRef)
{
    ProximityTrigger t;
    t.pos = pos;
    t.range = range;
    t.minCol = Clamp((pos.x - range) / 1024 / kBinSize, 0, binCols_ - 1);
    t.maxCol = Clamp((pos.x + range) / 1024 / kBinSize, 0, binCols_ - 1);
    t.minRow = Clamp((pos.y - range) / 1024 / kBinSize, 0, binRows_ - 1);
    t.maxRow = Clamp((pos.y + range) / 1024 / kBinSize, 0, binRows_ - 1);
    t.inBins = true;
    t.dirty = true;
    t.entryRef = entryRef;
    t.exitRef = exitRef;
    t.id = nextTriggerId_++;
    proxTriggers_.push_back(t);
    return t.id;
}

// ActorMap.RemoveProximityTrigger: out of the bins (the dictionary keeps it), then Dispose: the exit
// callback for every actor inside.
void SimWorld::RemoveProximityTrigger(int id)
{
    size_t k = 0;
    while (k < proxTriggers_.size() && proxTriggers_[k].id != id)
        ++k;
    if (k == proxTriggers_.size())
        return;
    proxTriggers_[k].inBins = false;
    const std::vector<int> inside = proxTriggers_[k].current; // copy: callbacks may change triggers
    const int exitRef = proxTriggers_[k].exitRef;
    if (exitRef != -2 && script_)
        for (size_t i = 0; i < inside.size(); ++i)
            script_->ProximityCallback(exitRef, inside[i], id);
}

void SimWorld::ProximityDirtyBin(int row, int col)
{
    for (size_t i = 0; i < proxTriggers_.size(); ++i)
    {
        ProximityTrigger& t = proxTriggers_[i];
        if (t.inBins && row >= t.minRow && row <= t.maxRow && col >= t.minCol && col <= t.maxCol)
            t.dirty = true;
    }
}

// ProximityTrigger.Tick: the actors whose CenterPosition is strictly within range (ActorsInBox order),
// then onActorEntered for the new ones, onActorExited for the ones gone.
void SimWorld::ProximityTick()
{
    for (size_t i = 0; i < proxTriggers_.size(); ++i)
    {
        if (!proxTriggers_[i].dirty)
            continue;
        const WPos pos = proxTriggers_[i].pos;
        const int range = proxTriggers_[i].range;
        const std::vector<int> old = proxTriggers_[i].current;
        std::vector<int> box, now;
        ActorsInBox(WPos::Make(pos.x - range, pos.y - range, pos.z), WPos::Make(pos.x + range, pos.y + range, pos.z), &box);
        for (size_t k = 0; k < box.size(); ++k)
        {
            const Actor& a = actors_[size_t(box[k])];
            if (WPos::Diff(a.pos, pos).HorizontalLengthSquared() >= int64_t(range) * range)
                continue;
            bool dup = false;
            for (size_t j = 0; j < now.size() && !dup; ++j)
                dup = now[j] == box[k];
            if (!dup)
                now.push_back(box[k]);
        }
        proxTriggers_[i].current = now;
        const int entryRef = proxTriggers_[i].entryRef, exitRef = proxTriggers_[i].exitRef;
        if (entryRef != -2 && script_)
            for (size_t k = 0; k < now.size(); ++k)
            {
                bool was = false;
                for (size_t j = 0; j < old.size() && !was; ++j)
                    was = old[j] == now[k];
                if (!was)
                    script_->ProximityCallback(entryRef, now[k], proxTriggers_[i].id);
            }
        if (exitRef != -2 && script_)
            for (size_t k = 0; k < old.size(); ++k)
            {
                bool still = false;
                for (size_t j = 0; j < now.size() && !still; ++j)
                    still = now[j] == old[k];
                if (!still)
                    script_->ProximityCallback(exitRef, old[k], proxTriggers_[i].id);
            }
        proxTriggers_[i].dirty = false;
    }
}

// ActorMap.ActorsInBox(a, b)
void SimWorld::ActorsInBox(WPos a, WPos b, std::vector<int>* out) const
{
    const int left = a.x < b.x ? a.x : b.x, right = a.x < b.x ? b.x : a.x;
    const int top = a.y < b.y ? a.y : b.y, bottom = a.y < b.y ? b.y : a.y;
    const int minCol = Clamp(left / 1024 / kBinSize, 0, binCols_ - 1);
    const int minRow = Clamp(top / 1024 / kBinSize, 0, binRows_ - 1);
    const int maxCol = Clamp(right / 1024 / kBinSize, 0, binCols_ - 1);
    const int maxRow = Clamp(bottom / 1024 / kBinSize, 0, binRows_ - 1);
    for (int row = minRow; row <= maxRow; ++row)
        for (int col = minCol; col <= maxCol; ++col)
        {
            const std::vector<int>& bin = posBins_[size_t(row * binCols_ + col)];
            for (size_t i = 0; i < bin.size(); ++i)
            {
                const Actor& t = actors_[size_t(bin[i])];
                if (!t.inWorld)
                    continue;
                if (left <= t.pos.x && t.pos.x <= right && top <= t.pos.y && t.pos.y <= bottom)
                    out->push_back(t.index);
            }
        }
}

// WorldUtils.FindActorsInCircle(world, origin, r): ActorsInBox, then the 2D distance.
void SimWorld::FindActorsInCircle(WPos origin, int r, std::vector<int>* out) const
{
    out->clear();
    std::vector<int> box;
    ActorsInBox(WPos::Make(origin.x - r, origin.y - r, origin.z), WPos::Make(origin.x + r, origin.y + r, origin.z), &box);
    const int64_t r2 = int64_t(r) * r;
    for (size_t i = 0; i < box.size(); ++i)
        if (WPos::Diff(actors_[size_t(box[i])].pos, origin).HorizontalLengthSquared() <= r2)
            out->push_back(box[i]);
}

// FrozenActorLayer.FootprintBounds (its else-if kept)
void SimWorld::FrozenBounds(int actor, int* l, int* t, int* r, int* b) const
{
    const std::vector<CPos>& fp = reveal_[size_t(actor)].footprint;
    int minU = fp[0].X(), maxU = minU, minV = fp[0].Y(), maxV = minV;
    for (size_t k = 0; k < fp.size(); ++k)
    {
        if (minU > fp[k].X())
            minU = fp[k].X();
        else if (maxU < fp[k].X())
            maxU = fp[k].X();
        if (minV > fp[k].Y())
            minV = fp[k].Y();
        else if (maxV < fp[k].Y())
            maxV = fp[k].Y();
    }
    *l = minU; *t = minV; *r = maxU + 1; *b = maxV + 1;
}

// SpatiallyPartitioned.BoundsToBinRowsAndCols
void SimWorld::FrozenBinRange(int l, int t, int r, int b, int* minRow, int* maxRow, int* minCol, int* maxCol) const
{
    const int top = t < b ? t : b, bottom = t < b ? b : t;
    const int left = l < r ? l : r, right = l < r ? r : l;
    *minRow = top / kBinSize > 0 ? top / kBinSize : 0;
    *minCol = left / kBinSize > 0 ? left / kBinSize : 0;
    *maxRow = DivAway(bottom, kBinSize) < fbRows_ ? DivAway(bottom, kBinSize) : fbRows_;
    *maxCol = DivAway(right, kBinSize) < fbCols_ ? DivAway(right, kBinSize) : fbCols_;
}

// FrozenActorLayer.Add -> SpatiallyPartitioned.Add (Dictionary.Add in every bin of the bounds)
void SimWorld::FrozenPartitionAdd(int player, int actor)
{
    int l, t, r, b, minRow, maxRow, minCol, maxCol;
    FrozenBounds(actor, &l, &t, &r, &b);
    FrozenBinRange(l, t, r, b, &minRow, &maxRow, &minCol, &maxCol);
    for (int row = minRow; row < maxRow; ++row)
        for (int col = minCol; col < maxCol; ++col)
        {
            FrozenBin& bin = frozenBins_[size_t(player)][size_t(row * fbCols_ + col)];
            if (!bin.freeList.empty())
            {
                bin.slots[size_t(bin.freeList.back())] = actor;
                bin.freeList.pop_back();
            }
            else
                bin.slots.push_back(actor);
        }
}

// FrozenActorLayer.Remove -> SpatiallyPartitioned.Remove
void SimWorld::FrozenPartitionRemove(int player, int actor)
{
    int l, t, r, b, minRow, maxRow, minCol, maxCol;
    FrozenBounds(actor, &l, &t, &r, &b);
    FrozenBinRange(l, t, r, b, &minRow, &maxRow, &minCol, &maxCol);
    for (int row = minRow; row < maxRow; ++row)
        for (int col = minCol; col < maxCol; ++col)
        {
            FrozenBin& bin = frozenBins_[size_t(player)][size_t(row * fbCols_ + col)];
            for (size_t i = 0; i < bin.slots.size(); ++i)
                if (bin.slots[i] == actor)
                {
                    bin.slots[i] = -1;
                    bin.freeList.push_back(int(i));
                    break;
                }
        }
}

// FrozenActorLayer.FrozenActorsInCircle(world, origin, r) (onlyVisible): SpatiallyPartitioned.InBox
// over the cell box, then IsValid, Visible and the 2D distance.
void SimWorld::FrozenActorsInCircle(int player, WPos origin, int r, std::vector<int>* out) const
{
    out->clear();
    const CPos center = CellContaining(origin);
    const int cellRange = (r + 1023) / 1024;
    const int bl = center.X() - cellRange, bt = center.Y() - cellRange;
    const int br = center.X() + cellRange, bb = center.Y() + cellRange; // Rectangle.FromLTRB
    int minRow, maxRow, minCol, maxCol;
    FrozenBinRange(bl, bt, br, bb, &minRow, &maxRow, &minCol, &maxCol);
    const int64_t r2 = int64_t(r) * r;
    std::vector<int> seen;
    for (int row = minRow; row < maxRow; ++row)
        for (int col = minCol; col < maxCol; ++col)
        {
            const FrozenBin& bin = frozenBins_[size_t(player)][size_t(row * fbCols_ + col)];
            const int cl = col * kBinSize, ct = row * kBinSize, cr = cl + kBinSize, cb = ct + kBinSize;
            for (size_t i = 0; i < bin.slots.size(); ++i)
            {
                const int actor = bin.slots[i];
                if (actor < 0)
                    continue;
                int l, t, rr, b;
                FrozenBounds(actor, &l, &t, &rr, &b);
                if (!(l < br && rr > bl && t < bb && b > bt)) // bounds.IntersectsWith(box)
                    continue;
                if (!(l >= cl && t >= ct && rr <= cr && b <= cb)) // !binBounds.Contains(bounds): the set
                {
                    bool dup = false;
                    for (size_t k = 0; k < seen.size() && !dup; ++k)
                        dup = seen[k] == actor;
                    if (dup)
                        continue;
                    seen.push_back(actor);
                }
                const Frozen& f = frozen_[size_t(actor) * shroud_.size() + size_t(player)];
                if (f.owner < 0 || !f.visible || WPos::Diff(f.center, origin).HorizontalLengthSquared() > r2)
                    continue;
                out->push_back(actor);
            }
        }
}

} // namespace openra_port
