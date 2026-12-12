// engine/moveact.h -- the Move activity chain, ported from
//   OpenRA.Mods.Common/Activities/Move/Move.cs (Tick, PopPath happy path, MovePart,
//   MoveFirstHalf, MoveSecondHalf incl. elliptical arcs and IsTurn) and Activities/Turn.cs.
//
// Scope: flat rectangular terrain, no sub-cells, no backward movement, every path cell is
// enterable (no wait/repath/unblock logic: those need the live actor map), constant terrain speed.
// Activity scheduling semantics are reproduced: a finished MovePart's successor and a freshly
// queued child run in the SAME world tick (ActivityUtils.RunActivity / Activity.TickOuter).
#ifndef OPENRA_NATIVE_ENGINE_MOVEACT_H
#define OPENRA_NATIVE_ENGINE_MOVEACT_H

#include <stddef.h>
#include <stdio.h>
#include <vector>
#include "wmath.h"
#include "actormap.h"
#include "random.h"
#include "pathsearch.h"

namespace openra_port {

// WVec.Rotate(WRot.FromYaw(yaw)) -- the yaw-only quaternion path of WRot.
WVec RotateYaw(const WVec& v, WAngle yaw);
WAngle ComposeYaw(WAngle local, WAngle outer); // WRot.FromYaw(local).Rotate(WRot.FromYaw(outer)).Yaw
WVec RotateEuler(const WVec& v, WAngle roll, WAngle pitch, WAngle yaw); // WVec.Rotate(new WRot(roll, pitch, yaw))

// Optional world context enabling the blocked-path branches of Move.PopPath (Move.cs):
// waiting on movable blockers, repath via A* over the cost+blocking graph, avoid-fight near the
// destination, and UnblockDestination for blocking movers (Mobile.IsBlocking, faked). NULL keeps
// the plain activity of the earlier fixture. The trace FILE receives the branch-event lines that
// the C# fixture emits too (native/tests/blockedmove).
class HierarchicalPathFinder;

struct MoveWorldCtx
{
    const ActorMap* actors;
    const World* world;
    uint32_t moverId;
    const int16_t* costs; // cols * rows movement costs (0x7FFF = impassable)
    int cols, rows;
    int waitAverage;            // LocomotorInfo.WaitAverage
    int nearCells;             // Move.nearEnough / 1024
    bool isBlocking;            // Mobile.IsBlocking
    MersenneTwister* sharedRandom; // World.SharedRandom (GetAdjacentEnterableCell pick)
    FILE* trace;
    // Mobile.MovementSpeedForCell(mobile.ToCell), re-read each tick: baseSpeed (MobileInfo.Speed)
    // times the locomotor's terrain speed percent of the cell (cols*rows). NULL: the fixed speed.
    const uint16_t* terrainSpeed;
    int baseSpeed;
    // The mover's locomotor: LocomotorInfo.SharesCell and the map's sub-cell count (blocking cache).
    bool sharesCell;
    int subCellCount;
    // PathFinder's hierarchical finders for this locomotor (BlockedByActor.None / Immovable) and
    // its HeuristicWeightPercentage. NULL: paths come from the plain A* (blocked-path fixture).
    const HierarchicalPathFinder* hpfNone;
    const HierarchicalPathFinder* hpfImmovable;
    int heuristicWeight;

    // runtime state (Move.cs fields)
    int waitTicksRemaining;
    bool hasWaited;
    bool hadNoPath;
    int result; // 0 in progress, 1 CompleteDestinationReached, 2 CompleteDestinationBlocked

    MoveWorldCtx()
        : actors(NULL), world(NULL), moverId(0), costs(NULL), cols(0), rows(0), waitAverage(0),
          nearCells(0), isBlocking(false), sharedRandom(NULL), trace(NULL), terrainSpeed(NULL), baseSpeed(0), sharesCell(false), subCellCount(0),
          hpfNone(NULL), hpfImmovable(NULL), heuristicWeight(100), waitTicksRemaining(0), hasWaited(false),
          hadNoPath(false), result(0)
    {
    }
};

class MoveActivity
{
public:
    // path[0] = the cell the unit stands on, path.back() = destination.
    MoveActivity(const std::vector<CPos>& path, WAngle facing, WAngle turnSpeed, bool turnsWhileMoving, int32_t speed);

    // Blocked-branches form: initialPath is the C# FindPath order (front = destination,
    // back = next cell to enter); from is the cell the unit stands on; ctx drives the
    // wait/repath/unblock branches of Move.PopPath and the result code.
    MoveActivity(const std::vector<CPos>& initialPath, CPos from, WAngle facing, WAngle turnSpeed, int32_t speed, MoveWorldCtx* ctx);

    // One world tick. Returns true when the activity completed.
    bool Tick();

    WPos position() const { return pos_; }
    WAngle facing() const { return facing_; }
    CPos fromCell() const { return fromCell_; }
    CPos toCell() const { return toCell_; }

private:
    struct Part
    {
        bool firstHalf;
        WPos from, to;
        WAngle fromFacing, toFacing;
        bool enableArc;
        WPos arcCenter;
        int32_t arcFromLength, arcToLength;
        WAngle arcFromAngle, arcToAngle;
        int32_t distance;
        int32_t progress;
    };

    enum Child { CHILD_NONE, CHILD_TURN, CHILD_PART };

    bool MoveTick();
    bool MoveTickCtx();
    bool RunChild();
    bool PopPathCtx(CPos* next, bool* shouldTryAgain);
    bool CanEnter(CPos cell, BlockedByActor check) const;
    bool CanStay(CPos cell) const;
    void Repath(BlockedByActor check);
    bool UnblockDestination(CPos* out);
    bool PartTick(Part* p, bool* completed);
    void MakePart(Part* p, bool firstHalf, WPos from, WPos to, WAngle fromFacing, WAngle toFacing,
                  int32_t carry, bool shouldArc);
    bool IsTurn(CPos nextCell) const;
    bool PopPath(CPos* next);
    static WPos BetweenCells(CPos a, CPos b);

    std::vector<CPos> path_; // back() is the next cell (C# order)
    CPos destination_;
    bool destinationSet_;
    CPos fromCell_, toCell_;
    WPos pos_;
    WAngle facing_, turnSpeed_, turnTarget_;
    bool turnsWhileMoving_;
    int32_t speed_;
    int32_t carryover_;
    int32_t lastCompletedTick_;
    int32_t worldTick_;
    Child child_;
    Part part_;
    MoveWorldCtx* ctx_;
};

// mobile.CanEnterCell(cell, ignoreActor, check): MovementCostToEnterCell != Unreachable.
bool MoveCanEnter(const MoveWorldCtx& ctx, CPos cell, BlockedByActor check);
bool MoveCanEnterIgnoreSelf(const MoveWorldCtx& ctx, CPos cell, BlockedByActor check); // ignoreSelf = true

// Move.EvalPath(check): A* over the world graph to the destination (PathSearch.ToTargetCell with
// the default cost estimator over the cheapest terrain cost, laneBias false), then
// TakeWhile(a => a != from). Returns the C# list: front = destination, back = next cell to enter.
std::vector<CPos> MoveEvalPath(const MoveWorldCtx& ctx, CPos from, CPos target, BlockedByActor check);

} // namespace openra_port

#endif
