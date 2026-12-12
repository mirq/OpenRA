// engine/starport.cpp -- the starport: OpenRA.Mods.Common/Traits/Player/BulkProductionQueue.cs (items paid up front,
// collected for one delivery, PurchaseOrder starts the countdown), Traits/ProductionBulkAirDrop.cs (the transport
// spawned at the map edge), Activities/Air/DeliverBulkOrder.cs (land on the starport, unload through its exits,
// fly off the map), Activities/Air/FlyOffMap.cs and FlyForward.cs.
#include "simworld.h"

#include <algorithm>
#include <string.h>

#include "ecoact.h"
#include "log.h"
#include "movestep.h"

namespace openra_port {

namespace {
bool Has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
}

// ------------------------------------------------------------------ BulkProductionQueue

// BulkProductionQueue.BuildableItems: Enabled, below MaxCapacity, no delivery under way; PayUpFront: affordable
// (GetCashAndResources) or already queued.
bool SimWorld::BulkBuildable(int player, int queue, const EcoQueueItemInfo& item) const
{
    const EcoPlayer& pl = players_[size_t(player)];
    const EcoQueue& q = pl.queues[size_t(queue)];
    if (!q.enabled || int(q.ready.size()) == q.maxCapacity || q.deliveryStarted || !ItemBuildable(player, item))
        return false;
    if (!q.payUpFront || item.cost <= pl.cash + pl.resources)
        return true;
    for (size_t i = 0; i < q.queue.size(); ++i)
        if (q.queue[i].tmpl == item.tmpl)
            return true;
    return false;
}

// BulkProductionQueue.Tick: Enabled by an enabled Production of the queue's type (none is ever paused here); the
// delivery countdown; then ProductionQueue.TickInner (CancelUnbuildableItems, Queue[0].Tick).
void SimWorld::BulkQueueTick(int player, int queue)
{
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    q.enabled = ProducerCount(player, q.type.c_str()) > 0;
    if (!q.enabled)
    {
        BulkDeliverFinished(player, queue);
        for (size_t i = 0; i < q.queue.size(); ++i) // ClearQueue
            RefundItem(player, q.queue[i]);
        q.queue.clear();
    }
    else if (q.deliveryStarted && q.deliveryLeft > 0)
        q.deliveryLeft = players_[size_t(player)].devFastBuild ? 0 : q.deliveryLeft - 1; // FastBuild: DeliveryDelay = 0; // the progress notifications: speech only
    else if (q.deliveryStarted && q.deliveryLeft == 0)
    {
        BulkDeliveryArrived(player, queue);
        q.deliveryLeft--;
    }

    // CancelUnbuildableItems (by index in reverse)
    for (int i = int(q.queue.size()) - 1; i >= 0; --i)
    {
        const EcoQueueItemInfo* info = QueueItemInfo(player, queue, q.queue[size_t(i)].tmpl);
        if (info && BulkBuildable(player, queue, *info))
            continue;
        RefundItem(player, q.queue[size_t(i)]);
        q.queue.erase(q.queue.begin() + i); // EndProduction
    }
    if (!q.queue.empty() && q.enabled)
        ItemTick(player, queue, q.queue[0]);
}

// BulkProductionQueue.BuildUnit (the done item's frame end task): with a producer of the queue's type the item
// joins ActorsReadyForDelivery (what was paid from resources and from cash) and ends; without one it is cancelled.
bool SimWorld::BulkBuildUnit(int player, int queue, int tmpl)
{
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    if (ProducerCount(player, q.type.c_str()) == 0)
    {
        for (int i = int(q.queue.size()) - 1; i >= 0; --i) // CancelProduction(unit, 1): the last of that type
            if (q.queue[size_t(i)].tmpl == tmpl)
            {
                RefundItem(player, q.queue[size_t(i)]);
                q.queue.erase(q.queue.begin() + i);
                break;
            }
        return false;
    }
    if (int(q.ready.size()) > q.maxCapacity)
        return false;
    for (size_t i = 0; i < q.queue.size(); ++i)
        if (q.queue[i].done && q.queue[i].tmpl == tmpl)
        {
            EcoQueue::Ready r;
            r.tmpl = tmpl;
            r.resources = q.queue[i].resourcesPaid;
            r.cash = q.queue[i].totalCost - q.queue[i].resourcesPaid;
            q.ready.push_back(r);
            q.queue.erase(q.queue.begin() + long(i)); // EndProduction
            return true;
        }
    return false;
}

// The "PurchaseOrder" order (TargetString = the queue's type): StartDeliveryProcess -- ClearQueue, the countdown.
bool SimWorld::PurchaseOrder(int player, const char* type)
{
    if (player < 0 || player >= int(players_.size()))
        return false;
    const int queue = QueueIndex(player, type);
    if (queue < 0)
        return false;
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    if (!q.bulk || !q.enabled || q.deliveryStarted)
        return false;
    for (size_t i = 0; i < q.queue.size(); ++i)
        RefundItem(player, q.queue[i]);
    q.queue.clear();
    q.deliveryStarted = true;
    q.deliveryLeft = q.deliveryDelay;
    return true;
}

// BulkProductionQueue.DeliverFinished: ReturnOrder (refund what was not delivered) unless RefundUndeliveredActors is
// off and the delivery had started; the list is cleared either way.
void SimWorld::BulkDeliverFinished(int player, int queue)
{
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    if (q.refundUndelivered || !q.deliveryStarted)
        for (size_t i = 0; i < q.ready.size(); ++i)
        {
            GiveResources(player, q.ready[i].resources); // RefundResources
            players_[size_t(player)].cash += q.ready[i].cash; // RefundCash
        }
    q.ready.clear();
    q.deliveryStarted = false;
}

// The owner's producers of `type` (enabled, never paused here) by IsPrimary, then ActorID, both descending.
int SimWorld::BulkProducer(int player, const char* type, bool airdropOnly) const
{
    int best = -1;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (a.ownerIndex != player || a.eco < 0 || a.isDead || !Has(EcoOf(a).produces, type) || (airdropOnly && !EcoOf(a).airdrop))
            continue;
        if (best < 0 || (a.isPrimary && !actors_[size_t(best)].isPrimary) ||
            (a.isPrimary == actors_[size_t(best)].isPrimary && a.id > actors_[size_t(best)].id))
            best = int(i);
    }
    return best;
}

// BulkProductionQueue.DeliveryHasArrived: the first ProductionBulkAirdrop producer's DeliverOrder.
void SimWorld::BulkDeliveryArrived(int player, int queue)
{
    const int producer = BulkProducer(player, players_[size_t(player)].queues[size_t(queue)].type.c_str(), true);
    if (producer >= 0)
        BulkDeliverOrder(producer, player, queue);
}

// ProductionBulkAirdrop.DeliverOrder: the transport comes from the map edge cell closest to the producer, facing it,
// at the frame end.
void SimWorld::BulkDeliverOrder(int producer, int player, int queue)
{
    FrameTask t;
    memset(&t, 0, sizeof(t));
    t.kind = FT_BULK_DELIVER;
    t.actor = producer;
    t.arg = queue;
    t.owner = player;
    t.facing = -1;
    frameTasks_.push_back(t);
}

void SimWorld::BulkDeliverTask(int producer, int player, int queue)
{
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    const Actor& p = actors_[size_t(producer)];
    if (!p.inWorld || p.isDead)
    {
        // Try to find another producer: queue.MostLikelyProducer() (paused ones last: none here)
        const int another = BulkProducer(player, q.type.c_str(), false);
        if (another >= 0 && EcoOf(actors_[size_t(another)]).airdrop)
            BulkDeliverOrder(another, player, queue);
        else
            BulkDeliverFinished(player, queue);
        return;
    }
    // producer.RandomExitOrDefault(world, productionType) (the aircraft's first destination; drawn even without one):
    // the first Priority group's lazy shuffle returns its first item -- a draw when the group has several exits.
    const EcoInfo& pe = EcoOf(p);
    int group = -2147483647 - 1, inGroup = 0;
    for (size_t k = 0; k < pe.exits.size(); ++k)
        if (pe.exits[k].types.empty() || Has(pe.exits[k].types, q.type))
        {
            if (inGroup == 0)
                group = pe.exits[k].priority;
            if (pe.exits[k].priority == group)
                ++inGroup;
        }
    if (inGroup > 1)
        sharedRandom_.Next(inGroup);
    // Aircraft fly in under their own power: carryall.starport is not exported (PackBuilder), no other item flies.
    if (q.ready.empty())
    {
        BulkDeliverFinished(player, queue);
        return;
    }
    const EcoInfo& e = pe;
    const CPos startPos = ChooseClosestEdgeCell(p.cell);
    const int spawnFacing = FacingBetween(startPos, p.cell, WAngle::Make(0)).angle;
    const EcoInfo& te = TemplateEco(e.airdropTransport);
    const WPos center = WPos::Add(CenterOfCell(startPos), WVec::Make(0, 0, te.cruiseAltitude));
    const int transport = CreateActor(e.airdropTransport, player, startPos, true, center, spawnFacing);
    AddToWorld(transport);
    Actor& t = actors_[size_t(transport)];
    t.bulkPlayer = player;
    t.bulkQueue = queue;
    QueueActivity(t, true, Own(t, new DeliverBulkOrderActivity(producer, player, queue)));
}

// DeliverBulkOrder.OnActorDispose: the transport went with the order (killed, or disposed while it was queued).
void SimWorld::BulkTransportDisposing(Actor& a)
{
    if (a.bulkQueue < 0)
        return;
    const int player = a.bulkPlayer, queue = a.bulkQueue;
    a.bulkQueue = -1;
    BulkDeliverFinished(player, queue);
}

// The airdrop producer closest to `self` (ClosestToIgnoringPath) of self's owner, -1: none.
int SimWorld::ClosestAirdropProducer(const Actor& self) const
{
    int best = -1;
    int64_t bestD = 0;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (a.ownerIndex != self.ownerIndex || a.eco < 0 || !EcoOf(a).airdrop || Disposed(a))
            continue;
        const int64_t d = WPos::Diff(a.pos, self.pos).LengthSquared();
        if (best < 0 || d < bestD)
        {
            best = int(i);
            bestD = d;
        }
    }
    return best;
}

// DeliverBulkOrder's frame end task: Production.DoProduction of the last ordered actor through the chosen exit (the
// transport's owner), then orderedActors.Remove(actor).
void SimWorld::BulkUnloadTask(int producer, int owner, int player, int queue, int exit)
{
    EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    if (q.ready.empty())
        return;
    const int tmpl = q.ready.back().tmpl;
    DoProduction(producer, tmpl, &EcoOf(actors_[size_t(producer)]).exits[size_t(exit)], q.type.c_str(), owner);
    q.ready.pop_back();
}

void SimWorld::QueueBulkUnload(int producer, int owner, int player, int queue, int exit)
{
    FrameTask t;
    memset(&t, 0, sizeof(t));
    t.kind = FT_BULK_UNLOAD;
    t.actor = producer;
    t.arg = queue;
    t.owner = player;
    t.facing = exit;
    t.speed = owner;
    frameTasks_.push_back(t);
}

int SimWorld::BulkReadyCount(int player, int queue) const { return int(players_[size_t(player)].queues[size_t(queue)].ready.size()); }
bool SimWorld::QueueIsBulk(int player, int queue) const
{
    return player >= 0 && queue >= 0 && queue < int(players_[size_t(player)].queues.size()) && players_[size_t(player)].queues[size_t(queue)].bulk;
}

int SimWorld::BulkReadyOfType(int player, int queue, const char* type) const
{
    if (!QueueIsBulk(player, queue))
        return 0;
    const int tmpl = TemplateIndex(type);
    int n = 0;
    const EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    for (size_t i = 0; i < q.ready.size(); ++i)
        if (q.ready[i].tmpl == tmpl)
            ++n;
    return n;
}

bool SimWorld::BulkDelivery(int player, int queue, int* ticksLeft) const
{
    if (!QueueIsBulk(player, queue))
        return false;
    const EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    *ticksLeft = q.deliveryLeft;
    return q.deliveryStarted;
}

int SimWorld::BulkReadyLast(int player, int queue) const { return players_[size_t(player)].queues[size_t(queue)].ready.back().tmpl; }

// Map.ChooseClosestEdgeCell on the flat rectangular map (every cell projects onto itself): the nearer bound in u or
// v, ties to the vertical bound; outside the map (Bounds.Left, Bounds.Top).
CPos SimWorld::ChooseClosestEdgeCell(CPos c) const
{
    const int left = bounds_[0], top = bounds_[1], right = left + bounds_[2], bottom = top + bounds_[3];
    int u = left, v = top;
    if (c.X() >= 0 && c.Y() >= 0 && c.X() < mapW_ && c.Y() < mapH_)
    {
        const int hb = c.X() - left < bounds_[2] / 2 ? left : right;
        const int vb = c.Y() - top < bounds_[3] / 2 ? top : bottom;
        const int du = hb > c.X() ? hb - c.X() : c.X() - hb;
        const int dv = vb > c.Y() ? vb - c.Y() : c.Y() - vb;
        u = du < dv ? hb : c.X();
        v = du < dv ? c.Y() : vb;
    }
    if (u >= mapW_ || v >= mapH_)
        return c; // Unproject found nothing and MaximumTerrainHeight is 0: the given cell
    return CPos::Make(u, v, 0);
}

// ------------------------------------------------------------------ DeliverBulkOrder

void DeliverBulkOrderActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    const EcoInfo& pe = w.EcoOf(w.ActorAt(producer_));
    QueueChild(w.Own(self, new LandOnActorActivity(producer_, pe.landOffset, -1)));
    const int before = w.EcoOf(self).beforeUnload;
    if (before > 0)
        QueueChild(w.Own(self, new WaitActivity(before, true)));
}

bool DeliverBulkOrderActivity::Tick(SimWorld& w, SimActor& self)
{
    const SimActor& p = w.ActorAt(producer_);
    if (!p.inWorld || p.isDead)
    {
        // Try to find another ProductionBulkAirdrop
        const int another = w.ClosestAirdropProducer(self);
        if (another >= 0)
        {
            Cancel(w, self);
            Queue(w.Own(self, new DeliverBulkOrderActivity(another, player_, queue_)));
            return true;
        }
        w.BulkDeliverFinished(player_, queue_);
        return true;
    }
    if (w.BulkReadyCount(player_, queue_) == 0)
    {
        w.BulkDeliverFinished(player_, queue_);
        return true;
    }
    // PublicExit (Production.SelectExit: its SharedRandom shuffle, CanUseExit)
    const int exit = w.SelectExit(producer_, w.BulkReadyLast(player_, queue_), w.QueueType(player_, queue_));
    if (exit < 0)
        return false;
    if (delayBetweenUnloads_ > 0)
    {
        delayBetweenUnloads_--;
        return false;
    }
    delayBetweenUnloads_ = w.EcoOf(self).betweenUnload;
    w.QueueBulkUnload(producer_, self.ownerIndex, player_, queue_, exit);
    return false;
}

void DeliverBulkOrderActivity::OnLastRun(SimWorld& w, SimActor& self)
{
    // INotifyDelivery.Delivered (WithDeliveryOverlay): cosmetic
    const int after = w.EcoOf(self).afterUnload;
    if (after > 0)
        Queue(w.Own(self, new WaitActivity(after, true)));
    Queue(w.Own(self, new FlyOffMapActivity(w.ChooseClosestEdgeCell(self.cell))));
    Queue(w.Own(self, new RemoveSelfActivity()));
    self.bulkQueue = -1; // no longer in the activity queue: OnActorDispose does not reach it
}

// ------------------------------------------------------------------ FlyOffMap / FlyForward

void FlyOffMapActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    QueueChild(w.Own(self, new FlyActivity(CenterOfCell(target_), 0, 0, 0)));
    QueueChild(w.Own(self, new FlyForwardActivity()));
}

bool FlyOffMapActivity::Tick(SimWorld& w, SimActor& self)
{
    // Aircraft.ForceLanding (a paused Aircraft): not modelled
    if (IsCanceling())
        return true;
    if (!w.CanStayInCell(self.cell) && --endingDelay_ < 0 && ChildActivity())
        ChildActivity()->Cancel(w, self);
    return TickChild(w, self);
}

bool FlyForwardActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;
    FlyActivity::FlyTick(w, self, WAngle::Make(self.facing), w.EcoOf(self).cruiseAltitude, WVec::Make(0, 0, 0));
    return false;
}

} // namespace openra_port
