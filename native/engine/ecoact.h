// engine/ecoact.h -- plan P6 activities (aircraft.cpp, harvest.cpp), ported from
//   OpenRA.Mods.Common/Activities/Wait.cs, RemoveSelf.cs, DeliverUnit.cs (+ ReleaseUnit),
//   Activities/Air/Fly.cs, Land.cs, TakeOff.cs,
//   Activities/FindAndDeliverResources.cs, HarvestResource.cs, MoveToDock.cs, GenericDockSequence.cs,
//   Activities/Move/MoveOnto.cs + MoveOntoAndTurn.cs (MoveAdjacentTo), Move/MoveCooldownHelper.cs.
// Same scheduler as activity.h; targets are terrain positions or the dock host actor.
#ifndef OPENRA_NATIVE_ENGINE_ECOACT_H
#define OPENRA_NATIVE_ENGINE_ECOACT_H

#include <vector>

#include "activity.h"

namespace openra_port {

class WaitActivity : public Activity
{
public:
    WaitActivity(int period, bool interruptible) : remaining_(period) { isInterruptible_ = interruptible; }
    const char* Name() const { return "Wait"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int remaining_;
};

// Activities/Transform.cs (Transforms.GetTransformActivity: no make animation, no building, not an
// aircraft -- PackBuilder): OnFirstRun turns to Facing, Tick queues DoTransform's frame end task (production.cpp).
class TransformActivity : public Activity
{
public:
    explicit TransformActivity(int facing) : facing_(facing) {}
    const char* Name() const { return "Transform"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    int facing_;
};

// ProductionProperties.Produce: new WaitFor(() => any Production trait produces the type) (production.cpp)
class ScriptProduceActivity : public Activity
{
public:
    explicit ScriptProduceActivity(int tmpl) : tmpl_(tmpl) {}
    const char* Name() const { return "WaitFor"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int tmpl_;
};

class RemoveSelfActivity : public Activity
{
public:
    const char* Name() const { return "RemoveSelf"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);
};

// Fly(self, Target.FromPos(pos)) / Fly(self, target, minRange, maxRange): terrain targets only.
class FlyActivity : public Activity
{
public:
    FlyActivity(WPos target, int nearEnough, int minRange, int maxRange)
        : target_(target), nearEnough_(nearEnough), minRange_(minRange), maxRange_(maxRange), count_(0), head_(0)
    {
    }
    const char* Name() const { return "Fly"; }

    static void FlyTick(SimWorld& w, SimActor& self, WAngle desiredFacing, int desiredAltitude, const WVec& moveOverride,
                        bool idleTurn = false);
    static bool VerticalTakeOffOrLandTick(SimWorld& w, SimActor& self, WAngle desiredFacing, int desiredAltitude);

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    WPos target_;
    int nearEnough_, minRange_, maxRange_;
    WPos previous_[5]; // RingBuffer<WPos>(5)
    int count_, head_;
};

// OpenRA.Mods.Common/Activities/Air/FlyIdle.cs (idleTurn): circle at IdleSpeed for `ticks` ticks (the
// Land holding pattern), ticking the INotifyIdle traits (ScriptTriggers).
class FlyIdleActivity : public Activity
{
public:
    explicit FlyIdleActivity(int ticks) : remainingTicks_(ticks) {}
    const char* Name() const { return "FlyIdle"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int remainingTicks_;
};

class TakeOffActivity : public Activity
{
public:
    const char* Name() const { return "TakeOff"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);
};

// Land(self, Target.FromCell(cell), landRange) for a VTOL without a preferred facing.
class LandActivity : public Activity
{
public:
    LandActivity(CPos cell, int landRange) : target_(CenterOfCell(cell)), landRange_(landRange), landingInitiated_(false) {}
    const char* Name() const { return "Land"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    WPos target_;
    int landRange_;
    bool landingInitiated_;
};

// OpenRA.Mods.Common/Activities/UnloadCargo.cs (unloadAll, the destination = the transport's cell)
class UnloadCargoActivity : public Activity
{
public:
    explicit UnloadCargoActivity(int range) : range_(range), delayBetweenUnloads_(0), takeOffAfterUnload_(false) {}
    const char* Name() const { return "UnloadCargo"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    int range_, delayBetweenUnloads_;
    bool takeOffAfterUnload_;
};

class DeliverUnitActivity : public Activity
{
public:
    DeliverUnitActivity(CPos destination, int deliverRange) : destination_(destination), range_(deliverRange) {}
    const char* Name() const { return "DeliverUnit"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);

private:
    CPos destination_;
    int range_;
};

class ReleaseUnitActivity : public Activity
{
public:
    const char* Name() const { return "ReleaseUnit"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
};

// MoveCooldownHelper. Tick: -1 = null (carry on), 0 = false, 1 = true.
struct MoveCooldown
{
    bool retryIfDestinationBlocked, wasMoving, hasRunCooldown;
    int cooldownTicks;
    explicit MoveCooldown(bool retry) : retryIfDestinationBlocked(retry), wasMoving(false), hasRunCooldown(false), cooldownTicks(0) {}
    void NotifyMoveQueued() { wasMoving = true; }
    int Tick(SimWorld& w, SimActor& self);
};

class FindAndDeliverResourcesActivity : public Activity
{
public:
    FindAndDeliverResourcesActivity()
        : hasLastHarvested_(false), lastHarvested_(CPos::Make(0, 0, 0)), hasDeliveredLoad_(false), hasHarvestedCell_(false),
          hasWaited_(false), lastSearchFailed_(false), cooldown_(true)
    {
    }
    const char* Name() const { return "FindAndDeliverResources"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    bool ClosestHarvestablePos(SimWorld& w, SimActor& self, CPos* out);

    bool hasLastHarvested_;
    CPos lastHarvested_;
    bool hasDeliveredLoad_, hasHarvestedCell_, hasWaited_, lastSearchFailed_;
    MoveCooldown cooldown_;
};

class HarvestResourceActivity : public Activity
{
public:
    explicit HarvestResourceActivity(CPos cell) : cell_(cell), cooldown_(false) {}
    const char* Name() const { return "HarvestResource"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    CPos cell_;
    MoveCooldown cooldown_;
};

class MoveToDockActivity : public Activity
{
public:
    MoveToDockActivity() : host_(-1), cooldown_(true) {}
    const char* Name() const { return "MoveToDock"; }
    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false);

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int host_;
    MoveCooldown cooldown_;
};

class GenericDockSequenceActivity : public Activity
{
public:
    enum { WAIT, DRAG, DOCK, LOOP, UNDOCK, COMPLETE };
    GenericDockSequenceActivity(SimWorld& w, SimActor& self, int host, int dockWait);
    const char* Name() const { return "GenericDockSequence"; }
    int state;

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int host_;
    bool dockInitiated_;
};

// MoveOntoAndTurn(self, Target.FromActor(host), offset, facing) (MoveOnto : MoveAdjacentTo).
class MoveOntoAndTurnActivity : public Activity, public MovePathProvider
{
public:
    MoveOntoAndTurnActivity(SimWorld& w, int host, const WVec& offset, WAngle facing);
    const char* Name() const { return "MoveOntoAndTurn"; }
    bool CalculatePath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* path);

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    bool MoveOntoTick(SimWorld& w, SimActor& self);

    int host_;
    WVec offset_;
    WAngle facing_;
    CPos location_; // lastVisibleTargetLocation
};

} // namespace openra_port

#endif
