// engine/carryall.cpp -- Atreides 05: a player-owned carryall ferrying its owner's harvesters. Ported from
//   OpenRA.Mods.Common/Traits/AutoCarryall.cs (OnBecomingIdle, RequestTransportNotify, AutoReserveCarryable,
//   FindCarryableForTransport, FerryUnit), Traits/Carryall.cs (Tick, AttachCarryable, DetachCarryable,
//   ReserveCarryable, UnreserveCarryable, OffsetForCarryable), Traits/AutoCarryable.cs, Traits/Carryable.cs,
//   Traits/CarryableHarvester.cs, Activities/PickupUnit.cs (+ AttachUnit), Activities/Air/Land.cs (actor target),
//   Traits/Air/Aircraft.cs (OnBecomingIdle, AssociateWithAirfieldActivity).
// Scope (PackBuilder asserts it): one AutoCarryall per player, no AutoCarryCondition / CarryCondition, vertical
// carry offsets, the carryables' CarriedCondition / LockedCondition "notmobile" pausing Mobile.
#include "ecoact.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>

#include "../script/mission.h"
#include "log.h"
#include "simworld.h"

namespace openra_port {

namespace {
enum { CARRY_FREE = 0, CARRY_RESERVED = 1, CARRY_LOCKED = 2 };
enum { LOCK_SUCCESS = 0, LOCK_PENDING = 1, LOCK_FAILED = 2 };
}

// ------------------------------------------------------------------ Carryable / AutoCarryable

// AutoCarryable.IsValidAutoCarryDistance
bool SimWorld::ValidAutoCarryDistance(const Actor& self, CPos destination) const
{
    if (self.mobileType < 0)
        return false;
    const WVec d = WPos::Diff(CenterOfCell(destination), self.pos);
    const int64_t min = EcoOf(self).autoCarryMinDistance;
    if (d.HorizontalLengthSquared() >= min * min)
        return true;
    // || !Mobile.PathFinder.PathExistsForLocomotor(Locomotor, Location, destination) (BlockedByActor.None)
    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(self.mobileType)].locomotor)];
    return l.hpfNone == NULL || !l.hpfNone->PathExists(self.cell, destination);
}

// The "notmobile" condition (Carryable's carried / locked tokens): Mobile.TraitPaused / TraitResumed call
// ActorMap.UpdateOccupiedCells -- the Locomotor cell cache sees the new state at once.
void SimWorld::SetNotMobile(Actor& a, int delta)
{
    const bool was = MobilePaused(a);
    a.notMobile += delta;
    const bool now = MobilePaused(a);
    if (was != now && a.mobileType >= 0 && a.inWorld)
    {
        map_.SetKind(a.mapSlot, now ? NOT_MOBILE : (a.movementTypes & MT_HORIZONTAL) ? MOBILE_MOVING : MOBILE_STATIONARY);
        MobilePauseChanged(a);
    }
}

// Carryable.Reserve
bool SimWorld::CarryableReserve(Actor& cargo, int carrier)
{
    if (cargo.carryState != CARRY_FREE)
        return false;
    cargo.carryState = CARRY_RESERVED;
    cargo.carrier = carrier; // ReservedCondition "carryall-reserved": a decoration only
    return true;
}

// Carryable.UnReserve
void SimWorld::CarryableUnReserve(Actor& cargo)
{
    const bool locked = cargo.carryState == CARRY_LOCKED;
    cargo.carryState = CARRY_FREE;
    cargo.carrier = -1;
    if (locked)
        SetNotMobile(cargo, -1); // lockedToken
}

// AutoCarryable.MovementCancelled
void SimWorld::TransportMovementCancelled(Actor& self)
{
    if (!EcoOf(self).autoCarryable || self.carryState == CARRY_LOCKED)
        return;
    self.hasCarryDest = false;
    self.autoReserved = false;
}

// AutoCarryable.AutoReserve
bool SimWorld::CarryableAutoReserve(Actor& cargo, int carrier)
{
    if (cargo.carryState != CARRY_FREE || !cargo.hasCarryDest)
        return false;
    if (!ValidAutoCarryDistance(cargo, cargo.carryDest))
    {
        TransportMovementCancelled(cargo);
        return false;
    }
    if (CarryableReserve(cargo, carrier))
    {
        cargo.autoReserved = true;
        return true;
    }
    return false;
}

// AutoCarryable.LockForPickup, then Carryable.LockForPickup (no IDelayCarryallPickup: PackBuilder)
int SimWorld::LockForPickup(Actor& cargo, int carrier)
{
    if (cargo.carryState == CARRY_LOCKED && cargo.carrier != carrier)
        return LOCK_FAILED;
    if (cargo.autoReserved)
    {
        if (!cargo.hasCarryDest || !ValidAutoCarryDistance(cargo, cargo.carryDest))
        {
            TransportMovementCancelled(cargo);
            return LOCK_FAILED;
        }
        cargo.autoReserved = false;
    }
    if (cargo.mobileType >= 0 && !MobileCanStayInCell(cargo.cell))
        return LOCK_PENDING;
    if (cargo.carryState != CARRY_LOCKED)
    {
        cargo.carryState = CARRY_LOCKED;
        cargo.carrier = carrier;
        SetNotMobile(cargo, 1); // LockedCondition
    }
    // Mobile.IsMovingBetweenCells
    if (cargo.mobileType >= 0 && cargo.fromCell.bits != cargo.toCell.bits)
        return LOCK_PENDING;
    return LOCK_SUCCESS;
}

// AutoCarryable.RequestTransport (CarryableHarvester: MovingToResources / MovingToDock)
void SimWorld::RequestTransport(Actor& self, CPos destination)
{
    if (!EcoOf(self).autoCarryable)
        return;
    if (!ValidAutoCarryDistance(self, destination))
    {
        self.hasCarryDest = false;
        return;
    }
    self.hasCarryDest = true;
    self.carryDest = destination;
    if (self.carryState != CARRY_FREE)
        return;

    // The idle carriers of the owner (ActorsWithTrait order), OrderBy the squared cell distance (stable).
    std::vector<int> carriers;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& c = actors_[i];
        if (c.eco < 0 || EcoOf(c).carrierKind != 2 || c.cargo >= 0 || c.isDead || c.ownerIndex != self.ownerIndex || !c.inWorld)
            continue;
        carriers.push_back(int(i));
    }
    for (size_t i = 1; i < carriers.size(); ++i)
        for (size_t j = i; j > 0; --j)
        {
            const CVec a = CPosDiff(self.cell, actors_[size_t(carriers[j - 1])].cell);
            const CVec b = CPosDiff(self.cell, actors_[size_t(carriers[j])].cell);
            if (a.x * a.x + a.y * a.y <= b.x * b.x + b.y * b.y)
                break;
            std::swap(carriers[j - 1], carriers[j]);
        }
    for (size_t i = 0; i < carriers.size(); ++i)
        if (RequestTransportNotify(actors_[size_t(carriers[i])], self))
            return;
}

// ------------------------------------------------------------------ Carryall / AutoCarryall

// AutoCarryall.Busy: CurrentActivity != null && !(CurrentActivity is FlyIdle)
bool SimWorld::CarrierBusy(Actor& c)
{
    c.current = Activity::SkipDoneActivities(c.current);
    return c.current != NULL && strcmp(c.current->Name(), "FlyIdle") != 0;
}

// Carryall.UnreserveCarryable
void SimWorld::UnreserveCarryable(Actor& c)
{
    if (c.cargo >= 0)
    {
        Actor& cargo = actors_[size_t(c.cargo)];
        if (cargo.inWorld && !cargo.isDead && cargo.carrier == c.index)
            CarryableUnReserve(cargo);
    }
    c.cargo = -1;
    c.carrying = false;
}

// Carryall.ReserveCarryable
bool SimWorld::ReserveCarryable(Actor& c, Actor& cargo)
{
    if (c.cargo >= 0 && !c.carrying) // State == Reserved
        UnreserveCarryable(c);
    if (c.cargo >= 0 || !CarryableReserve(cargo, c.index))
        return false;
    c.cargo = cargo.index;
    c.carrying = false;
    return true;
}

// Carryall.OffsetForCarryable: Info.LocalOffset - the carryable's LocalOffset (vertical only: PackBuilder offsets)
WVec SimWorld::CarryOffset(const Actor& c, const Actor& cargo) const
{
    const WVec o = WVec::Make(EcoOf(c).carryallOffset.x - EcoOf(cargo).carryableOffset.x,
                              EcoOf(c).carryallOffset.y - EcoOf(cargo).carryableOffset.y,
                              EcoOf(c).carryallOffset.z - EcoOf(cargo).carryableOffset.z);
    if (o.x != 0 || o.y != 0)
    {
        LogLine("simworld: horizontal carryable offsets (not ported)");
        SimAbort();
    }
    return o;
}

// AutoCarryall.AutoReserveCarryable
bool SimWorld::AutoReserveCarryable(Actor& c, Actor& cargo)
{
    if (c.cargo >= 0 && !c.carrying) // State == Reserved
        UnreserveCarryable(c);
    if (c.cargo >= 0)
        return false;
    if (!EcoOf(cargo).autoCarryable || !CarryableAutoReserve(cargo, c.index))
        return false;
    c.cargo = cargo.index; // State = Reserved
    c.carrying = false;
    return true;
}

// AutoCarryall.RequestTransportNotify
bool SimWorld::RequestTransportNotify(Actor& c, Actor& cargo)
{
    if (CarrierBusy(c))
        return false;
    if (AutoReserveCarryable(c, cargo))
    {
        QueueActivity(c, false, Own(c, new FerryUnitActivity(cargo.index)));
        return true;
    }
    return false;
}

// Aircraft.OnBecomingIdle, then AutoCarryall.OnBecomingIdle (the carryall's INotifyBecomingIdle order).
void SimWorld::AircraftBecomingIdle(Actor& a)
{
    // RemoveSelf disposed it this tick (the script transport leaving the map): what OnBecomingIdle queues
    // never runs (Dispose at the frame end).
    if (a.disposing)
        return;
    const EcoInfo& e = EcoOf(a);
    if (e.idleBehavior != 0)
    {
        LogLine("simworld: %s idle with IdleBehavior %d (not ported)", a.type.c_str(), e.idleBehavior);
        SimAbort();
    }
    if (a.pos.z == LandAltitude(a))
    {
        if (!CanLand(a, a.cell, true))
            QueueActivity(a, true, Own(a, new TakeOffActivity())); // ReservedActor: never (no airfields)
    }
    else
        QueueActivity(a, true, Own(a, new FlyIdleActivity(-1)));
    if (e.carrierKind == 2)
        FindCarryableForTransport(a);
}

// AutoCarryall.IsBestAutoCarryallForCargo: ActorsHavingTrait<AutoCarryall>(c => !Busy(self) && c.EnableAutoCarry) --
// C# tests Busy(self), not c -- of the owner, in the world, ClosestToWithPathTo(cargo): aircraft always have a path,
// so the first (actor order) of the smallest squared CenterPosition distance.
bool SimWorld::IsBestAutoCarryallForCargo(Actor& c, const Actor& cargo)
{
    if (CarrierBusy(c))
        return false;
    int best = -1;
    int64_t bestD = 0;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& o = actors_[i];
        if (o.eco < 0 || EcoOf(o).carrierKind != 2 || o.ownerIndex != c.ownerIndex || !o.inWorld)
            continue;
        const int64_t d = WPos::Diff(o.pos, cargo.pos).LengthSquared();
        if (best < 0 || d < bestD)
        {
            best = int(i);
            bestD = d;
        }
    }
    return best == c.index;
}

// AutoCarryall.FindCarryableForTransport
void SimWorld::FindCarryableForTransport(Actor& c)
{
    if (!c.inWorld)
        return;
    std::vector<int> wants;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& p = actors_[i];
        if (p.eco < 0 || !EcoOf(p).autoCarryable || p.ownerIndex != c.ownerIndex || p.isDead)
            continue;
        if (p.carryState != CARRY_FREE || !p.hasCarryDest)
            continue;
        if (Activity::SkipDoneActivities(p.current) == NULL) // actor.IsIdle
            continue;
        wants.push_back(int(i));
    }
    for (size_t i = 1; i < wants.size(); ++i)
        for (size_t j = i; j > 0; --j)
        {
            const CVec a = CPosDiff(c.cell, actors_[size_t(wants[j - 1])].cell);
            const CVec b = CPosDiff(c.cell, actors_[size_t(wants[j])].cell);
            if (a.x * a.x + a.y * a.y <= b.x * b.x + b.y * b.y)
                break;
            std::swap(wants[j - 1], wants[j]);
        }
    for (size_t i = 0; i < wants.size(); ++i)
    {
        if (IsBestAutoCarryallForCargo(c, actors_[size_t(wants[i])]) && AutoReserveCarryable(c, actors_[size_t(wants[i])]))
        {
            QueueActivity(c, false, Own(c, new FerryUnitActivity(wants[i])));
            break;
        }
    }
}

// Carryall.Tick: the cargo may be killed in the same tick as, but after it was attached.
void SimWorld::AircraftTick(Actor& a)
{
    if (CombatOf(a).falls && a.cruising && a.inWorld)
    {
        // shortcut: Aircraft.Repulse (Repulsable: a falling husk exactly at its CruiseAltitude); port it when a fixture gets there
        LogLine("simworld: a falling aircraft husk at cruise altitude (repulsion not ported)");
        SimAbort();
    }
    if (a.carrying && (a.cargo < 0 || actors_[size_t(a.cargo)].isDead || actors_[size_t(a.cargo)].disposing))
        DetachCarryable(a);
}

// Carryall.DetachCarryable (CarryCondition / CarryableConditions: none, PackBuilder)
void SimWorld::DetachCarryable(Actor& c)
{
    UnreserveCarryable(c);
}

// PickupUnit.AttachUnit's frame end task: World.Remove(cargo), Carryable.Attached, Carryall.AttachCarryable.
void SimWorld::AttachUnitTask(int carrier, int cargoIndex)
{
    Actor& cargo = actors_[size_t(cargoIndex)];
    // World.Remove (not a death): ScriptTriggers, Mobile's influence, the ActorMap position, RevealsShroud; the
    // activities, dock reservations and the Mobile cells stay (the carried harvester resumes after the drop).
    BotIndexRemoved(cargoIndex);
    if (script_)
    {
        cargo.inWorld = false;
        script_->OnRemovedFromWorld(cargoIndex);
        cargo.inWorld = true;
    }
    RemoveInfluence(cargo);
    MapsRemovePosition(cargoIndex);
    ShroudRemovedFromWorld(cargo);
    cargo.inWorld = false;
    if (!cargo.carryAttached)
    {
        cargo.carryAttached = true;
        cargo.carrier = carrier;
        SetNotMobile(cargo, 1); // CarriedCondition
    }
    Actor& c = actors_[size_t(carrier)];
    if (c.carrying)
        return;
    c.cargo = cargoIndex;
    c.carrying = true;
    // CarryableOffset / landableTerrainTypes: LandAltitude and CanLand read them from the cargo.
}

// DeliverUnit.ReleaseUnit's frame end task, the carryable's side: Carryable.UnReserve, AutoCarryable.Detached.
void SimWorld::CarryableReleased(Actor& cargo)
{
    if (cargo.carryState != CARRY_FREE)
        CarryableUnReserve(cargo);
    if (cargo.carryAttached)
    {
        cargo.hasCarryDest = false; // AutoCarryable.Detached
        cargo.carryAttached = false;
        SetNotMobile(cargo, -1);
    }
}

// ------------------------------------------------------------------ activities

void AircraftCreationActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    const EcoInfo& e = w.EcoOf(self);
    if (!e.takeOffOnCreation || w.HasBuildingAt(self.cell)) // TryDock: GetActorBelow
    {
        LogLine("simworld: map aircraft %s on an airfield / without TakeOffOnCreation (not ported)", self.type.c_str());
        SimAbort();
    }
    w.SetAirPosition(self, WPos::Make(self.pos.x, self.pos.y, self.pos.z + e.cruiseAltitude));
}

void FerryUnitActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (self.cargo >= 0 && !w.ActorAt(self.cargo).isDead && !w.ActorAt(self.cargo).disposing)
        QueueChild(w.Own(self, new PickupUnitActivity(cargo_, 0)));
}

bool FerryUnitActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling() || self.cargo < 0 || w.ActorAt(self.cargo).isDead || w.ActorAt(self.cargo).disposing)
        return true;
    const SimActor& cargo = w.ActorAt(cargo_);
    const CPos destination = cargo.hasCarryDest ? cargo.carryDest : self.cell;
    QueueChild(w.Own(self, new DeliverUnitActivity(destination, w.EcoOf(self).dropRange)));
    return true;
}

PickupUnitActivity::PickupUnitActivity(int cargo, int delay)
    : cargo_(cargo), delay_(delay), state_(0), reserveFailed_(false)
{
    childHasPriority_ = false;
}

void PickupUnitActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    SimActor& cargo = w.ActorAt(cargo_);
    // AppearsFriendlyTo: the same owner here
    if (cargo.isDead || cargo.disposing || cargo.ownerIndex != self.ownerIndex)
    {
        reserveFailed_ = true;
        return;
    }
    if (w.ReserveCarryable(self, cargo))
    {
        QueueChild(w.Own(self, new FlyActivity(cargo_)));
        QueueChild(w.Own(self, new FlyIdleActivity(-1, false)));
    }
    else
        reserveFailed_ = true;
}

bool PickupUnitActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling() || reserveFailed_)
        return true;
    SimActor& cargo = w.ActorAt(cargo_);
    if (cargo.isDead || cargo.disposing || cargo.ownerIndex != self.ownerIndex || self.cargo != cargo_)
    {
        Cancel(w, self, true);
        return false;
    }

    // targetLockRange: 4 cells
    if (state_ == 0 && WPos::Diff(cargo.pos, self.pos).HorizontalLengthSquared() <= int64_t(4096) * 4096)
        state_ = 1;

    if (state_ == 1)
    {
        const int lock = w.LockForPickup(cargo, self.index);
        if (lock == 2)
        {
            Cancel(w, self, true);
            return false;
        }
        if (lock == 0)
        {
            if (ChildActivity() != NULL)
                ChildActivity()->Cancel(w, self);
            // -LocalToWorld(OffsetForCarryable rotated by the cargo's orientation): vertical offsets only
            const WVec offset = w.CarryOffset(self, cargo);
            QueueChild(w.Own(self, new LandOnActorActivity(cargo_, WVec::Make(-offset.x, -offset.y, -offset.z), cargo.facing)));
            if (delay_ > 0)
                QueueChild(w.Own(self, new WaitActivity(delay_, false)));
            QueueChild(w.Own(self, new AttachUnitActivity(cargo_)));
            QueueChild(w.Own(self, new TakeOffActivity()));
            state_ = 2;
        }
    }
    return TickChild(w, self) && state_ == 2;
}

void PickupUnitActivity::Cancel(SimWorld& w, SimActor& self, bool keepQueue)
{
    Activity::Cancel(w, self, keepQueue);
    if (!IsInterruptible())
        return;
    if (self.cargo >= 0 && !self.carrying) // State == Reserved
        w.UnreserveCarryable(self);
    if (ChildActivity() != NULL && strcmp(ChildActivity()->Name(), "TakeOff") == 0)
    {
        childHasPriority_ = true;
        return;
    }
    if (!self.landingCells.empty()) // Aircraft.HasInfluence
    {
        childHasPriority_ = true;
        QueueChild(w.Own(self, new TakeOffActivity()));
    }
}

void AttachUnitActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    const SimActor& cargo = w.ActorAt(cargo_);
    if (cargo.isDead || cargo.disposing || self.cargo != cargo_ || cargo.ownerIndex != self.ownerIndex) // IsDead: Disposed too
        return;
    w.QueueFrameTask(SimWorld::FT_ATTACH_UNIT, self.index, cargo_);
}

// Land.Tick with Target.FromActor(cargo), the offset and the desired facing (VTOL, landRange 0).
bool LandOnActorActivity::Tick(SimWorld& w, SimActor& self)
{
    const EcoInfo& e = w.EcoOf(self);
    const SimActor& t = w.ActorAt(target_);
    if (gen_ < 0)
        gen_ = t.generation;
    const bool valid = t.inWorld && !t.isDead && t.generation == gen_; // Target.Type != Invalid
    if (IsCanceling() || !valid)
    {
        if (landingInitiated_)
        {
            const int dat = self.pos.z;
            if (dat > w.LandAltitude(self) && dat < e.cruiseAltitude)
            {
                QueueChild(w.Own(self, new TakeOffActivity()));
                return false;
            }
            w.RemoveLandingInfluence(self);
        }
        return true;
    }

    const WPos targetPosition = WPos::Add(t.pos, offset_);
    const CPos landingCell = CellContaining(targetPosition);
    const WVec delta = WPos::Diff(self.pos, targetPosition);
    if (delta.HorizontalLengthSquared() == 0 && delta.z == w.LandAltitude(self))
        return true;

    if (WPos::Diff(self.pos, targetPosition).HorizontalLengthSquared() != 0)
    {
        QueueChild(w.Own(self, new FlyActivity(targetPosition, 0, 0, 0)));
        return false;
    }
    if (facing_ >= 0 && facing_ != self.facing) // Land without a facing (DeliverBulkOrder): no turn
    {
        QueueChild(w.Own(self, new TurnActivity(WAngle::Make(facing_))));
        return false;
    }

    if (!landingInitiated_)
    {
        if (!w.CanLand(self, landingCell, true, target_))
        {
            QueueChild(w.Own(self, new FlyIdleActivity(25)));
            w.NotifyBlocker(self, landingCell);
            return false;
        }
        w.AddLandingInfluence(self, landingCell);
        landingInitiated_ = true;
    }

    // Final descent: DistanceAboveTerrain(targetPosition) + LandAltitude (flat map)
    const int landAltitude = targetPosition.z + w.LandAltitude(self);
    if (FlyActivity::VerticalTakeOffOrLandTick(w, self, WAngle::Make(self.facing), landAltitude))
        return false;
    return true;
}

} // namespace openra_port
