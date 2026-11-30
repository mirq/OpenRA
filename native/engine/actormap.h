// engine/actormap.h -- actors with stable IDs, per-cell occupancy and the Locomotor blocking cache.
//   OpenRA.Mods.Common/Traits/World/{ActorMap,Locomotor}.cs
//
// Scope: single ground layer, full-cell occupants, the cache update (UpdateCellBlocking) and the
// live-actor blocking path (IsBlockedBy). No temporary blockers / transit-only cells / sub-cells
// yet (their cell flags are never set). Actor IDs are assigned in creation order, start at 1 and
// are never reused (World.NextAID semantics), so iteration over IDs is deterministic.
#ifndef OPENRA_NATIVE_ENGINE_ACTORMAP_H
#define OPENRA_NATIVE_ENGINE_ACTORMAP_H

#include <stddef.h>
#include <stdint.h>
#include <vector>

#include "blocking.h"
#include "wmath.h"

namespace openra_port {

enum MobileKind { MOBILE_MOVING = 0, MOBILE_STATIONARY = 1, MOBILE_IMMOVABLE = 2, NOT_MOBILE = 3 };

struct Player
{
    uint64_t mask;     // PlayerMask: this player's bit
    uint64_t allied;   // AlliedPlayersMask
    uint64_t enemy;    // EnemyPlayersMask
};

struct Actor
{
    uint32_t id;
    int owner;               // index into the player table
    int kind;                // MobileKind
    bool hasCrushable;       // one ICrushable trait
    uint64_t crushableMask;  // ICrushable.CrushableBy(self, crushClasses)
    bool crushableResult;    // ICrushable.CrushableBy(self, crusher, crushClasses)
};

class ActorMap
{
public:
    uint32_t Add(const Actor& a);            // assigns the next stable ID
    void AddInfluence(uint32_t id, CPos cell, int subCell = 0); // subCell 0 = SubCell.FullCell
    void RemoveInfluence(uint32_t id, CPos cell);
    // Appends the occupants of `cell` in insertion order (C# result order is irrelevant: every
    // consumer ORs/AND-reduces).
    void GetActorsAt(CPos cell, std::vector<uint32_t>* out) const;
    const Actor& Get(uint32_t id) const { return actors_[id - 1]; }
    // ActorMap.HasFreeSubCell(cell) (checkTransient = true); subCellCount = Grid.SubCellOffsets.Length.
    bool HasFreeSubCell(CPos cell, int subCellCount) const;

private:
    struct Entry { int32_t cellBits; uint32_t id; int subCell; };
    std::vector<Actor> actors_;
    std::vector<Entry> influence_;
};

struct World
{
    Player players[32]; // World.Players order; masks are bit i = player i
    uint64_t allPlayersMask;
    bool locomotorCrushesEmpty; // Info.Crushes.IsEmpty
};

// Locomotor.UpdateCellBlocking for one cell; sharesCell = LocomotorInfo.SharesCell.
CellCache UpdateCellBlocking(const World& w, const ActorMap& map, CPos cell, bool sharesCell = false,
                             int subCellCount = 0);

// Locomotor.MovementCostToEnterCell's blocking half for `mover` (ignoreActor 0 = none):
// true when the actor cannot enter.
bool IsBlockedForEntry(const World& w, const ActorMap& map, const CellCache& cache, CPos cell,
                       const Actor& mover, BlockedByActor check, uint32_t ignoreActor);

} // namespace openra_port

#endif
