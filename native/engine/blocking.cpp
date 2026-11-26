// engine/blocking.cpp -- see blocking.h; mirrors Locomotor.CanMoveFreelyInto statement by statement.
#include "blocking.h"

namespace openra_port {

static bool Has(uint8_t flags, CellFlag f) { return (flags & f) == f; }

BlockResult CanMoveFreelyInto(bool hasActor, uint64_t ownerMask, const CellCache& cache, BlockedByActor check,
                              bool ignoreActorGiven)
{
    // If the check allows: We are not blocked by other actors.
    if (check == BLOCK_NONE)
        return BLOCK_FREE;

    const uint8_t cellFlag = cache.cellFlag;

    // No actor in the cell or free SubCell.
    if (cellFlag == CELLFLAG_FREE)
        return BLOCK_FREE;

    // No real actor: assume any other actor in the cell blocks us.
    if (!hasActor)
        return BLOCK_BLOCKED;

    // All actors that may be in the cell can be crushed.
    if ((cache.crushable & ownerMask) != 0)
        return BLOCK_FREE;

    // We are not blocked by moving units.
    if (check <= BLOCK_STATIONARY && !Has(cellFlag, CELLFLAG_STATIONARY))
        return BLOCK_FREE;

    // We are not blocked by units that we can force to move out of the way.
    if (check <= BLOCK_IMMOVABLE && (cache.immovable & ownerMask) == 0)
        return BLOCK_FREE;

    // The cache does not account for ignored actors, temporary blockers or transit-only actors.
    if (!ignoreActorGiven && !Has(cellFlag, CELLFLAG_TEMP_BLOCKER) && !Has(cellFlag, CELLFLAG_TRANSIT_ONLY))
    {
        if (check == BLOCK_ALL)
            return BLOCK_BLOCKED;
        if (!Has(cellFlag, CELLFLAG_CRUSHABLE))
            return BLOCK_BLOCKED;
        if (!Has(cellFlag, CELLFLAG_MOVABLE))
            return BLOCK_BLOCKED;
        if (check == BLOCK_STATIONARY && !Has(cellFlag, CELLFLAG_MOVING))
            return BLOCK_BLOCKED;
    }

    return BLOCK_NEEDS_ACTORS;
}

} // namespace openra_port
