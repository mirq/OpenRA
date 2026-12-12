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

// Activities/Air/FallToEarth.cs (FallsToEarth.Created queues it): a plane's husk spins (a SharedRandom +-1 drawn in
// the constructor unless MaximumSpinSpeed is 0), flies on (Moves) and sinks by Velocity; on the ground its Explosion
// weapon hits and it kills itself.
class FallToEarthActivity : public Activity
{
public:
    FallToEarthActivity(SimWorld& w, const SimActor& self);
    const char* Name() const { return "FallToEarth"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int acceleration_, spin_;
};

// Activities/Air/DeliverBulkOrder.cs (starport.cpp): land on the starport, unload the order through its exits.
class DeliverBulkOrderActivity : public Activity
{
public:
    DeliverBulkOrderActivity(int producer, int player, int queue) : producer_(producer), player_(player), queue_(queue), delayBetweenUnloads_(0) {}
    const char* Name() const { return "DeliverBulkOrder"; }
    int Producer() const { return producer_; } // package A: read-only (WithDeliveryOverlay)

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);
    void OnLastRun(SimWorld& w, SimActor& self);

private:
    int producer_, player_, queue_, delayBetweenUnloads_;
};

// Activities/Air/FlyOffMap.cs with a target cell (Fly, then FlyForward until 25 ticks off the map).
class FlyOffMapActivity : public Activity
{
public:
    explicit FlyOffMapActivity(CPos target) : target_(target), endingDelay_(25) { childHasPriority_ = false; }
    const char* Name() const { return "FlyOffMap"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    CPos target_;
    int endingDelay_;
};

// Activities/Air/FlyForward.cs (no tick limit, no distance): fly on at cruise altitude until cancelled.
class FlyForwardActivity : public Activity
{
public:
    const char* Name() const { return "FlyForward"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);
};

// Fly(self, Target.FromPos(pos)) / Fly(self, target, minRange, maxRange): terrain targets only.
class FlyActivity : public Activity
{
public:
    FlyActivity(WPos target, int nearEnough, int minRange, int maxRange)
        : target_(target), nearEnough_(nearEnough), minRange_(minRange), maxRange_(maxRange), count_(0), head_(0), targetActor_(-1)
    {
    }
    // Fly(self, Target.FromActor(actor)): the target's CenterPosition each tick (its last one once it is gone).
    explicit FlyActivity(int targetActor)
        : target_(WPos::Make(0, 0, 0)), nearEnough_(0), minRange_(0), maxRange_(0), count_(0), head_(0), targetActor_(targetActor)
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
    int targetActor_;
};

// OpenRA.Mods.Common/Activities/Air/FlyIdle.cs (idleTurn): circle at IdleSpeed for `ticks` ticks (the
// Land holding pattern), ticking the INotifyIdle traits (ScriptTriggers).
class FlyIdleActivity : public Activity
{
public:
    explicit FlyIdleActivity(int ticks, bool idleTurn = true) : remainingTicks_(ticks), idleTurn_(idleTurn) {}
    const char* Name() const { return "FlyIdle"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int remainingTicks_;
    bool idleTurn_;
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
          hasWaited_(false), lastSearchFailed_(false), cooldown_(true), hasOrder_(false), order_(CPos::Make(0, 0, 0))
    {
    }
    // FindAndDeliverResources(self, orderLocation): an explicit "Harvest" order's (bot or player) cell.
    explicit FindAndDeliverResourcesActivity(CPos orderLocation)
        : hasLastHarvested_(false), lastHarvested_(CPos::Make(0, 0, 0)), hasDeliveredLoad_(false), hasHarvestedCell_(false),
          hasWaited_(false), lastSearchFailed_(false), cooldown_(true), hasOrder_(true), order_(orderLocation)
    {
    }
    const char* Name() const { return "FindAndDeliverResources"; }
    bool LastSearchFailed() const { return lastSearchFailed_; } // HarvesterBotModule.HarvestIfAble

protected:
    bool Tick(SimWorld& w, SimActor& self);
    void OnFirstRun(SimWorld& w, SimActor& self);

private:
    bool ClosestHarvestablePos(SimWorld& w, SimActor& self, CPos* out);

    bool hasLastHarvested_;
    CPos lastHarvested_;
    bool hasDeliveredLoad_, hasHarvestedCell_, hasWaited_, lastSearchFailed_;
    MoveCooldown cooldown_;
    bool hasOrder_;   // orderLocation != null
    CPos order_;
};

class HarvestResourceActivity : public Activity
{
public:
    explicit HarvestResourceActivity(CPos cell) : cell_(cell), cooldown_(false) {}
    const char* Name() const { return "HarvestResource"; }
    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false);

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    CPos cell_;
    MoveCooldown cooldown_;
};

class MoveToDockActivity : public Activity
{
public:
    MoveToDockActivity() : host_(-1), orderHost_(-1), forceEnter_(false), ignoreOccupancy_(false), cancelled_(false), cooldown_(true) {}
    // MoveToDock(self, dockHostActor, null, forceEnter, ignoreOccupancy): the "Dock" / "ForceDock" order's host.
    MoveToDockActivity(int hostActor, bool forceEnter, bool ignoreOccupancy)
        : host_(-1), orderHost_(hostActor), forceEnter_(forceEnter), ignoreOccupancy_(ignoreOccupancy), cancelled_(false), cooldown_(true) {}
    const char* Name() const { return "MoveToDock"; }
    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false);

protected:
    bool Tick(SimWorld& w, SimActor& self);
    void OnFirstRun(SimWorld& w, SimActor& self);

private:
    int host_;
    int orderHost_;
    bool forceEnter_, ignoreOccupancy_, cancelled_;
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
    // hasFacing false: Mobile.MoveOntoTarget(.., facing: null) (Resupply: no turn at the end)
    MoveOntoAndTurnActivity(SimWorld& w, int host, const WVec& offset, WAngle facing, bool hasFacing = true);
    const char* Name() const { return "MoveOntoAndTurn"; }
    bool CalculatePath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* path);

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    bool MoveOntoTick(SimWorld& w, SimActor& self);

    int host_;
    int hostGen_; // Target.FromActor(host): the generation it was taken at (an owner change invalidates it)
    WVec offset_;
    WAngle facing_;
    bool hasFacing_;
    CPos location_; // lastVisibleTargetLocation
};

// ------------------------------------------------------------------ Atreides 05 (engine/carryall.cpp)

// Aircraft.AssociateWithAirfieldActivity of a map aircraft (creationByMap, TakeOffOnCreation, no airfield below):
// OnFirstRun puts it at cruise altitude; Tick ends it.
class AircraftCreationActivity : public Activity
{
public:
    const char* Name() const { return "AssociateWithAirfieldActivity"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
};

// AutoCarryall.FerryUnit
class FerryUnitActivity : public Activity
{
public:
    explicit FerryUnitActivity(int cargo) : cargo_(cargo) {}
    const char* Name() const { return "FerryUnit"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    int cargo_;
};

// Activities/PickupUnit.cs (ChildHasPriority = false)
class PickupUnitActivity : public Activity
{
public:
    PickupUnitActivity(int cargo, int delay);
    const char* Name() const { return "PickupUnit"; }
    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false);

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);
    bool Tick(SimWorld& w, SimActor& self);

private:
    int cargo_, delay_;
    int state_; // 0 Intercept, 1 LockCarryable, 2 Pickup
    bool reserveFailed_;
};

// PickupUnit.AttachUnit
class AttachUnitActivity : public Activity
{
public:
    explicit AttachUnitActivity(int cargo) : cargo_(cargo) {}
    const char* Name() const { return "AttachUnit"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self);

private:
    int cargo_;
};

// Activities/Air/Land.cs with an actor target, an offset and a facing (PickupUnit): VTOL, landRange 0.
class LandOnActorActivity : public Activity
{
public:
    LandOnActorActivity(int target, WVec offset, int facing)
        : target_(target), offset_(offset), facing_(facing), landingInitiated_(false), lastPos_(WPos::Make(0, 0, 0)), gen_(-1) {}
    const char* Name() const { return "Land"; }

protected:
    bool Tick(SimWorld& w, SimActor& self);

private:
    int target_;
    WVec offset_;
    int facing_;
    bool landingInitiated_;
    WPos lastPos_;
    int gen_; // Target.FromActor's generation (taken on the first tick; an owner change invalidates the target)
};

} // namespace openra_port


#endif
