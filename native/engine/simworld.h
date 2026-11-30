// engine/simworld.h -- the mission's simulation: OpenRA's world at tick 0 (PackBuilder "world"
// entry, exported from the real OpenRA world) plus the ported movement, ticked in ActorID order.
//
// Parity reference: native/tests/world/csharp (OpenRA.WorldHarness) -- same order file, same trace
// format; native/tests/world/compare_world.py reports the first divergence.
#ifndef OPENRA_NATIVE_ENGINE_SIMWORLD_H
#define OPENRA_NATIVE_ENGINE_SIMWORLD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "actormap.h"
#include "hpf.h"
#include "moveact.h"
#include "pack.h"
#include "random.h"
#include "wmath.h"

namespace openra_port {

class SimWorld
{
public:
    SimWorld();
    ~SimWorld();

    bool Load(const PackFile& pack, char* err, size_t errLen);

    // The tick an order given at `issued` takes effect: OpenRA's EchoConnection projects orders one
    // net frame forward and frames come every NetFrameInterval (3) ticks (Session.cs, OrderManager.cs;
    // measured with OpenRA.WorldHarness: 5 -> 9, 30 -> 33).
    static long OrderTick(long issued) { return (issued + 4) / 3 * 3; }

    // A "Move" order for the map actor `mapName` to `cell` (OpenRA's Mobile.ResolveOrder).
    bool IssueMove(const char* mapName, CPos cell);
    // PathFinder.FindPathToTargetCell(actor, [Mobile.ToCell], target, check) as Move calls it
    // (lane bias on). False if `actorId` is not a mobile actor.
    bool FindPath(uint32_t actorId, CPos target, BlockedByActor check, CPos* source, std::vector<CPos>* path);
    void Tick();
    // OpenRA.WorldHarness trace lines for the tick just run ("T <tick> -": no sync hash yet).
    void WriteTrace(FILE* f, int tick) const;

    int MapWidth() const { return mapW_; }
    // The map's Bounds origin in cells: world px (x,y) - origin * TileSize is the pack's view space.
    int BoundsX() const { return bounds_[0]; }
    int BoundsY() const { return bounds_[1]; }
    int MapHeight() const { return mapH_; }

    struct Actor
    {
        uint32_t id;
        std::string type, owner, name;
        int ownerIndex;
        WPos pos;
        int facing;        // -1: no IFacing
        CPos cell;
        int subCell;
        int mobileType;    // -1: not mobile
        uint32_t mapSlot;  // ActorMap id
        std::vector<CPos> occupied;
        std::vector<int> occupiedSubCell;
        MoveActivity* move;
        MoveWorldCtx* ctx;
    };
    const std::vector<Actor>& Actors() const { return actors_; }

private:
    struct Locomotor
    {
        std::string name;
        std::vector<int16_t> cost;    // per cell, MovementCostForCell
        std::vector<uint16_t> speed;  // per cell, terrain speed percent
        int16_t cheapestCost;         // min TerrainSpeeds cost ("pathing" entry)
        bool sharesCell;
        PathMapInfo pathMap;
        HierarchicalPathFinder* hpfNone;
        HierarchicalPathFinder* hpfImmovable;
    };
    struct MobileType
    {
        std::string name;
        int locomotor;
        int speed;
        int turnSpeed;
    };

    void SetCell(Actor& a, CPos cell);
    bool LoadPathing(const PackFile& pack, char* err, size_t errLen);
    void InitCtx(Actor& a);

    int mapW_, mapH_;
    int bounds_[4];
    int heuristicWeight_;
    int subCellCount_;
    std::vector<Locomotor> locomotors_;
    std::vector<MobileType> mobileTypes_;
    std::vector<Actor> actors_;
    ActorMap map_;
    World world_;
    MersenneTwister sharedRandom_;
};

} // namespace openra_port

#endif
