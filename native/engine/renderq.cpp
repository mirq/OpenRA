// engine/renderq.cpp -- package A (building rendering): read-only queries the render traits of a building need.
// None of them changes the simulation (Game draws from them after each tick).
//   OpenRA.Mods.Common/Traits/Render/WithMakeAnimation.cs (Forward / Reverse), WithProductionOverlay.cs (IsProducing,
//   CacheQueues), Player/ProductionQueue.cs (MostLikelyProducer), D2k WithDeliveryOverlay.cs (INotifyDelivery).
#include <algorithm>
#include <string>
#include <vector>

#include "simworld.h"

namespace openra_port {

namespace {

bool HasType(const std::vector<std::string>& v, const char* s)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == s)
            return true;
    return false;
}

} // namespace

// The body's WithMakeAnimation frame. Make plays frames 0..length-1 (the sim's body animation); a sale plays the
// sequence backwards (frame length-1-n). A finished reverse leaves the actor build-incomplete until the Sell activity
// removes it: WithMakeAnimation.Reverse's HACK shows frame 0 then (kind 0, no tick function).
int SimWorld::BuildingMakeFrame(const Actor& a, bool* reverse) const
{
    *reverse = false;
    if (!a.buildIncomplete)
        return -1;
    if (a.body.hasTickFunc && a.body.then && (a.bodyAfterKind == BODY_MAKE || a.bodyAfterKind == BODY_SELL))
    {
        *reverse = a.bodyAfterKind == BODY_SELL;
        return a.body.frame;
    }
    return a.bodyAfterKind == 0 ? 0 : -1;
}

// ClassicProductionQueue producers of `queueType`: IsPrimaryBuilding, then ActorID, both descending (as BuildUnit).
int SimWorld::MostLikelyProducer(int player, const char* queueType) const
{
    int best = -1;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (a.ownerIndex != player || !a.inWorld || a.isDead || a.eco < 0 || !HasType(EcoOf(a).produces, queueType))
            continue;
        if (best < 0)
        {
            best = int(i);
            continue;
        }
        const Actor& b = actors_[size_t(best)];
        if (a.isPrimary != b.isPrimary ? a.isPrimary : a.id > b.id)
            best = int(i);
    }
    return best;
}

bool SimWorld::IsProducingAt(const Actor& a, const char* queueType) const
{
    if (a.ownerIndex < 0 || a.eco < 0 || !HasType(EcoOf(a).produces, queueType))
        return false;
    const EcoPlayer& p = players_[size_t(a.ownerIndex)];
    for (size_t q = 0; q < p.queues.size(); ++q)
    {
        const EcoQueue& queue = p.queues[q];
        if (queue.type != queueType || !queue.enabled)
            continue;
        bool any = false;
        for (size_t i = 0; i < queue.queue.size() && !any; ++i)
            any = !queue.queue[i].paused && queue.queue[i].started;
        if (any && MostLikelyProducer(a.ownerIndex, queueType) == a.index)
            return true;
    }
    return false;
}

// INotifyDelivery.IncomingDelivery .. Delivered of the starport: its owner's transport (bulkQueue >= 0) is under way.
bool SimWorld::IsDelivering(const Actor& a) const
{
    if (a.eco < 0 || !EcoOf(a).airdrop)
        return false;
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].inWorld && !actors_[i].isDead && actors_[i].bulkQueue >= 0 && actors_[i].bulkPlayer == a.ownerIndex)
            return true;
    return false;
}

} // namespace openra_port
