// engine/actormap.cpp -- see actormap.h. Functions cite their C# source.
#include "actormap.h"

namespace openra_port {

uint32_t ActorMap::Add(const Actor& a)
{
    Actor copy = a;
    copy.id = uint32_t(actors_.size()) + 1;
    actors_.push_back(copy);
    return copy.id;
}

void ActorMap::AddInfluence(uint32_t id, CPos cell, int subCell)
{
    Entry e = { cell.bits, id, subCell };
    influence_.push_back(e);
    if (track_)
        touched_.push_back(uint32_t(cell.bits));
}

void ActorMap::RemoveInfluence(uint32_t id, CPos cell)
{
    for (size_t i = influence_.size(); i-- > 0;)
        if (influence_[i].id == id && influence_[i].cellBits == cell.bits)
            influence_.erase(influence_.begin() + i);
    if (track_)
        touched_.push_back(uint32_t(cell.bits));
}

void ActorMap::GetInfluenceAt(CPos cell, std::vector<uint32_t>* ids, std::vector<int>* subCells) const
{
    ids->clear();
    subCells->clear();
    for (size_t i = influence_.size(); i-- > 0;)
        if (influence_[i].cellBits == cell.bits)
        {
            ids->push_back(influence_[i].id);
            subCells->push_back(influence_[i].subCell);
        }
}

void ActorMap::GetActorsAt(CPos cell, std::vector<uint32_t>* out) const
{
    out->clear();
    for (size_t i = 0; i < influence_.size(); ++i)
        if (influence_[i].cellBits == cell.bits)
            out->push_back(influence_[i].id);
}

// ActorMap.FreeSubCell(cell, SubCell.Any, true) != Invalid: an empty cell is free; otherwise some
// sub-cell 1..count-1 that no occupant holds (a FullCell occupant holds them all).
bool ActorMap::HasFreeSubCell(CPos cell, int subCellCount) const
{
    for (int sub = 1; sub < subCellCount; ++sub)
    {
        bool taken = false;
        for (size_t i = 0; i < influence_.size() && !taken; ++i)
            taken = influence_[i].cellBits == cell.bits && (influence_[i].subCell == sub || influence_[i].subCell == 0);
        if (!taken)
            return true;
    }
    for (size_t i = 0; i < influence_.size(); ++i)
        if (influence_[i].cellBits == cell.bits)
            return false;
    return true; // no influence node: map.Grid.DefaultSubCell
}

static bool IsMovable(const Actor& a) { return a.kind == MOBILE_MOVING || a.kind == MOBILE_STATIONARY; }

// Locomotor.UpdateCellBlocking (no temporary blockers).
CellCache UpdateCellBlocking(const World& w, const ActorMap& map, CPos cell, bool sharesCell, int subCellCount)
{
    uint8_t cellFlag = CELLFLAG_FREE;
    uint64_t cellImmovable = 0;
    uint64_t cellCrushable = w.allPlayersMask;

    if (sharesCell && map.HasFreeSubCell(cell, subCellCount))
    {
        CellCache free = { cellImmovable, cellFlag, cellCrushable };
        return free;
    }

    std::vector<uint32_t> ids;
    map.GetActorsAt(cell, &ids);
    for (size_t i = 0; i < ids.size(); ++i)
    {
        const Actor& a = map.Get(ids[i]);
        uint64_t actorImmovable = w.allPlayersMask;
        uint64_t actorCrushable = 0; // NoPlayersMask

        const bool isMovable = IsMovable(a);
        const bool isMoving = a.kind == MOBILE_MOVING;

        if (map.IsTransit(ids[i], cell))
            cellFlag |= CELLFLAG_TRANSIT_ONLY;

        if (a.hasCrushable)
        {
            cellFlag |= CELLFLAG_CRUSHABLE;
            if (a.crushClasses == 0)
                actorCrushable |= a.crushableMask;
            else if ((a.crushClasses & w.crushes) != 0) // Crushable.CrushableBy(self, Info.Crushes)
                actorCrushable |= a.crushedByFriendlies ? w.allPlayersMask : w.allPlayersMask & ~w.players[a.owner].allied;
        }

        cellFlag |= isMoving ? CELLFLAG_MOVING : CELLFLAG_STATIONARY;

        if (isMovable)
        {
            cellFlag |= CELLFLAG_MOVABLE;
            actorImmovable &= ~w.players[a.owner].allied;
        }

        cellCrushable &= actorCrushable;
        cellImmovable |= actorImmovable;
    }

    CellCache c = { cellImmovable, cellFlag, cellCrushable };
    return c;
}

// PlayerRelationship.Ally test of Player.RelationshipWith (no spectators / non-combatants here).
static bool IsAlly(const World& w, int a, int b)
{
    return a == b || (w.players[a].allied & w.players[b].mask) != 0;
}

// Locomotor.IsBlockedBy
bool IsBlockedByActor(const World& w, const Actor& mover, const Actor& other, uint32_t ignoreActor,
                        BlockedByActor check, uint8_t cellFlag, const ActorMap* map, CPos cell)
{
    if (other.id == ignoreActor)
        return false;

    const bool otherIsMovable = IsMovable(other);
    const bool otherIsMoving = otherIsMovable && other.kind == MOBILE_MOVING;

    if (check <= BLOCK_IMMOVABLE && (cellFlag & CELLFLAG_MOVABLE) && otherIsMovable && IsAlly(w, mover.owner, other.owner))
        return false;

    if (check <= BLOCK_STATIONARY && (cellFlag & CELLFLAG_MOVING) && otherIsMoving)
        return false;

    // Transit only tiles should not block movement
    if ((cellFlag & CELLFLAG_TRANSIT_ONLY) && map != 0 && map->IsTransit(other.id, cell))
        return false;

    if (!(cellFlag & CELLFLAG_CRUSHABLE) || w.locomotorCrushesEmpty)
        return true;

    if (other.hasCrushable && other.crushClasses != 0) // Crushable.CrushableInner
        return !((other.crushClasses & w.crushes) != 0 && (other.crushedByFriendlies || !IsAlly(w, mover.owner, other.owner)));
    if (other.hasCrushable && other.crushableResult)
        return false;

    return true;
}

bool IsBlockedForEntry(const World& w, const ActorMap& map, const CellCache& cache, CPos cell,
                       const Actor& mover, BlockedByActor check, uint32_t ignoreActor)
{
    const BlockResult r = CanMoveFreelyInto(true, w.players[mover.owner].mask, cache, check, ignoreActor != 0);
    if (r == BLOCK_FREE)
        return false;
    if (r == BLOCK_BLOCKED)
        return true;

    std::vector<uint32_t> ids;
    map.GetActorsAt(cell, &ids);
    for (size_t i = 0; i < ids.size(); ++i)
        if (IsBlockedByActor(w, mover, map.Get(ids[i]), ignoreActor, check, cache.cellFlag, &map, cell))
            return true;
    return false;
}

bool IsBlockedForEntrySub(const World& w, const ActorMap& map, const CellCache& cache, CPos cell,
                          const Actor& mover, BlockedByActor check, uint32_t ignoreActor, int subCell, bool ignoreSelf)
{
    const BlockResult r = CanMoveFreelyInto(true, w.players[mover.owner].mask, cache, check,
                                            ignoreActor != 0 || ignoreSelf || subCell != 0);
    if (r == BLOCK_FREE)
        return false;
    if (r == BLOCK_BLOCKED)
        return true;

    // ActorMap.GetActorsAt(cell) or GetActorsAt(cell, subCell)
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map.GetInfluenceAt(cell, &ids, &subs);
    bool isBlocked = false;
    for (size_t i = 0; i < ids.size(); ++i)
    {
        if (subCell != 0 && subs[i] != subCell && subs[i] != 0)
            continue;
        if (ignoreSelf && ids[i] == mover.id)
            return false; // Any actor blocking us will prevent our movement, *unless* we are one of those actors.
        const bool blocked = IsBlockedByActor(w, mover, map.Get(ids[i]), ignoreActor, check, cache.cellFlag, &map, cell);
        if (!ignoreSelf && blocked)
            return true;
        isBlocked = isBlocked || blocked;
    }
    return isBlocked;
}

} // namespace openra_port
