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
}

void ActorMap::RemoveInfluence(uint32_t id, CPos cell)
{
    for (size_t i = 0; i < influence_.size(); ++i)
        if (influence_[i].id == id && influence_[i].cellBits == cell.bits)
        {
            influence_.erase(influence_.begin() + i);
            return;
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

// Locomotor.UpdateCellBlocking (no temporary blockers / transit cells).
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

        if (a.hasCrushable)
        {
            cellFlag |= CELLFLAG_CRUSHABLE;
            actorCrushable |= a.crushableMask;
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
static bool IsBlockedBy(const World& w, const Actor& mover, const Actor& other, uint32_t ignoreActor,
                        BlockedByActor check, uint8_t cellFlag)
{
    if (other.id == ignoreActor)
        return false;

    const bool otherIsMovable = IsMovable(other);
    const bool otherIsMoving = otherIsMovable && other.kind == MOBILE_MOVING;

    if (check <= BLOCK_IMMOVABLE && (cellFlag & CELLFLAG_MOVABLE) && otherIsMovable && IsAlly(w, mover.owner, other.owner))
        return false;

    if (check <= BLOCK_STATIONARY && (cellFlag & CELLFLAG_MOVING) && otherIsMoving)
        return false;

    if (!(cellFlag & CELLFLAG_CRUSHABLE) || w.locomotorCrushesEmpty)
        return true;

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
        if (IsBlockedBy(w, mover, map.Get(ids[i]), ignoreActor, check, cache.cellFlag))
            return true;
    return false;
}

} // namespace openra_port
