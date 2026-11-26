// engine/blocking.h -- actor blocking decision, ported from
//   OpenRA.Mods.Common/Traits/World/Locomotor.cs (CanMoveFreelyInto, MovementCostToEnterCell)
//
// Scope: the cache-driven part (CellFlag + Immovable/Crushable owner masks per cell). When the
// cached flags cannot decide, C# walks the live actor list (IsBlockedBy); that path returns
// BLOCK_NEEDS_ACTORS here and is implemented with the actor map. Player masks are 64-bit sets.
#ifndef OPENRA_NATIVE_ENGINE_BLOCKING_H
#define OPENRA_NATIVE_ENGINE_BLOCKING_H

#include <stdint.h>

namespace openra_port {

enum CellFlag
{
    CELLFLAG_FREE = 0,
    CELLFLAG_MOVING = 1,
    CELLFLAG_STATIONARY = 2,
    CELLFLAG_MOVABLE = 4,
    CELLFLAG_CRUSHABLE = 8,
    CELLFLAG_TEMP_BLOCKER = 16,
    CELLFLAG_TRANSIT_ONLY = 32,
};

// Order matters: the checks use <= (BlockedByActor.cs).
enum BlockedByActor { BLOCK_NONE = 0, BLOCK_IMMOVABLE = 1, BLOCK_STATIONARY = 2, BLOCK_ALL = 3 };

struct CellCache
{
    uint64_t immovable; // owners (player mask bits) that cannot push the stationary actors away
    uint8_t cellFlag;
    uint64_t crushable;
};

enum BlockResult { BLOCK_FREE = 0, BLOCK_BLOCKED = 1, BLOCK_NEEDS_ACTORS = 2 };

// actorOwnerMask == 0 means "no actor" (a theoretical check). ignoreActor/ignoreSelf/subCell are
// the defaults of MovementCostToEnterCell (none / false / FullCell).
BlockResult CanMoveFreelyInto(bool hasActor, uint64_t actorOwnerMask, const CellCache& cell, BlockedByActor check,
                              bool ignoreActorGiven = false);

} // namespace openra_port

#endif
