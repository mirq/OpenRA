// engine/activity.h -- OpenRA's activity scheduler and the activities the native world runs.
//   OpenRA.Game/Activities/Activity.cs, OpenRA.Game/Traits/ActivityUtils.cs (the scheduler),
//   OpenRA.Mods.Common/Activities/Move/Move.cs (Move, MoveFirstHalf, MoveSecondHalf),
//   OpenRA.Mods.Common/Activities/Turn.cs, Move/MoveAdjacentTo.cs + Move/MoveWithinRange.cs,
//   OpenRA.Mods.Common/Activities/Attack.cs (+ Move/MoveCooldownHelper.cs).
//
// The scheduler is transcribed statement by statement (TickOuter, TickChild, Cancel, Queue,
// SkipDoneActivities): the order in which children and successors tick within one world tick is
// observable in the parity trace. Activities are owned by their actor (SimWorld frees the ones no
// longer reachable from the actor's current activity after its tick).
#ifndef OPENRA_NATIVE_ENGINE_ACTIVITY_H
#define OPENRA_NATIVE_ENGINE_ACTIVITY_H

#include <stddef.h>
#include <stdint.h>
#include <vector>

#include "blocking.h"
#include "wmath.h"

namespace openra_port {

class SimWorld;
struct SimActor;

// Traits.Target: an actor (by index into SimWorld's actor list, valid while it is in the world and
// alive), a terrain position, or a FrozenActor (the actor index + the viewing player's index: its
// FrozenUnderFog image in that player's FrozenActorLayer, engine/shroud.cpp).
struct SimTarget
{
    enum Type { INVALID = 0, ACTOR = 1, TERRAIN = 2, FROZEN = 3 };
    int type;
    int actor;
    WPos pos;
    int viewer; // FROZEN only
    int gen;    // ACTOR: the actor's generation when targeted (Target.generation; a capture invalidates it)

    static SimTarget Invalid() { SimTarget t = { INVALID, -1, WPos::Make(0, 0, 0), -1, 0 }; return t; }
    // Use SimWorld::ActorTarget (it stamps the generation); this one is generation 0.
    static SimTarget FromActor(int index) { SimTarget t = { ACTOR, index, WPos::Make(0, 0, 0), -1, 0 }; return t; }
    static SimTarget FromPos(WPos p) { SimTarget t = { TERRAIN, -1, p, -1, 0 }; return t; }
    static SimTarget FromFrozen(int index, int viewer) { SimTarget t = { FROZEN, index, WPos::Make(0, 0, 0), viewer, 0 }; return t; }
};

enum ActivityState { ACT_QUEUED, ACT_ACTIVE, ACT_CANCELING, ACT_DONE };

class Activity
{
public:
    Activity();
    virtual ~Activity() {}

    virtual const char* Name() const = 0;

    ActivityState State() const { return state_; }
    bool IsCanceling() const { return state_ == ACT_CANCELING; }
    bool IsInterruptible() const { return isInterruptible_; }

    // Activity.TickOuter: returns the activity to run next (this, NextActivity or NULL).
    Activity* TickOuter(SimWorld& w, SimActor& self);
    virtual void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false);
    void Queue(Activity* activity);
    void QueueChild(Activity* activity);

    // Activity.SkipDoneActivities (Actor.CurrentActivity skips done activities when it is read)
    static Activity* SkipDoneActivities(Activity* first) { return SkipDone(first); }
    // IActivityNotifyStanceChanged over this activity and its children / next activities (simgaps, engine/simgaps.cpp):
    // Activity.ActivitiesImplementing<T> order -- children first, then this activity, then the next one.
    void NotifyStanceChanged(SimWorld& w, SimActor& self, int oldStance, int newStance);
    Activity* ChildActivity() const { return SkipDone(child_); }
    Activity* NextActivity() const { return SkipDone(next_); }

    // Raw links, for the owner's reachability sweep.
    Activity* RawChild() const { return child_; }
    Activity* RawNext() const { return next_; }
    bool mark;

protected:
    virtual bool Tick(SimWorld& w, SimActor& self) { (void)w; (void)self; return true; }
    virtual void OnFirstRun(SimWorld& w, SimActor& self) { (void)w; (void)self; }
    virtual void OnLastRun(SimWorld& w, SimActor& self) { (void)w; (void)self; }
    virtual void StanceChanged(SimWorld& w, SimActor& self, int oldStance, int newStance) { (void)w; (void)self; (void)oldStance; (void)newStance; }
    bool TickChild(SimWorld& w, SimActor& self);
    void SetNextNull() { next_ = NULL; }

    bool isInterruptible_;
    bool childHasPriority_;

private:
    static Activity* SkipDone(Activity* first);

    ActivityState state_;
    Activity* child_;
    Activity* next_;
    bool finishing_, firstRunCompleted_, lastRun_;
};

// ActivityUtils.RunActivity
Activity* RunActivity(SimWorld& w, SimActor& self, Activity* act);

class TurnActivity : public Activity
{
public:
    explicit TurnActivity(WAngle desired) : desired_(desired) {}
    const char* Name() const { return "Turn"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    WAngle desired_;
};

// Move(self, getPath): the path comes from a provider (MoveAdjacentTo.CalculatePathToTarget).
class MovePathProvider
{
public:
    virtual ~MovePathProvider() {}
    virtual bool CalculatePath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* path) = 0; // returns AlreadyAtDestination
};

class MoveActivity2 : public Activity
{
public:
    // Move(self, destination, nearEnough, ignoreActor null, evaluateNearestMovableCell)
    MoveActivity2(CPos destination, int nearEnoughCells, bool evaluateNearestMovableCell);
    // Move(self, getPath)
    explicit MoveActivity2(MovePathProvider* provider);
    const char* Name() const { return "Move"; }

    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false);
    void CancelForceClearPath(SimWorld& w, SimActor& self); // Move.Cancel(self, false, forceClearPath: true)

    // Shared with the move parts (Move.cs keeps them as fields of the parent).
    std::vector<CPos> path;
    bool pathValid; // path != null
    int carryoverProgress;
    int lastMovePartCompletedTick;
    bool PopPath(SimWorld& w, SimActor& self, CPos* cell, int* subCell, bool* shouldTryAgain);

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);
    void OnLastRun(SimWorld& w, SimActor& self);

private:
    bool EvalPath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* out);
    bool UnblockDestination(SimWorld& w, SimActor& self, CPos* cell, int* subCell);

    MovePathProvider* provider_;
    bool hasDestination_;
    CPos destination_;
    int nearEnoughCells_;
    bool evaluateNearestMovableCell_;
    bool alreadyAtDestination_;
    bool hadNoPath_;
    bool hasWaited_;
    int waitTicksRemaining_;
};

class MovePartActivity : public Activity
{
public:
    MovePartActivity(MoveActivity2* move, bool firstHalf, WPos from, WPos to, WAngle fromFacing, WAngle toFacing,
                     int carryoverProgress, bool shouldArc);
    const char* Name() const { return firstHalf_ ? "MoveFirstHalf" : "MoveSecondHalf"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    Activity* OnComplete(SimWorld& w, SimActor& self);
    bool IsTurn(SimWorld& w, SimActor& self, CPos nextCell) const;

    MoveActivity2* move_;
    bool firstHalf_;
    WPos from_, to_;
    WAngle fromFacing_, toFacing_;
    bool enableArc_;
    WPos arcCenter_;
    int32_t arcFromLength_, arcToLength_;
    WAngle arcFromAngle_, arcToAngle_;
    int32_t distance_;
    int32_t progress_;
};

// MoveWithinRange (MoveAdjacentTo with the range checks).
class MoveWithinRangeActivity : public Activity, public MovePathProvider
{
public:
    MoveWithinRangeActivity(SimWorld& w, SimActor& self, const SimTarget& target, int minRange, int maxRange,
                            WPos initialTargetPosition);
    const char* Name() const { return "MoveWithinRange"; }
    bool CalculatePath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* path);

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    SimTarget CheckTarget() const { return useLastVisibleTarget_ ? lastVisibleTarget_ : target_; }
    bool AtCorrectRange(SimWorld& w, WPos origin) const;
    bool ShouldStop(SimWorld& w, SimActor& self) const;
    bool ShouldRepath(SimWorld& w, SimActor& self, CPos oldTargetLocation) const;

    SimTarget target_;
    SimTarget lastVisibleTarget_;
    CPos lastVisibleTargetLocation_;
    bool useLastVisibleTarget_;
    int minRange_, maxRange_;
    int minCells_, maxCells_;
    std::vector<CPos> searchCells_;
    int searchCellsTick_;
};

class AttackActivity : public Activity
{
public:
    AttackActivity(SimWorld& w, SimActor& self, const SimTarget& target, bool allowMovement, bool forceAttack);
    // AttackSwallow.SwallowTarget (plan P9) when the actor's attack is AttackSwallow.
    const char* Name() const { return swallow_ ? "SwallowTarget" : "Attack"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);
    void OnLastRun(SimWorld& w, SimActor& self);
    void StanceChanged(SimWorld& w, SimActor& self, int oldStance, int newStance); // Attack.StanceChanged

private:
    enum { UNABLE = 0, NEEDS_TURN = 1, NEEDS_MOVE = 2, ATTACKING = 3 };
    int TickAttack(SimWorld& w, SimActor& self);
    bool MoveCooldownTick(SimWorld& w, SimActor& self, bool targetIsHiddenActor, bool* result);

    SimTarget target_;
    SimTarget lastVisibleTarget_;
    int lastOwner_;           // lastVisibleOwner (-1 none) / lastVisibleTargetTypes (stance changes)
    uint32_t lastTypes_;
    int lastVisibleMaximumRange_;
    bool useLastVisibleTarget_;
    bool allowMove_;
    bool forceAttack_;
    int minRange_, maxRange_;
    int attackStatus_;
    bool swallow_;
    // MoveCooldownHelper
    bool wasMoving_, hasRunCooldown_;
    int cooldownTicks_;
};

// OpenRA.Mods.Common/Traits/Attack/AttackFollow.cs, its nested AttackActivity (Atreides 04: combat tanks,
// gun turrets; engine/turret.cpp). No Rearmable (PackBuilder), so no resupply branch.
class AttackFollowActivity : public Activity
{
public:
    AttackFollowActivity(SimWorld& w, SimActor& self, const SimTarget& target, bool allowMove, bool forceAttack);
    const char* Name() const { return "AttackActivity"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);
    void OnLastRun(SimWorld& w, SimActor& self);
    void StanceChanged(SimWorld& w, SimActor& self, int oldStance, int newStance); // AttackFollow.AttackActivity.StanceChanged

private:
    int lastOwner_;                          // lastVisibleOwner (-1 none) / lastVisibleTargetTypes (stance changes)
    uint32_t lastTypes_;
    SimTarget target_;
    SimTarget lastVisibleTarget_;            // Target.FromPos / FromTargetPositions (+ positions below)
    std::vector<WPos> lastVisiblePositions_; // empty: lastVisibleTarget_'s own position
    bool useLastVisibleTarget_;
    int lastVisibleMaximumRange_, lastVisibleMinimumRange_;
    bool move_;                              // allowMove ? IMove : null
    bool forceAttack_;
    bool hasTicked_;
    // MoveCooldownHelper (RetryIfDestinationBlocked = true)
    bool wasMoving_, hasRunCooldown_;
    int cooldownTicks_;
    bool LastVisibleInRange(SimWorld& w, WPos pos, int range) const;
};

// OpenRA.Mods.Common/Activities/Move/Follow.cs (Mobile.MoveFollow: the guard order's move; turret.cpp).
class FollowActivity : public Activity
{
public:
    FollowActivity(SimWorld& w, SimActor& self, const SimTarget& target, int minRange, int maxRange);
    const char* Name() const { return "Follow"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    SimTarget target_;
    SimTarget lastVisibleTarget_;
    std::vector<WPos> lastVisiblePositions_;
    int minRange_, maxRange_;
    bool wasMoving_, hasRunCooldown_; // MoveCooldownHelper (RetryIfDestinationBlocked)
    int cooldownTicks_;
};

// OpenRA.Mods.D2k/Activities/SwallowActor.cs (plan P9; the body is SimWorld::SwallowTick, creeps.cpp).
class SwallowActorActivity : public Activity
{
public:
    explicit SwallowActorActivity(int target) : target_(target), stance_(0), countdown_(0), burrow_(CPos::Make(0, 0, 0)) {}
    const char* Name() const { return "SwallowActor"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int target_;
    int stance_; // AttackState: 0 Uninitialized, 1 Burrowed, 2 Attacking
    int countdown_;
    CPos burrow_;
};

// ---- plan P7: the activities the mission script queues (Hunt, CallFunc) and their children
// (Wait: engine/ecoact.h).

// OpenRA.Mods.Common/Activities/Move/Nudge.cs: an idle unit in the way of a friendly mover steps aside
// (Mobile.GetAdjacentCell(nudger.Location) -> MoveTo(cell, 0) as its child).
class NudgeActivity : public Activity
{
public:
    explicit NudgeActivity(int nudger) : nudger_(nudger) {}
    const char* Name() const { return "Nudge"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);

private:
    int nudger_;
};

// OpenRA.Mods.Common/Traits/Husk.cs DragAndCrush (dragSpeed 0: no Drag): crushes what lies under the
// husk on its first run, then completes.
class DragAndCrushActivity : public Activity
{
public:
    const char* Name() const { return "DragAndCrush"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
};

// OpenRA.Mods.Common/Activities/Move/Drag.cs. Without a facing: the husk slides from where the unit
// died to its cell's centre over `length` ticks (Husk.SetCenterPosition). With one (Mobile.LocalMove):
// a Turn child first, then Mobile.SetCenterPosition each tick.
class DragActivity : public Activity
{
public:
    DragActivity(WPos start, WPos end, int length) : start_(start), end_(end), length_(length), ticks_(0), facing_(-1) { isInterruptible_ = false; }
    DragActivity(WPos start, WPos end, int length, int facing) : start_(start), end_(end), length_(length), ticks_(0), facing_(facing) { isInterruptible_ = false; }
    const char* Name() const { return "Drag"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    WPos start_, end_;
    int length_, ticks_;
    int facing_; // -1: the husk's Drag
};

// Mobile.LeaveProductionActivity (OpenRA.Mods.Common/Traits/Mobile.cs): a produced unit's creation
// activity: ReturnToCell, then an attack-move to each rally point cell (MoveTo(cell, 1, evaluateNearestMovableCell)).
class LeaveProductionActivity : public Activity
{
public:
    LeaveProductionActivity(int delay, const std::vector<CPos>& rally) : delay_(delay), rally_(rally) {}
    const char* Name() const { return "LeaveProductionActivity"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);

private:
    int delay_;
    std::vector<CPos> rally_;
};

// Mobile.ReturnToCellActivity: from the spawn point (CenterPositionInit) back into the cell grid.
class ReturnToCellActivity : public Activity
{
public:
    ReturnToCellActivity(int delay, bool recalculateSubCell) : delay_(delay), recalculateSubCell_(recalculateSubCell) { isInterruptible_ = false; }
    const char* Name() const { return "ReturnToCellActivity"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int delay_;
    bool recalculateSubCell_;
};

// OpenRA.Game/Activities/CallFunc.cs: calls a Lua function (a registry reference of the mission
// script) with the actor, once. noArgs: OpenRA.Mods.Common/Scripting/CallLuaFunc.cs (actor.CallFunc:
// no arguments; a canceled one disposes its function).
class CallFuncActivity : public Activity
{
public:
    explicit CallFuncActivity(int ref, bool noArgs = false) : ref_(ref), noArgs_(noArgs), released_(false) {}
    const char* Name() const { return noArgs_ ? "CallLuaFunc" : "CallFunc"; }
    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false);

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int ref_;
    bool noArgs_, released_;
};

// OpenRA.Mods.Common/Activities/Move/AttackMoveActivity.cs with Hunt's move: MoveWithinRange(
// Target.FromCell(target actor's Location, read when the move is created), 2 cells); or with
// mobile.MoveTo(cell, closeEnough, evaluateNearestMovableCell: true) (the script's AttackMove, a produced
// unit's rally point). No assault move. The attack-move condition it grants (OnFirstRun .. OnLastRun)
// turns off the priorities PackBuilder marked (GrantCondition@IGNORECREEPS for the campaign bot:
// AutoTargetPriority@CREEPS, i.e. sandworms).
class AttackMoveActivity : public Activity
{
public:
    AttackMoveActivity(SimWorld& w, SimActor& self, int huntTarget);
    AttackMoveActivity(SimWorld& w, SimActor& self, CPos cell, int closeEnough, bool evaluateNearestMovableCell = true);
    // Guard.GuardTarget: new AttackMoveActivity(self, () => move.MoveFollow(self, target, WDist.Zero, range))
    AttackMoveActivity(SimWorld& w, SimActor& self, const SimTarget& guardTarget, int guardRange);
    const char* Name() const { return "AttackMoveActivity"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    void OnLastRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    Activity* GetMove(SimWorld& w, SimActor& self);

    int huntTarget_;     // -1: the cell move
    SimTarget guardTarget_; // Guard: FollowActivity (guardRange_ >= 0)
    int guardRange_;
    CPos cell_;
    int closeEnough_;
    bool evaluateNearest_;
    bool hasAttackMove_; // AttackMove && AutoTarget traits
    bool runningMoveActivity_;
    bool token_;         // the AttackMoveCondition granted (OnFirstRun .. OnLastRun)
};

// OpenRA.Mods.Common/Activities/Hunt.cs
class HuntActivity : public Activity
{
public:
    HuntActivity() {}
    const char* Name() const { return "Hunt"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);
};

} // namespace openra_port

#endif
