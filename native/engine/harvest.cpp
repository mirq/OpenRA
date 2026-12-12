// engine/harvest.cpp -- plan P6: the harvester loop. Ported from
//   OpenRA.Mods.Common/Traits/Harvester.cs (AddResource, OnDockStarted/Tick/Completed, CanDockAt,
//   GetSpeedModifier: simworld.cpp), StoresResources.cs, DockClientManager.cs (ReserveHost,
//   UnreserveHost, LastReservedHost, ClosestDock + DockExts.ClosestDock), DockHost.cs (Reserve,
//   QueueMoveActivity, QueueDockActivity), Refinery.cs (AcceptResources),
//   Render/WithDockingAnimation.cs + WithSpriteBody.cs (the body animation that gates docking),
//   Activities/FindAndDeliverResources.cs, HarvestResource.cs, MoveToDock.cs, GenericDockSequence.cs,
//   Move/MoveOnto.cs, Move/MoveOntoAndTurn.cs, Move/MoveAdjacentTo.cs, Move/MoveCooldownHelper.cs,
//   World/ResourceClaimLayer.cs (its claims never block: TryClaimCell never adds the claimer).
#include "ecoact.h"

#include <stdlib.h>

#include "hpf.h"
#include "log.h"
#include "movestep.h"
#include "simworld.h"

#include <string.h>

namespace openra_port {

namespace {
enum { BODY_DOCK = 1, BODY_UNDOCK = 2 };

// Util.QuantizeFacing
WAngle Quantize(WAngle facing, int facings)
{
    const int step = 1024 / facings;
    const int a = (facing.angle + step / 2) & 1023;
    return WAngle::Make(a / step * step);
}
}

// ------------------------------------------------------------------ MoveCooldownHelper

int MoveCooldown::Tick(SimWorld& w, SimActor& self)
{
    if (!wasMoving)
        return -1;
    if (!hasRunCooldown)
    {
        if (self.mobileType < 0 || self.moveResult == SimWorld::MOVE_CANCELED || self.moveResult == SimWorld::MOVE_REACHED)
        {
            wasMoving = false;
            return -1;
        }
        if (!retryIfDestinationBlocked && self.moveResult == SimWorld::MOVE_BLOCKED)
            return 1;
        hasRunCooldown = true;
        cooldownTicks = w.SharedRandom().Next(20, 31);
        return 0;
    }
    else if (self.isBlocking)
        return -1;
    if (cooldownTicks > 0)
        cooldownTicks--;
    if (cooldownTicks <= 0)
    {
        hasRunCooldown = false;
        wasMoving = false;
    }
    return 0;
}

// ------------------------------------------------------------------ harvester state

bool SimWorld::HarvIsFull(const Actor& a) const { return a.harvContents >= EcoOf(a).harvCapacity; }

// Harvester.AddResource -> StoresResources.AddResource(type, 1)
void SimWorld::HarvesterAddResource(Actor& a)
{
    if (a.harvContents < EcoOf(a).harvCapacity)
        a.harvContents++;
    // UpdateCondition: harvester-empty only gates death effects (not modelled)
}

// WithSpriteBody.PlayCustomAnimation(dock, after) with the harvester's dock sequence.
void SimWorld::PlayBodyThen(Actor& a, Activity* after, int kind)
{
    const EcoInfo& e = EcoOf(a);
    a.body.hasTickFunc = true;
    a.body.then = true;
    a.body.frame = 0;
    a.body.length = e.dockSeqLength;
    a.body.tick = e.dockSeqTick;
    a.body.timeUntilNextFrame = e.dockSeqTick;
    a.bodyAfter = after;
    a.bodyAfterKind = kind;
}

void SimWorld::PlayBodyRepeating(Actor& a)
{
    a.body.hasTickFunc = true;
    a.body.then = false;
    a.bodyAfter = NULL;
    a.bodyAfterKind = 0;
}

// RenderSprites.Tick -> Animation.Tick(40) of the body; PlayThen calls back on its last frame.
void SimWorld::BodyAnimTick(Actor& a)
{
    SimAnimation& an = a.body;
    if (!an.then || !an.hasTickFunc)
        return;
    an.timeUntilNextFrame -= 40;
    while (an.timeUntilNextFrame <= 0)
    {
        ++an.frame;
        if (an.frame >= an.length)
        {
            an.frame = an.length - 1;
            an.hasTickFunc = false;
            Activity* after = a.bodyAfter;
            const int kind = a.bodyAfterKind;
            PlayBodyRepeating(a); // CancelCustomAnimation (then dock-loop for a dock: repeating too)
            if (kind == BODY_MAKE)
            {
                QueueFrameTask(FT_MAKE_DONE, a.index, 0); // WithMakeAnimation: the frame end RevokeCondition
                return;
            }
            if (kind == BODY_SELL)
            {
                QueueFrameTask(FT_SELL_REVERSED, a.index, 0); // WithMakeAnimation.Reverse: the frame end task
                return;
            }
            bool alive = false;
            for (size_t i = 0; i < a.activities.size(); ++i)
                if (a.activities[i] == after)
                    alive = true;
            if (alive && kind == BODY_DOCK)
                static_cast<GenericDockSequenceActivity*>(after)->state = GenericDockSequenceActivity::LOOP;
            else if (alive && kind == BODY_UNDOCK)
                static_cast<GenericDockSequenceActivity*>(after)->state = GenericDockSequenceActivity::COMPLETE;
            return;
        }
        an.timeUntilNextFrame += an.tick;
    }
}

// ------------------------------------------------------------------ docks

WPos SimWorld::DockPosition(const Actor& host) const { return WPos::Add(host.pos, EcoOf(host).dockOffset); }

bool SimWorld::HostEnabled(const Actor& host) const { return host.inWorld && !host.isDead && !host.disposing && !host.preventDock; }

// Harvester.CanDockAt (DockClientBase.CanDockAt + the owner check) with DockHost.IsDockingPossible.
bool SimWorld::CanDockAt(const Actor& client, const Actor& host, bool ignoreOccupancy, bool forceEnter) const
{
    if (!EcoOf(host).refinery || (!forceEnter && HarvIsEmpty(client))) // CanDock: forceEnter false needs a load
        return false;
    bool reserved = false;
    for (size_t i = 0; i < host.dockReservations.size(); ++i)
        if (host.dockReservations[i] == client.index)
            reserved = true;
    if (!(ignoreOccupancy || int(host.dockReservations.size()) < EcoOf(host).dockMaxQueue || reserved))
        return false;
    return client.ownerIndex == host.ownerIndex ||
        (ignoreOccupancy && Relationship(client.ownerIndex, host.ownerIndex) == 4);
}

namespace {

// DockExts.ClosestDock's customCost: a dock cell costs its host's ReservationCount * the client's
// OccupancyCostModifier (prefer docks with less occupancy); every other cell 0.
class DockOccupancyCost : public PathCellCallback
{
public:
    DockOccupancyCost(const std::vector<CPos>& cells, const std::vector<int>& costs) : cells_(cells), costs_(costs) {}
    bool IsTarget(CPos cell) { (void)cell; return false; }
    int32_t CustomCost(CPos cell)
    {
        for (size_t k = 0; k < cells_.size(); ++k)
            if (cells_[k].bits == cell.bits)
                return costs_[k];
        return 0;
    }

private:
    const std::vector<CPos>& cells_;
    const std::vector<int>& costs_;
};

} // namespace

// DockClientManager.ClosestDock(null) -> DockExts.ClosestDock for a Mobile client: a path search
// from every dock cell (AggregateBy: the last host of a cell) to the client, each dock costing its
// occupancy.
int SimWorld::ClosestDock(Actor& client, bool ignoreOccupancy, bool forceEnter)
{
    std::vector<int> hosts;
    std::vector<CPos> cells;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& h = actors_[i];
        if (!h.inWorld || h.eco < 0 || !EcoOf(h).refinery || !CanDockAt(client, h, ignoreOccupancy, forceEnter))
            continue;
        const CPos c = CellContaining(DockPosition(h));
        bool dup = false;
        for (size_t k = 0; k < cells.size(); ++k)
            if (cells[k].bits == c.bits)
            {
                hosts[k] = int(i); // AggregateBy keeps the last dock of a cell
                dup = true;
            }
        if (!dup)
        {
            hosts.push_back(int(i));
            cells.push_back(c);
        }
    }
    if (cells.empty())
        return -1;
    std::vector<int> costs;
    for (size_t k = 0; k < hosts.size(); ++k)
        costs.push_back(int(actors_[size_t(hosts[k])].dockReservations.size()) * UnitOf(client).occupancyCostModifier);
    DockOccupancyCost custom(cells, costs);
    const std::vector<CPos> path = FindPathToTargetCells(client, client.cell, cells, BLOCK_NONE, &custom);
    if (path.empty())
        return -1;
    for (size_t k = 0; k < cells.size(); ++k)
        if (cells[k].bits == path[0].bits)
            return hosts[k];
    return -1;
}

bool SimWorld::ReserveHost(Actor& client, int host)
{
    if (host < 0)
        return false;
    if (client.reservedHost == host)
        return true;
    UnreserveHost(client);
    Actor& h = actors_[size_t(host)];
    // DockHost.Reserve
    for (size_t i = 0; i < h.dockReservations.size(); ++i)
        if (h.dockReservations[i] == client.index)
            return false;
    if (int(h.dockReservations.size()) >= EcoOf(h).dockMaxQueue)
        return false;
    h.dockReservations.push_back(client.index);
    client.reservedHost = host;
    client.lastReservedHost = -1;
    return true;
}

void SimWorld::UnreserveHost(Actor& client)
{
    if (client.reservedHost < 0)
        return;
    const int host = client.reservedHost;
    client.lastReservedHost = host;
    client.reservedHost = -1;
    std::vector<int>& r = actors_[size_t(host)].dockReservations; // DockHost.Unreserve
    for (size_t i = 0; i < r.size(); ++i)
        if (r[i] == client.index)
        {
            r.erase(r.begin() + long(i));
            break;
        }
}

int SimWorld::LastReservedHost(Actor& client)
{
    if (client.lastReservedHost >= 0)
    {
        if (!HostEnabled(actors_[size_t(client.lastReservedHost)]))
            client.lastReservedHost = -1;
        else
            return client.lastReservedHost;
    }
    return client.reservedHost;
}

// Harvester.OnDockTick with Refinery.AcceptResources (UseStorage, no value modifiers: PackBuilder).
bool SimWorld::OnDockTick(Actor& client, Actor& host)
{
    const EcoInfo& e = EcoOf(client);
    if (--client.unloadTicks > 0)
        return false;
    if (client.harvContents > 0)
    {
        int count = client.harvContents < e.baleUnloadAmount ? client.harvContents : e.baleUnloadAmount;
        EcoPlayer& p = players_[size_t(host.ownerIndex)];
        int value = count * resourceValue_;
        const int storageLimit = p.capacity - p.resources > 0 ? p.capacity - p.resources : 0;
        while (value > storageLimit)
            value = --count * resourceValue_;
        GiveResources(host.ownerIndex, value);
        if (count != 0)
        {
            client.harvContents -= count;
            client.unloadTicks = e.baleUnloadDelay;
            return false;
        }
    }
    return HarvIsEmpty(client);
}

void SimWorld::OnDockCompleted(Actor& client, Actor& host)
{
    host.dockedClient = -1; // DockHost.OnDockCompleted
    // Harvester.OnDockCompleted: after having docked make sure FindAndDeliverResources is running -- also when the docking was
    // ordered ("Dock": the bot's MoveToDock is the current activity, no next one)
    if (client.current == NULL || (strcmp(client.current->Name(), "FindAndDeliverResources") != 0 && client.current->NextActivity() == NULL))
        QueueActivity(client, true, Own(client, new FindAndDeliverResourcesActivity()));
    UnreserveHost(client); // DockClientManager.OnDockCompleted
}

// ------------------------------------------------------------------ the resource search

namespace {
// FindAndDeliverResources.ClosestHarvestablePos's predicate and custom cost.
class HarvestSearch : public PathCellCallback
{
public:
    SimWorld* w;
    CPos from;
    int radiusSquared;
    bool hasDock;
    WPos dockPos, harvPos;
    int penalty;

    bool IsTarget(CPos c) { return w->CanHarvestCell(c); }
    int32_t CustomCost(CPos loc)
    {
        const int dx = loc.X() - from.X(), dy = loc.Y() - from.Y();
        if (dx * dx + dy * dy > radiusSquared)
            return kPathCostForInvalidPath;
        if (hasDock && penalty > 0 && w->CanHarvestCell(loc))
        {
            const WPos pos = CenterOfCell(loc);
            const WVec b = WPos::Diff(pos, dockPos);
            if (b.x != 0 || b.y != 0 || b.z != 0)
            {
                const WVec c = WPos::Diff(pos, harvPos);
                if (c.x != 0 || c.y != 0 || c.z != 0)
                {
                    const WVec a = WPos::Diff(harvPos, dockPos);
                    const int cosA = int(512 * (b.LengthSquared() + c.LengthSquared() - a.LengthSquared()) / b.Length() / c.Length());
                    const int half = penalty / 2;
                    return (half < 0 ? -half : half) + penalty * cosA / 2048;
                }
            }
        }
        return 0;
    }
};
}

// PathFinder.FindPathToTargetCellByPredicate(self, [searchFrom, self.Location], predicate,
// Stationary, customCost): the first cell of the path (the found target).
bool SimWorld::FindHarvestablePath(Actor& a, CPos searchFrom, int radius, bool hasDock, WPos dockPos, CPos* out)
{
    HarvestSearch s;
    s.w = this;
    s.from = searchFrom;
    s.radiusSquared = radius * radius;
    s.hasDock = hasDock;
    s.dockPos = dockPos;
    s.harvPos = a.pos;
    s.penalty = EcoOf(a).directionPenalty;
    std::vector<CPos> sources;
    sources.push_back(searchFrom);
    sources.push_back(a.cell);
    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)];
    const std::vector<CPos> path = FindPathToTargetCellByPredicate(*a.ctx, l.pathMap, sources, &s, BLOCK_STATIONARY, true);
    if (path.empty())
        return false;
    *out = path[0];
    return true;
}

// ------------------------------------------------------------------ FindAndDeliverResources

bool FindAndDeliverResourcesActivity::ClosestHarvestablePos(SimWorld& w, SimActor& self, CPos* out)
{
    // Harvesters respect an explicit harvest order instead of harvesting the current cell.
    if (!hasOrder_)
    {
        if (w.CanHarvestCell(self.cell)) // the claim layer never refuses (see the file comment)
        {
            *out = self.cell;
            return true;
        }
    }
    else
    {
        if (w.CanHarvestCell(order_))
        {
            *out = order_;
            return true;
        }
        hasOrder_ = false;
    }
    const int host = w.LastReservedHost(self);
    const bool hasDock = host >= 0;
    const WPos dockPos = hasDock ? w.DockPosition(w.ActorAt(host)) : WPos::Make(0, 0, 0);
    const EcoInfo& e = w.EcoOf(self);
    CPos from;
    int radius;
    if (hasLastHarvested_)
    {
        radius = e.searchFromHarvesterRadius;
        from = lastHarvested_;
    }
    else
    {
        radius = e.searchFromProcRadius;
        from = hasDock ? CellContaining(dockPos) : self.cell;
    }
    return w.FindHarvestablePath(self, from, radius, hasDock, dockPos, out);
}

// If an explicit "harvest" order is given, direct the harvester to the ordered location instead of the previous harvested
// cell for the initial search; a full harvester delivers its load first.
void FindAndDeliverResourcesActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (hasOrder_)
    {
        hasLastHarvested_ = true;
        lastHarvested_ = order_;
        if (w.HarvIsFull(self))
            QueueChild(w.Own(self, new MoveToDockActivity()));
    }
}

bool FindAndDeliverResourcesActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;
    if (NextActivity() != NULL)
    {
        if (hasHarvestedCell_ || lastSearchFailed_) // !QueueFullLoad
            return true;
        if (hasDeliveredLoad_ || w.HarvIsFull(self))
            return true;
    }

    if (w.HarvIsFull(self) || (!w.HarvIsEmpty(self) && lastSearchFailed_))
    {
        if (self.reservedHost >= 0)
            return false;
        QueueChild(w.Own(self, new MoveToDockActivity()));
        hasDeliveredLoad_ = true;
    }

    if (lastSearchFailed_ && !hasWaited_)
    {
        QueueChild(w.Own(self, new WaitActivity(w.EcoOf(self).waitDuration, true)));
        hasWaited_ = true;
        return false;
    }
    hasWaited_ = false;

    CPos closest;
    bool found = ClosestHarvestablePos(w, self, &closest);
    if (!found)
    {
        if (hasLastHarvested_)
        {
            hasLastHarvested_ = false;
            found = ClosestHarvestablePos(w, self, &closest);
            lastSearchFailed_ = !found;
        }
        else
            lastSearchFailed_ = true;
    }
    else
        lastSearchFailed_ = false;

    const int result = cooldown_.Tick(w, self);
    if (result >= 0)
        return result != 0;

    if (lastSearchFailed_)
    {
        const int lastProc = w.LastReservedHost(self);
        if (lastProc >= 0)
        {
            const CPos deliveryLoc = CellContaining(w.DockPosition(w.ActorAt(lastProc)));
            if (self.cell.bits == deliveryLoc.bits && w.HarvIsEmpty(self))
            {
                // shortcut: Mobile.NearestMoveableCell(unblockCell, 1, 5) is approximated by the
                // (1, 10) search; both stop at the first free cell of the same annulus order.
                const CPos moveTo = w.NearestMoveableCell(self, deliveryLoc + w.EcoOf(self).unblockCell);
                cooldown_.NotifyMoveQueued();
                QueueChild(w.Own(self, new MoveActivity2(moveTo, 1, false)));
            }
        }
        return false;
    }

    cooldown_.NotifyMoveQueued();
    QueueChild(w.Own(self, new HarvestResourceActivity(closest)));
    lastHarvested_ = closest;
    hasLastHarvested_ = true;
    hasHarvestedCell_ = true;
    return false;
}

// ------------------------------------------------------------------ HarvestResource

bool HarvestResourceActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling() || w.HarvIsFull(self))
        return true;
    const int result = cooldown_.Tick(w, self);
    if (result >= 0)
        return result != 0;

    if (self.cell.bits != cell_.bits)
    {
        w.RequestTransport(self, cell_); // INotifyHarvestAction.MovingToResources (CarryableHarvester)
        cooldown_.NotifyMoveQueued();
        QueueChild(w.Own(self, new MoveActivity2(cell_, 0, false)));
        return false;
    }
    if (!w.CanHarvestCell(self.cell))
        return true;

    const int facings = w.EcoOf(self).harvestFacings;
    if (facings != 0)
    {
        const WAngle current = WAngle::Make(self.facing);
        const WAngle desired = Quantize(current, facings);
        if (desired.angle != current.angle)
        {
            QueueChild(w.Own(self, new TurnActivity(desired)));
            return false;
        }
    }

    if (w.RemoveResource(self.cell) != 1)
        return true;
    w.HarvesterAddResource(self);
    w.TransportMovementCancelled(self); // INotifyHarvestAction.Harvested (CarryableHarvester)
    QueueChild(w.Own(self, new WaitActivity(w.EcoOf(self).baleLoadDelay, true)));
    return false;
}

// ------------------------------------------------------------------ MoveToDock

void HarvestResourceActivity::Cancel(SimWorld& w, SimActor& self, bool keepQueue)
{
    w.TransportMovementCancelled(self); // INotifyHarvestAction.MovementCancelled
    Activity::Cancel(w, self, keepQueue);
}

void MoveToDockActivity::Cancel(SimWorld& w, SimActor& self, bool keepQueue)
{
    w.UnreserveHost(self);
    w.TransportMovementCancelled(self); // INotifyDockClientMoving.MovementCancelled
    Activity::Cancel(w, self, keepQueue);
}

// MoveToDock.OnFirstRun: ordered to dock to an actor (host unspecified): its dock if the client can dock there.
void MoveToDockActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (orderHost_ < 0)
        return;
    const SimActor& h = w.ActorAt(orderHost_);
    if (h.isDead || !h.inWorld)
    {
        cancelled_ = true;
        return;
    }
    if (h.eco >= 0 && w.EcoOf(h).refinery && w.CanDockAt(self, h, ignoreOccupancy_, forceEnter_))
        host_ = orderHost_;
    else
        cancelled_ = true;
}

bool MoveToDockActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;
    if (cancelled_)
    {
        Cancel(w, self, true);
        return true;
    }
    if (host_ < 0 || !w.HostEnabled(w.ActorAt(host_)))
    {
        const int h = w.ClosestDock(self);
        if (h >= 0)
            host_ = h;
        else
        {
            QueueChild(w.Own(self, new WaitActivity(w.EcoOf(self).searchForDockDelay, true)));
            return false;
        }
    }

    const int result = cooldown_.Tick(w, self);
    if (result >= 0)
        return result != 0;

    if (w.ReserveHost(self, host_))
    {
        // DockHost.QueueMoveActivity
        const SimActor& host = w.ActorAt(host_);
        const WPos dockPos = w.DockPosition(host);
        const int angle = w.EcoOf(host).dockAngle;
        if (self.cell.bits != CellContaining(dockPos).bits || self.facing != angle)
        {
            cooldown_.NotifyMoveQueued();
            QueueChild(w.Own(self, new MoveOntoAndTurnActivity(w, host_, WPos::Diff(dockPos, host.pos), WAngle::Make(angle))));
            w.RequestTransport(self, CellContaining(dockPos)); // INotifyDockClientMoving.MovingToDock (CarryableHarvester)
            return false;
        }
        // DockHost.QueueDockActivity
        QueueChild(w.Own(self, new GenericDockSequenceActivity(w, self, host_, w.EcoOf(host).dockWait)));
        return true;
    }
    w.TransportMovementCancelled(self); // INotifyDockClientMoving.MovementCancelled: the dock is occupied
    QueueChild(w.Own(self, new WaitActivity(w.EcoOf(self).searchForDockDelay, true)));
    return false;
}

// ------------------------------------------------------------------ GenericDockSequence

GenericDockSequenceActivity::GenericDockSequenceActivity(SimWorld& w, SimActor& self, int host, int dockWait)
    : state(DRAG), host_(host), dockInitiated_(false)
{
    QueueChild(w.Own(self, new WaitActivity(dockWait, true)));
}

bool GenericDockSequenceActivity::Tick(SimWorld& w, SimActor& self)
{
    SimActor& host = w.ActorAt(host_);
    const bool hostGone = host.isDead || !host.inWorld;
    switch (state)
    {
    case WAIT:
        return false;
    case DRAG:
        if (IsCanceling() || hostGone || !w.CanDockAt(self, host, true))
        {
            w.UnreserveHost(self);
            return true;
        }
        state = DOCK; // no drag (PackBuilder)
        return false;
    case DOCK:
        if (!IsCanceling() && !hostGone && w.CanDockAt(self, host, true))
        {
            dockInitiated_ = true;
            // PlayDockAnimations: no host overlay; the client body plays "dock", then Loop.
            state = WAIT;
            w.PlayBodyThen(self, this, BODY_DOCK);
            host.dockedClient = self.index; // DockHost.OnDockStarted; Harvester.OnDockStarted: the refinery accepts
        }
        else
            state = UNDOCK;
        return false;
    case LOOP:
        if (IsCanceling() || hostGone || w.OnDockTick(self, host))
            state = UNDOCK;
        return false;
    case UNDOCK:
        if (dockInitiated_)
        {
            state = WAIT;
            w.PlayBodyThen(self, this, BODY_UNDOCK); // PlayCustomAnimationBackwards: same timing
        }
        else
            state = COMPLETE;
        return false;
    case COMPLETE:
        w.OnDockCompleted(self, host);
        return true;
    }
    return true;
}

// ------------------------------------------------------------------ MoveOnto(AndTurn)

MoveOntoAndTurnActivity::MoveOntoAndTurnActivity(SimWorld& w, int host, const WVec& offset, WAngle facing, bool hasFacing)
    : host_(host), hostGen_(w.ActorAt(host).generation), offset_(offset), facing_(facing), hasFacing_(hasFacing)
{
    childHasPriority_ = false;
    location_ = CellContaining(WPos::Add(w.ActorAt(host).pos, offset)); // SetVisibleTargetLocation
}

void MoveOntoAndTurnActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    QueueChild(w.Own(self, new MoveActivity2(this)));
}

// MoveOnto.CalculatePathToTarget
bool MoveOntoAndTurnActivity::CalculatePath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* path)
{
    path->clear();
    if (location_.bits == self.cell.bits)
        return true;
    std::vector<CPos> cells(1, location_);
    *path = w.FindPathToTargetCells(self, self.cell, cells, check);
    return false;
}

// MoveAdjacentTo.Tick for a static, always visible host actor.
bool MoveOntoAndTurnActivity::MoveOntoTick(SimWorld& w, SimActor& self)
{
    SimActor& host = w.ActorAt(host_);
    const bool targetIsValid = host.inWorld && !host.isDead && host.generation == hostGen_; // Target.Type != Invalid
    if (targetIsValid)
        location_ = CellContaining(WPos::Add(host.pos, offset_));
    else
        Cancel(w, self, true); // the last visible target (terrain) takes over: ShouldStop (Target.Type == Terrain)
    if (!TickChild(w, self))
        return false;
    if (self.moveResult == SimWorld::MOVE_REACHED)
        return true;
    Cancel(w, self, true);
    return true;
}

bool MoveOntoAndTurnActivity::Tick(SimWorld& w, SimActor& self)
{
    if (MoveOntoTick(w, self))
    {
        if (!IsCanceling() && hasFacing_ && facing_.angle != self.facing)
        {
            QueueChild(w.Own(self, new TurnActivity(facing_)));
            return false;
        }
        return true;
    }
    return false;
}

} // namespace openra_port

namespace openra_port {

// Harvester.ResolveOrder "Harvest" with a cell target: the nearest enterable cell (NearestCell(cell, CanEnterCell && TryClaimCell,
// 1, 6): claims never refuse) becomes the order location of a FindAndDeliverResources.
bool SimWorld::IssueHarvest(int index, CPos cell, bool queued)
{
    if (index < 0 || index >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(index)];
    if (a.eco < 0 || !EcoOf(a).harvester || a.mobileType < 0)
        return false;
    CPos loc = cell;
    if (!(CanEnterCell(a, cell, BLOCK_ALL) && MobileCanStayInCell(cell)))
    {
        std::vector<CPos> tiles;
        FindTilesInAnnulus(cell, 1, 6, &tiles);
        for (size_t i = 0; i < tiles.size(); ++i)
            if (CanEnterCell(a, tiles[i], BLOCK_ALL) && MobileCanStayInCell(tiles[i]))
            {
                loc = tiles[i];
                break;
            }
    }
    QueueActivity(a, queued, Own(a, new FindAndDeliverResourcesActivity(loc)));
    return true;
}

// DockClientManager.ResolveOrder "Dock": QueueActivity(order.Queued, MoveToDock(self, host, null, forceEnter false, ignoreOccupancy true)).
bool SimWorld::IssueDock(int index, int host)
{
    if (index < 0 || index >= int(actors_.size()) || host < 0 || host >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(index)];
    if (a.eco < 0 || !EcoOf(a).harvester || a.mobileType < 0)
        return false;
    QueueActivity(a, false, Own(a, new MoveToDockActivity(host, false, true)));
    return true;
}

} // namespace openra_port
