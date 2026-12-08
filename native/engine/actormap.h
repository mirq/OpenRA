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
#include <utility>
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
    // Crushable (the live world): when set, the two answers above come from the mover's locomotor
    // (World::crushes) instead: Crushable.CrushableBy / CrushableInner.
    uint32_t crushClasses;
    bool crushedByFriendlies;
};

class ActorMap
{
public:
    ActorMap() : track_(false) {}
    uint32_t Add(const Actor& a);            // assigns the next stable ID
    void AddInfluence(uint32_t id, CPos cell, int subCell = 0); // subCell 0 = SubCell.FullCell
    void RemoveInfluence(uint32_t id, CPos cell); // every node of `id` in `cell` (RemoveInfluenceInner)
    void SetKind(uint32_t id, int kind) { actors_[id - 1].kind = kind; }
    void SetActorOwner(uint32_t id, int owner) { actors_[id - 1].owner = owner; }
    // The influence nodes of `cell` (id, sub-cell), newest first like ActorMap's linked list.
    void GetInfluenceAt(CPos cell, std::vector<uint32_t>* ids, std::vector<int>* subCells) const;
    // Appends the occupants of `cell` in insertion order (C# result order is irrelevant: every
    // consumer ORs/AND-reduces).
    void GetActorsAt(CPos cell, std::vector<uint32_t>* out) const;
    // Building.TransitOnlyCells (footprint '+', the repair pad): `id`'s influence in `cell` is transit-only
    // (Locomotor: passable, but no actor can stay; HPF: not blocking).
    void AddTransit(uint32_t id, CPos cell) { transit_.push_back(std::make_pair(id, uint32_t(cell.bits))); }
    bool IsTransit(uint32_t id, CPos cell) const
    {
        for (size_t i = 0; i < transit_.size(); ++i)
            if (transit_[i].first == id && transit_[i].second == uint32_t(cell.bits))
                return true;
        return false;
    }
    bool HasTransit() const { return !transit_.empty(); }
    // ActorMap.AddInfluence / RemoveInfluence mark the cell triggers of the cell dirty: the touched cells are
    // collected once a cell trigger exists (SimWorld drains them).
    void TrackTouched() { track_ = true; }
    std::vector<uint32_t>& Touched() { return touched_; }
    const Actor& Get(uint32_t id) const { return actors_[id - 1]; }
    // Crushable (ICrushable.CrushableBy for every crushing locomotor: the same answer for all of them)
    void SetCrushable(uint32_t id, uint32_t classes, bool friendlies)
    {
        actors_[id - 1].hasCrushable = classes != 0;
        actors_[id - 1].crushClasses = classes;
        actors_[id - 1].crushedByFriendlies = friendlies;
    }
    // ActorMap.HasFreeSubCell(cell) (checkTransient = true); subCellCount = Grid.SubCellOffsets.Length.
    bool HasFreeSubCell(CPos cell, int subCellCount) const;

private:
    struct Entry { int32_t cellBits; uint32_t id; int subCell; };
    std::vector<Actor> actors_;
    std::vector<Entry> influence_;
    std::vector<std::pair<uint32_t, uint32_t> > transit_; // (id, cell bits)
    std::vector<uint32_t> touched_;
    bool track_;
};

struct World
{
    Player players[32]; // World.Players order; masks are bit i = player i
    uint64_t allPlayersMask;
    bool locomotorCrushesEmpty; // Info.Crushes.IsEmpty
    uint32_t crushes;           // the mover's LocomotorInfo.Crushes (crush class mask; Actor::crushClasses)
};

// Locomotor.UpdateCellBlocking for one cell; sharesCell = LocomotorInfo.SharesCell.
CellCache UpdateCellBlocking(const World& w, const ActorMap& map, CPos cell, bool sharesCell = false,
                             int subCellCount = 0);

// Locomotor.MovementCostToEnterCell's blocking half for `mover` (ignoreActor 0 = none):
// true when the actor cannot enter.
bool IsBlockedForEntry(const World& w, const ActorMap& map, const CellCache& cache, CPos cell,
                       const Actor& mover, BlockedByActor check, uint32_t ignoreActor);
// The same with Locomotor.CanMoveFreelyInto's sub-cell and ignoreSelf arguments (subCell 0 =
// SubCell.FullCell): a sub-cell or ignoreSelf forces the per-actor path.
bool IsBlockedForEntrySub(const World& w, const ActorMap& map, const CellCache& cache, CPos cell,
                          const Actor& mover, BlockedByActor check, uint32_t ignoreActor, int subCell, bool ignoreSelf);
// Locomotor.IsBlockedBy (cellFlag from the cell's blocking cache).
bool IsBlockedByActor(const World& w, const Actor& mover, const Actor& other, uint32_t ignoreActor,
                      BlockedByActor check, uint8_t cellFlag, const ActorMap* map = 0, CPos cell = CPos::Make(0, 0, 0));

} // namespace openra_port

#endif
