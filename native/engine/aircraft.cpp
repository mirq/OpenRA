// engine/aircraft.cpp -- plan P6: the refinery's harvester delivery by carryall. Ported from
//   OpenRA.Mods.Common/Traits/Buildings/FreeActorWithDelivery.cs (DoDelivery, CreateActors),
//   Traits/Air/Aircraft.cs (FlyStep, SetPosition, LandAltitude, CanLand, FindLandingLocation,
//   AddInfluence / RemoveInfluence), Traits/Carryall.cs (offsets), Activities/DeliverUnit.cs,
//   Activities/Air/Fly.cs, Land.cs, TakeOff.cs, Activities/Wait.cs, RemoveSelf.cs,
//   OpenRA.Game/Map/Map.cs (ChooseClosestEdgeCell, ChooseRandomEdgeCell).
// Scope: a VTOL, sliding, non-repulsable carryall (PackBuilder refuses anything else), terrain
// targets, flat map (DistanceAboveTerrain = Z).
#include "ecoact.h"

#include <stdlib.h>

#include "log.h"
#include "moveact.h"
#include "movestep.h"
#include "simworld.h"

namespace openra_port {

namespace {
int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
int AbsI(int v) { return v < 0 ? -v : v; }
}

// ------------------------------------------------------------------ Wait / RemoveSelf

bool WaitActivity::Tick(SimWorld& w, SimActor& self)
{
    (void)w;
    (void)self;
    if (IsCanceling())
        return true;
    return remaining_-- == 0;
}

bool RemoveSelfActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;
    w.DisposeActor(self);
    Cancel(w, self);
    return true;
}

// ------------------------------------------------------------------ FallToEarth

FallToEarthActivity::FallToEarthActivity(SimWorld& w, const SimActor& self) : acceleration_(w.FallToEarthAcceleration(self)), spin_(0)
{
    isInterruptible_ = false;
}

bool FallToEarthActivity::Tick(SimWorld& w, SimActor& self)
{
    if (!w.FallToEarthTick(self, acceleration_, &spin_))
        return false;
    Cancel(w, self);
    return true;
}

// FallToEarth's constructor: SharedRandom.Next(2) * 2 - 1 unless MaximumSpinSpeed is 0.
int SimWorld::FallToEarthAcceleration(const Actor& a)
{
    return CombatOf(a).fallsMaxSpin != 0 ? sharedRandom_.Next(2) * 2 - 1 : 0;
}

// FallToEarth.Tick; true: it hit the ground (the Explosion, then self.Kill(self)).
bool SimWorld::FallToEarthTick(Actor& self, int acceleration, int* spin)
{
    const CombatInfo& c = CombatOf(self);
    if (self.pos.z <= 0) // Map.DistanceAboveTerrain on the flat map
    {
        if (c.fallsExplosion >= 0)
            WeaponImpact(c.fallsExplosion, self.pos, self.index); // Impact(Target.FromPos(CenterPosition), self)
        InflictDamage(self, self.index, c.maxHp, 0, true);       // Health.Kill: MaxHP, ignoring modifiers
        return true;
    }
    if (acceleration != 0)
    {
        if (c.fallsMaxSpin < 0 || AbsI(*spin) < c.fallsMaxSpin)
            *spin += 4 * acceleration;
        self.facing = (self.facing + *spin) & 1023; // Aircraft.Facing (a WAngle)
    }
    WVec move = c.fallsMoves ? FlyStep(self, WAngle::Make(self.facing)) : WVec::Make(0, 0, 0);
    move.z -= c.fallsVelocity;
    SetAirPosition(self, WPos::Add(self.pos, move));
    return false;
}

// ------------------------------------------------------------------ Aircraft

// Aircraft.FlyStep(MovementSpeed, facing): no speed modifiers on the carryall (PackBuilder).
WVec SimWorld::FlyStep(const Actor& a, WAngle facing) const
{
    const WVec dir = RotateYaw(WVec::Make(0, -1024, 0), facing);
    const int speed = EcoOf(a).airSpeed;
    return WVec::Make(speed * dir.x / 1024, speed * dir.y / 1024, speed * dir.z / 1024);
}

// Aircraft.LandAltitude: Info.LandAltitude minus the Carryall's IAircraftCenterPositionOffset.Z
// (LocalToWorld(CarryableOffset rotated): only its Z, PackBuilder offsets are vertical).
int SimWorld::LandAltitude(const Actor& a) const
{
    const EcoInfo& e = EcoOf(a);
    int offsetZ = 0;
    if (a.carrying && a.cargo >= 0)
        offsetZ = e.carryallOffset.z - EcoOf(actors_[size_t(a.cargo)]).carryableOffset.z;
    return e.landAltitude - offsetZ;
}

// Aircraft.SetPosition(self, WPos)
void SimWorld::SetAirPosition(Actor& a, WPos pos)
{
    const EcoInfo& e = EcoOf(a);
    a.pos = pos;
    a.cell = CellContaining(pos); // TopLeft
    if (!a.inWorld)
        return;
    MapsUpdatePosition(a); // World.UpdateMaps (only collects: its place among the steps is irrelevant)
    const int altitude = pos.z;
    if (!a.landingCells.empty() && altitude <= e.minAirborneAltitude && a.landingCells.size() == 1 &&
        a.landingCells[0].bits == a.cell.bits)
    {
        // LandingCells == [TopLeft]: removed and re-added, nothing changes.
    }
    const bool isAirborne = altitude >= e.minAirborneAltitude;
    if (isAirborne != a.airborne)
    {
        a.airborne = isAirborne;
        combat_[size_t(a.info)].targetTypes = a.airborne ? e.airTargetTypes : combat_[size_t(a.info)].landedTargetTypes; // (map aircraft: their own record)
    }
    a.cruising = altitude == e.cruiseAltitude;
    // FinishedMoving: crushing not modelled (nothing crushable under the carryall's landing cell).
}

// Aircraft.CanLand(cell, dockingActor: null, blockedByMobile)
bool SimWorld::CanLand(const Actor& a, CPos cell, bool blockedByMobile, int dockingActor) const
{
    if (!CanStayInCell(cell))
        return false;
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(cell, &ids, &subs);
    for (size_t i = 0; i < ids.size(); ++i)
    {
        if (ids[i] == a.mapSlot || (dockingActor >= 0 && ids[i] == actors_[size_t(dockingActor)].mapSlot))
            continue;
        const Actor& other = actors_[size_t(ids[i]) - 1];
        // Not blocked by an allied idle Mobile that could be nudged away.
        if (!blockedByMobile && Relationship(a.ownerIndex, other.ownerIndex) == 4 && other.mobileType >= 0 && other.current == NULL)
            continue;
        return false; // the Aircraft crushes nothing (Info.Crushes empty)
    }
    // Terrain type is ignored when docking with an actor (PickupUnit's Land on its cargo).
    if (dockingActor >= 0)
        return true;
    // Carryall.LandableTerrainTypes: the carried unit's locomotor's terrain types.
    if (a.carrying && a.cargo >= 0)
    {
        const Actor& cargo = actors_[size_t(a.cargo)];
        const int loco = mobileTypes_[size_t(cargo.mobileType)].locomotor;
        return locoTerrain_[size_t(loco)][terrain_[CellIndex(cell)]].speed > 0;
    }
    return (EcoOf(a).landableTerrain & (uint64_t(1) << terrain_[CellIndex(cell)])) != 0;
}

// Aircraft.FindLandingLocation: the cell, else the first landable cell of Map.FindTilesInCircle
// closer than the search distance (allied idle Mobiles do not block: they can be nudged).
bool SimWorld::FindLandingLocation(const Actor& a, CPos cell, int range, CPos* out) const
{
    if (CanLand(a, cell, false))
    {
        *out = cell;
        return true;
    }
    std::vector<CPos> tiles;
    FindTilesInAnnulus(cell, 0, (range + 1023) / 1024, &tiles);
    const WPos center = CenterOfCell(cell);
    for (size_t i = 0; i < tiles.size(); ++i)
    {
        if (!CanLand(a, tiles[i], false))
            continue;
        if (WPos::Diff(CenterOfCell(tiles[i]), center).LengthSquared() < int64_t(range) * range)
        {
            *out = tiles[i];
            return true;
        }
    }
    return false;
}

// FlyIdle.Tick
bool FlyIdleActivity::Tick(SimWorld& w, SimActor& self)
{
    if (remainingTicks_ == 0 || (NextActivity() != NULL && remainingTicks_ < 0))
        return true;
    if (IsCanceling()) // ForceLanding: never set here
        return true;
    if (remainingTicks_ > 0)
        remainingTicks_--;
    if (idleTurn_)
        w.AircraftTickIdle(self); // tickIdles: INotifyIdle (ScriptTriggers)
    // isIdleTurner (IdleSpeed > 0, or < 0 without CanHover): FlyStep(IdleMovementSpeed, Facing)
    const SimWorld::UnitInfo& u = w.UnitOf(self);
    const int speed = u.idleSpeed < 0 ? w.EcoOf(self).airSpeed : u.idleSpeed;
    if (u.idleSpeed > 0 || (u.idleSpeed < 0 && !w.EcoOf(self).canHover))
    {
        const WVec dir = RotateYaw(WVec::Make(0, -1024, 0), WAngle::Make(self.facing));
        const WVec move = WVec::Make(speed * dir.x / 1024, speed * dir.y / 1024, speed * dir.z / 1024);
        FlyActivity::FlyTick(w, self, WAngle::Make(self.facing + 256), w.EcoOf(self).cruiseAltitude, move, idleTurn_);
    }
    return false;
}

void SimWorld::AddLandingInfluence(Actor& a, CPos cell)
{
    a.landingCells.clear();
    a.landingCells.push_back(cell);
    if (a.inWorld)
    {
        map_.AddInfluence(a.mapSlot, cell, 0);
        PathCellUpdated(cell); // an aircraft on the ground is an immovable blocker (HierarchicalPathFinder.ActorIsBlocking)
    }
}

void SimWorld::RemoveLandingInfluence(Actor& a)
{
    if (a.inWorld)
        for (size_t c = 0; c < a.landingCells.size(); ++c)
        {
            map_.RemoveInfluence(a.mapSlot, a.landingCells[c]);
            PathCellUpdated(a.landingCells[c]);
        }
    a.landingCells.clear();
}

// Map.ChooseRandomEdgeCell(SharedRandom): AllEdgeCells.Random(rand)
CPos SimWorld::RandomEdgeCell()
{
    return edgeCells_[size_t(sharedRandom_.Next(int(edgeCells_.size())))];
}

// Aircraft.Tick: ForceLanding, movement types (no listener), Repulse (not repulsable): nothing
// that changes the simulation. Carryall.Tick: engine/carryall.cpp.

// DeliverUnit.ReleaseUnit.OnFirstRun
void SimWorld::ReleaseCargo(Actor& carrier)
{
    if (!carrier.carrying || carrier.cargo < 0)
        return;
    Actor& cargo = actors_[size_t(carrier.cargo)];
    const EcoInfo& e = EcoOf(carrier);
    const WVec offset = WVec::Make(e.carryallOffset.x - EcoOf(cargo).carryableOffset.x,
                                   e.carryallOffset.y - EcoOf(cargo).carryableOffset.y,
                                   e.carryallOffset.z - EcoOf(cargo).carryableOffset.z);
    if (offset.x != 0 || offset.y != 0)
    {
        LogLine("simworld: horizontal carryable offsets (not ported)");
        SimAbort();
    }
    const WPos target = WPos::Make(carrier.pos.x, carrier.pos.y, carrier.pos.z + offset.z);
    const CPos cell = CellContaining(target);
    // Mobile.SetPosition(cargo, cell, FullCell) while out of the world: no influence yet.
    const bool shares = locomotors_[size_t(mobileTypes_[size_t(cargo.mobileType)].locomotor)].sharesCell;
    const int sub = shares ? defaultSubCell_ : 0;
    if (cargo.fromCell.bits != cell.bits || cargo.toCell.bits != cell.bits || cargo.fromSub != sub || cargo.toSub != sub)
        cargo.isBlocking = false; // Mobile.SetLocation (Atreides 06b: a harvester nudged before its pickup)
    cargo.fromCell = cargo.toCell = cargo.cell = cell;
    cargo.fromSub = cargo.toSub = cargo.subCell = sub;
    cargo.pos = WPos::Add(CenterOfCell(cell), OffsetOfSubCell(sub));
    cargo.facing = carrier.facing;
    cargo.occupied.assign(1, cell); // Mobile.OccupiedCells (RevealsShroud's footprint once added)
    cargo.occupiedSubCell.assign(1, sub); // FinishedMoving crushes nothing: not IsInWorld yet
    QueueFrameTask(FT_RELEASE_CARGO, carrier.index, 0);
}

// FreeActorWithDelivery.DoDelivery (from INotifyCreated, before the refinery is added).
void SimWorld::DoDelivery(int refinery, const CPos* forcedEdge, int loadCarrier, int loadCargo)
{
    const EcoInfo e = EcoOf(actors_[size_t(refinery)]);
    const CPos location = actors_[size_t(refinery)].cell + e.deliveryOffset;
    const int owner = actors_[size_t(refinery)].ownerIndex;
    const CPos refCell = actors_[size_t(refinery)].cell;

    // CreateActors: the carrier at the closest edge cell, at cruise altitude, facing the refinery.
    CPos spawnCell = CPos::Make(e.spawnLocation.x, e.spawnLocation.y, 0);
    if (spawnCell.X() == 0 && spawnCell.Y() == 0)
    {
        // Map.ChooseClosestEdgeCell (rectangular flat map: projected = map coordinates)
        const int left = bounds_[0], top = bounds_[1], right = bounds_[0] + bounds_[2], bottom = bounds_[1] + bounds_[3];
        const int u = refCell.X(), v = refCell.Y();
        const int hb = u - left < bounds_[2] / 2 ? left : right;
        const int vb = v - top < bounds_[3] / 2 ? top : bottom;
        const int du = AbsI(hb - u), dv = AbsI(vb - v);
        spawnCell = du < dv ? CPos::Make(hb, v, 0) : CPos::Make(u, vb, 0);
    }
    const EcoInfo& carrierInfo = ecoInfo_[size_t(templateEcoBase_ + e.faCarrier)];
    const WPos spawn = WPos::Add(CenterOfCell(spawnCell), WVec::Make(0, 0, carrierInfo.cruiseAltitude));
    const int facing = FacingBetween(spawnCell, refCell, WAngle::Make(0)).angle;
    // A load delivery's actors are the pack's records (created while the map loaded: same state).
    const int carrier = loadCarrier >= 0 ? loadCarrier : CreateActor(e.faCarrier, owner, spawnCell, true, spawn, facing);
    const int cargo = loadCargo >= 0 ? loadCargo : CreateActor(e.faActor, owner, CPos::Make(0, 0, 0), false, WPos::Make(0, 0, 0), -1);
    if (loadCarrier >= 0)
    {
        // CreateActor's per-type state (economy.cpp) for the records: template index, the harvester's body.
        actors_[size_t(carrier)].tmpl = e.faCarrier;
        actors_[size_t(cargo)].tmpl = e.faActor;
        if (EcoOf(actors_[size_t(cargo)]).harvester)
            PlayBodyRepeating(actors_[size_t(cargo)]);
    }
    {
        // Harvester.Created: SearchOnCreation queues FindAndDeliverResources.
        Actor& c = actors_[size_t(cargo)];
        if (EcoOf(c).harvester)
            QueueActivity(c, true, Own(c, new FindAndDeliverResourcesActivity()));
    }

    // Carryable.Reserve, Carryall.AttachCarryable
    Actor& ca = actors_[size_t(carrier)];
    ca.carrying = true;
    ca.cargo = cargo;
    actors_[size_t(cargo)].carrier = carrier;
    actors_[size_t(cargo)].carryState = 1; // Carryable.Reserve (no Attached: the cargo is not "notmobile")
    QueueActivity(ca, true, Own(ca, new DeliverUnitActivity(location, e.deliveryRange)));
    const CPos edge = forcedEdge ? *forcedEdge : RandomEdgeCell();
    QueueActivity(ca, true, Own(ca, new FlyActivity(CenterOfCell(edge), 0, 0, 0)));
    QueueActivity(ca, true, Own(ca, new RemoveSelfActivity()));
    QueueFrameTask(FT_ADD_ACTOR, carrier, 0);
}

// ------------------------------------------------------------------ Fly

// Fly.FlyTick (no roll, no pitch: PackBuilder)
void FlyActivity::FlyTick(SimWorld& w, SimActor& self, WAngle desiredFacing, int desiredAltitude, const WVec& moveOverride,
                          bool idleTurn)
{
    const EcoInfo& e = w.EcoOf(self);
    const int dat = self.pos.z;
    WVec move = moveOverride;
    if (move.x == 0 && move.y == 0 && move.z == 0)
        move = e.canSlide ? w.FlyStep(self, desiredFacing) : w.FlyStep(self, WAngle::Make(self.facing));
    // Aircraft.GetTurnSpeed(idleTurn): IdleTurnSpeed ?? TurnSpeed (speed modifiers 100%)
    const WAngle turn = idleTurn && w.UnitOf(self).idleTurnSpeed >= 0 ? WAngle::Make(w.UnitOf(self).idleTurnSpeed) : w.AircraftTurnSpeed(self);
    self.facing = TickFacing(WAngle::Make(self.facing), desiredFacing, turn).angle;
    if (dat != desiredAltitude || move.z != 0)
    {
        const int maxDelta = move.HorizontalLength() * WAngle::Make(e.maximumPitch).Tan() / 1024;
        const int moveZ = move.z != 0 ? move.z : desiredAltitude - dat;
        move.z = Clamp(moveZ, -maxDelta, maxDelta);
    }
    w.SetAirPosition(self, WPos::Add(self.pos, move));
}

// Fly.VerticalTakeOffOrLandTick
bool FlyActivity::VerticalTakeOffOrLandTick(SimWorld& w, SimActor& self, WAngle desiredFacing, int desiredAltitude)
{
    self.facing = TickFacing(WAngle::Make(self.facing), desiredFacing, w.AircraftTurnSpeed(self)).angle;
    const int dat = self.pos.z;
    if (dat == desiredAltitude)
        return false;
    const int maxDelta = w.EcoOf(self).altitudeVelocity;
    const int deltaZ = Clamp(desiredAltitude - dat, -maxDelta, maxDelta);
    w.SetAirPosition(self, WPos::Add(self.pos, WVec::Make(0, 0, deltaZ)));
    return true;
}

bool FlyActivity::Tick(SimWorld& w, SimActor& self)
{
    const EcoInfo& e = w.EcoOf(self);
    const int dat = self.pos.z;
    const bool isLanded = dat <= w.LandAltitude(self);
    if (IsCanceling())
    {
        // CanHover (the frigate): return to cruise altitude first (IdleBehavior Land is never exported with it).
        if (e.canHover && e.idleBehavior != 1 && dat != e.cruiseAltitude)
        {
            if (isLanded)
                QueueChild(w.Own(self, new TakeOffActivity()));
            else
                VerticalTakeOffOrLandTick(w, self, WAngle::Make(self.facing), e.cruiseAltitude);
            return false;
        }
        return true;
    }
    else if (isLanded)
    {
        QueueChild(w.Own(self, new TakeOffActivity()));
        return false;
    }

    // target.Recalculate: an actor target follows its CenterPosition; once it is gone the last one
    // (lastVisibleTarget) stays the destination.
    if (targetActor_ >= 0)
    {
        const SimActor& t = w.ActorAt(targetActor_);
        if (t.inWorld && !t.isDead)
            target_ = t.pos;
    }

    const WPos pos = self.pos;
    const WVec delta = WPos::Diff(target_, pos);
    const int64_t hls = delta.HorizontalLengthSquared();
    const bool insideMaxRange = maxRange_ > 0 && hls <= int64_t(maxRange_) * maxRange_;
    const bool insideMinRange = minRange_ > 0 && hls <= int64_t(minRange_) * minRange_;
    if (insideMaxRange && !insideMinRange)
        return true;

    WAngle desiredFacing = WAngle::Make(self.facing);
    if (hls != 0)
    {
        const WAngle facing = delta.Yaw();
        const int diff = AbsI(facing.angle - desiredFacing.angle);
        const int deadzone = e.turnDeadzone;
        if (diff > deadzone && diff < 1024 - deadzone)
            desiredFacing = facing;
    }

    const WVec move = e.canSlide ? w.FlyStep(self, desiredFacing) : w.FlyStep(self, WAngle::Make(self.facing));
    if (insideMinRange)
    {
        if (e.canSlide)
            FlyTick(w, self, desiredFacing, e.cruiseAltitude, WVec::Make(-move.x, -move.y, -move.z));
        else
            FlyTick(w, self, WAngle::Make(desiredFacing.angle + 512), e.cruiseAltitude, move);
        return false;
    }

    // Blocked: moved less than 64 in the last five ticks and close enough.
    if (count_ == 5)
    {
        const WPos first = previous_[head_];
        const WPos last = previous_[(head_ + 4) % 5];
        if (WPos::Diff(first, last).LengthSquared() < 4096 && hls <= int64_t(nearEnough_) * nearEnough_)
            return true;
    }

    if (hls < move.HorizontalLengthSquared())
    {
        if (e.canSlide || e.vtol)
        {
            if (hls != 0)
                FlyTick(w, self, desiredFacing, dat, WVec::Make(delta.x, delta.y, 0));
            if (dat != e.cruiseAltitude)
            {
                VerticalTakeOffOrLandTick(w, self, WAngle::Make(self.facing), e.cruiseAltitude);
                return false;
            }
        }
        return true;
    }

    if (!e.canSlide)
    {
        // The minimal turn circle (CalculateTurnRadius(MovementSpeed, TurnSpeed)); keep flying away while the
        // target is inside it (the frigate).
        const int turnSpeed = w.AircraftTurnSpeed(self).angle;
        const int turnRadius = turnSpeed > 0 ? 180 * e.airSpeed / turnSpeed : 0;
        const int dir = WAngle::Make(self.facing - desiredFacing.angle).angle < 512 ? -1 : 1; // Util.GetTurnDirection
        const WAngle centerFacing = WAngle::Make(self.facing + dir * 256);
        WVec c = RotateYaw(WVec::Make(0, -1024, 0), centerFacing);
        c = WVec::Make(c.x * turnRadius / 1024, c.y * turnRadius / 1024, c.z * turnRadius / 1024);
        const WPos turnCenter = WPos::Add(self.pos, c);
        if (WPos::Diff(target_, turnCenter).HorizontalLengthSquared() < int64_t(turnRadius) * turnRadius)
            desiredFacing = WAngle::Make(self.facing);
    }

    // previousPositions.Add
    if (count_ < 5)
        previous_[(head_ + count_++) % 5] = self.pos;
    else
    {
        previous_[head_] = self.pos;
        head_ = (head_ + 1) % 5;
    }
    FlyTick(w, self, desiredFacing, e.cruiseAltitude, WVec::Make(0, 0, 0));
    return false;
}

// ------------------------------------------------------------------ TakeOff / Land

void TakeOffActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (self.landingCells.empty())
        return;
    w.RemoveLandingInfluence(self); // sounds and INotifyTakeOff: none with a simulation effect
}

bool TakeOffActivity::Tick(SimWorld& w, SimActor& self)
{
    const EcoInfo& e = w.EcoOf(self);
    if (self.pos.z < e.cruiseAltitude)
    {
        FlyActivity::VerticalTakeOffOrLandTick(w, self, WAngle::Make(self.facing), e.cruiseAltitude); // VTOL
        return false;
    }
    return true;
}

bool LandActivity::Tick(SimWorld& w, SimActor& self)
{
    const EcoInfo& e = w.EcoOf(self);
    if (IsCanceling())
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

    const WPos pos = self.pos;
    WPos targetPosition = target_;
    CPos landingCell = CellContaining(targetPosition);
    WVec delta = WPos::Diff(pos, targetPosition);
    if (delta.HorizontalLengthSquared() == 0 && delta.z == w.LandAltitude(self))
        return true;

    if (!landingInitiated_)
    {
        CPos newLocation;
        if (!w.FindLandingLocation(self, landingCell, landRange_, &newLocation))
        {
            // Cannot land so fly towards the last target location instead (Aircraft.MoveTo)
            QueueChild(w.Own(self, new FlyActivity(CenterOfCell(landingCell), 0, 0, 0)));
            return true;
        }
        if (newLocation.bits != landingCell.bits)
        {
            target_ = CenterOfCell(newLocation);
            targetPosition = target_;
            landingCell = CellContaining(targetPosition);
            delta = WPos::Diff(pos, targetPosition);
            if (delta.HorizontalLengthSquared() == 0 && delta.z == w.LandAltitude(self))
                return true;
        }
    }

    // VTOL: move above the landing location first (no preferred facing).
    if (WPos::Diff(pos, targetPosition).HorizontalLengthSquared() != 0)
    {
        QueueChild(w.Own(self, new FlyActivity(targetPosition, 0, 0, 0)));
        return false;
    }

    if (!landingInitiated_)
    {
        if (!w.CanLand(self, landingCell, true))
        {
            // Maintain holding pattern (VTOL: finishedApproach is not used).
            QueueChild(w.Own(self, new FlyIdleActivity(25)));
            w.NotifyBlocker(self, landingCell);
            return false;
        }
        w.AddLandingInfluence(self, landingCell); // INotifyLanding, EnteringCell: no listener
        landingInitiated_ = true;
    }

    const int landAltitude = w.LandAltitude(self); // DistanceAboveTerrain(target) is 0 on a flat map
    if (FlyActivity::VerticalTakeOffOrLandTick(w, self, WAngle::Make(self.facing), landAltitude))
        return false;
    return true;
}

// ------------------------------------------------------------------ DeliverUnit

void DeliverUnitActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (self.cargo < 0 || !self.carrying)
        return;
    QueueChild(w.Own(self, new LandActivity(destination_, range_)));
    QueueChild(w.Own(self, new WaitActivity(w.EcoOf(self).beforeUnloadDelay, false)));
    QueueChild(w.Own(self, new ReleaseUnitActivity()));
    QueueChild(w.Own(self, new TakeOffActivity()));
}

void ReleaseUnitActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    w.ReleaseCargo(self);
}

// ------------------------------------------------------------------ AirstrikePower (Traits/SupportPowers/AirstrikePower.cs)

// Map.DistanceToEdge: the projected map corners (rectangular cells) along dir from pos.
int SimWorld::DistanceToEdge(WPos pos, const WVec& dir) const
{
    const int left = bounds_[0] * 1024, top = bounds_[1] * 1024;
    const int right = (bounds_[0] + bounds_[2] - 1) * 1024 - 1, bottom = (bounds_[1] + bounds_[3]) * 1024 - 1;
    const int px = pos.x, py = pos.y - pos.z; // pos - (0, z, z)
    const int x = dir.x == 0 ? 0x7FFFFFFF : ((dir.x < 0 ? left : right) - px) / dir.x;
    const int y = dir.y == 0 ? 0x7FFFFFFF : ((dir.y < 0 ? top : bottom) - py) / dir.y;
    return (x < y ? x : y) * dir.Length();
}

// AirstrikePower.SendAirstrike: the squad is created now (returned to the script), added at the frame end.
void SimWorld::SendAirstrike(int actor, WPos target, int facing, std::vector<int>* aircraft)
{
    Actor& self = actors_[size_t(actor)];
    const CombatInfo& c = CombatOf(self);
    if (facing < 0)
        facing = 1024 * sharedRandom_.Next(c.asFacings) / c.asFacings;
    const WAngle yaw = WAngle::Make(facing);
    const WVec delta = RotateYaw(WVec::Make(0, -1024, 0), yaw);
    target = WPos::Add(target, WVec::Make(0, 0, c.asAltitude));
    const int startLen = DistanceToEdge(target, WVec::Make(-delta.x, -delta.y, -delta.z)) + c.asCordon;
    const int finishLen = DistanceToEdge(target, delta) + c.asCordon;
    const WPos startEdge = WPos::Add(target, WVec::Make(-(startLen * delta.x / 1024), -(startLen * delta.y / 1024), -(startLen * delta.z / 1024)));
    const WPos finishEdge = WPos::Add(target, WVec::Make(finishLen * delta.x / 1024, finishLen * delta.y / 1024, finishLen * delta.z / 1024));

    Airstrike s;
    s.source = actor;
    s.camera = -1;
    s.target = target;
    s.finishEdge = finishEdge;
    const int strike = int(airstrikes_.size());
    const WVec so = c.asOffset;
    for (int i = -c.asSquad / 2; i <= c.asSquad / 2; ++i)
    {
        if (i == 0 && (c.asSquad & 1) == 0)
            continue; // even-sized squads skip the lead plane
        // includes the 90 degree rotation between body and world coordinates
        const WVec spawnOffset = RotateYaw(WVec::Make(i * so.y, -AbsI(i) * so.x, 0), yaw);
        const WVec targetOffset = RotateYaw(WVec::Make(i * so.y, 0, 0), yaw);
        const WPos at = WPos::Add(startEdge, spawnOffset);
        const int idx = CreateActor(c.asUnit, self.ownerIndex, CellContaining(at), true, at, facing);
        Actor& a = actors_[size_t(idx)];
        a.strike = strike;
        a.bomberTarget = WPos::Add(target, targetOffset); // AttackBomber.SetTarget
        s.aircraft.push_back(idx);
        s.spawnOffsets.push_back(spawnOffset);
        s.inRange.push_back(0);
        if (aircraft)
            aircraft->push_back(idx);
    }
    airstrikes_.push_back(s);
    QueueFrameTask(FT_AIRSTRIKE_ADD, actor, strike);
}

// AttackBomber.Tick
void SimWorld::AttackBomberTick(Actor& a)
{
    const bool wasInAttackRange = a.inAttackRange;
    a.inAttackRange = false;
    if (a.inWorld)
    {
        // target - DistanceAboveTerrain(target): the ground under it (flat d2k terrain: z 0)
        const SimTarget t = SimTarget::FromPos(WPos::Make(a.bomberTarget.x, a.bomberTarget.y, 0));
        for (size_t k = 0; k < a.arms.size(); ++k)
        {
            if (!TargetInRange(t, a.pos, ArmWeapon(a, int(k)).range))
                continue;
            a.inAttackRange = true;
            CheckFireArm(a, int(k), t);
        }
    }
    if (a.strike < 0)
        return;
    Airstrike& s = airstrikes_[size_t(a.strike)];
    size_t j = 0;
    while (s.aircraft[j] != a.index)
        ++j;
    if (a.inAttackRange && !wasInAttackRange)
    {
        // OnEnterRange: the camera when the first plane enters the target area (RemoveBeacon: no sim effect)
        bool any = false;
        for (size_t k = 0; k < s.inRange.size(); ++k)
            any = any || s.inRange[k];
        if (CombatOf(actors_[size_t(s.source)]).asCamera >= 0 && s.camera < 0 && !any)
            QueueFrameTask(FT_AIRSTRIKE_CAMERA, s.source, a.strike);
        s.inRange[j] = 1;
    }
    if (!a.inAttackRange && wasInAttackRange)
    {
        // OnExitRange: the camera goes when the last plane leaves the target area
        s.inRange[j] = 0;
        bool any = false;
        for (size_t k = 0; k < s.inRange.size(); ++k)
            any = any || s.inRange[k];
        if (!any)
            AirstrikeRemoveCamera(s);
    }
}

// AirstrikePower.RemoveCamera: Wait(CameraRemoveDelay), RemoveSelf
void SimWorld::AirstrikeRemoveCamera(Airstrike& s)
{
    if (s.camera < 0)
        return;
    Actor& cam = actors_[size_t(s.camera)];
    QueueActivity(cam, true, Own(cam, new WaitActivity(CombatOf(actors_[size_t(s.source)]).asCameraDelay, true)));
    QueueActivity(cam, true, Own(cam, new RemoveSelfActivity()));
}

// The airstrike's OnRemovedFromWorld (shot down or at the map's edge): once every plane is out of the world
void SimWorld::AirstrikeRemoved(Actor& a)
{
    Airstrike& s = airstrikes_[size_t(a.strike)];
    bool allOut = true;
    for (size_t k = 0; k < s.aircraft.size(); ++k)
    {
        if (s.aircraft[k] == a.index)
            s.inRange[k] = 0;
        allOut = allOut && !actors_[size_t(s.aircraft[k])].inWorld;
    }
    if (allOut)
        AirstrikeRemoveCamera(s);
}

} // namespace openra_port
