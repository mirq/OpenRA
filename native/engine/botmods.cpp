// engine/botmods.cpp -- the economy modules of ModularBot (SimWorld members; the registry and BaseBuilder are in bot.cpp):
//   OpenRA.Mods.Common/Traits/BotModules/UnitBuilderBotModule.cs   (BotTick, BuildRandomUnit, BuildUnit,
//                                                                    ChooseRandomUnitToBuild, RequestUnitProduction)
//   OpenRA.Mods.Common/Traits/BotModules/McvManagerBotModule.cs    (BotTick, DeployMcv, ChooseMcvDeployLocation)
//   OpenRA.Mods.Common/Traits/BotModules/ResourceMapBotModule.cs   (the index grid and its round-robin update)
//   OpenRA.Mods.Common/Traits/BotModules/HarvesterBotModule.cs     (idle harvesters, FindNextResource, RespondToAttack)
//   OpenRA.Mods.Common/AIUtils.cs, ActorIndex.cs (HashSet order), Util.Shuffle.
// All draws come from botRandom_ (see bot.cpp).
#include "simworld.h"

#include <algorithm>
#include <string.h>

#include "ecoact.h"
#include "log.h"
#include "pack.h"

namespace openra_port {

namespace {

bool Has(const std::vector<std::string>& v, const std::string& s)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == s)
            return true;
    return false;
}

bool Lookup(const std::vector<std::pair<std::string, int> >& v, const std::string& k, int* value)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i].first == k)
        {
            *value = v[i].second;
            return true;
        }
    return false;
}

int64_t CellDistSq(CPos a, CPos b)
{
    const int64_t dx = a.X() - b.X(), dy = a.Y() - b.Y();
    return dx * dx + dy * dy;
}

} // namespace

// ------------------------------------------------------------------ UnitBuilderBotModule

// IBotRequestUnitProduction.RequestUnitProduction: the player's first enabled module with that interface (d2k: UnitBuilder).
void SimWorld::UnitBuilderRequest(int player, const std::string& type)
{
    const BotPlayer& bp = botPlayerState_[size_t(player)];
    for (size_t m = 0; m < botMods_.size(); ++m)
        if ((botMods_[m].mask & BI_REQUEST_UNIT) && !botMods_[m].off && bp.enabled[m] && botMods_[m].kind == BK_UNITBUILDER)
        {
            botUnitState_[size_t(player) * botUnits_.size() + size_t(botMods_[m].idx)].requests.push_back(type);
            return;
        }
}

// RequestedProductionCount of the first enabled IBotRequestUnitProduction (-1: there is none: FirstEnabledTraitOrDefault null).
int SimWorld::UnitBuilderRequested(int player, const std::string& type) const
{
    const BotPlayer& bp = botPlayerState_[size_t(player)];
    for (size_t m = 0; m < botMods_.size(); ++m)
        if ((botMods_[m].mask & BI_REQUEST_UNIT) && !botMods_[m].off && bp.enabled[m] && botMods_[m].kind == BK_UNITBUILDER)
        {
            const BotUnitState& s = botUnitState_[size_t(player) * botUnits_.size() + size_t(botMods_[m].idx)];
            int n = 0;
            for (size_t i = 0; i < s.requests.size(); ++i)
                n += s.requests[i] == type;
            return n;
        }
    return -1;
}

// UnitBuilderBotModule.BuildUnit (an external request: the first free queue of the item's Buildable.Queue list)
void SimWorld::BotBuildUnit(int player, int mod, const std::string& name)
{
    (void)mod;
    const int tmpl = TemplateIndex(name.c_str());
    if (tmpl < 0)
    {
        LogLine("simworld: the bot requests %s (a unit type the pack does not model)", name.c_str());
        SimAbort();
        return;
    }
    // Buildable.Queue of the type, in the order the rules list it: the pack knows the queues that build it (QueueItemInfo)
    // in trait order -- d2k's units list exactly one queue.
    int queueOwner = -1, queue = -1;
    for (size_t qo = 0; qo < players_.size() && queue < 0; ++qo)
    {
        if (players_[qo].actorOwner != player)
            continue;
        for (size_t q = 0; q < players_[qo].queues.size() && queue < 0; ++q)
        {
            const EcoQueue& eq = players_[qo].queues[q];
            if (eq.enabled && QueueItemInfo(int(qo), int(q), tmpl) && eq.queue.empty())
            {
                queueOwner = int(qo);
                queue = int(q);
            }
        }
    }
    if (queue >= 0)
    {
        if (queueOwner != player)
        {
            LogLine("simworld: a bot orders %s in a handed-over player actor's queue (not modelled)", name.c_str());
            SimAbort();
        }
        BotQueue(player, BOT_START, -1, tmpl, CPos::Make(0, 0, 0));
    }
}

// ChooseRandomUnitToBuild: shuffle the queue's BuildableItems (every element drawn), then the share error of each.
bool SimWorld::BotChooseRandomUnit(int player, int mod, int queueOwner, int queue, int* tmplOut)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotUnitInfo& info = botUnits_[size_t(m.idx)];
    const BotUnitState& s = botUnitState_[size_t(player) * botUnits_.size() + size_t(m.idx)];
    std::vector<std::string> items;
    BotBuildableItems(queueOwner, queue, &items);
    if (items.empty())
        return false;
    BotShuffle<std::string> shuffle(&items, &botRandom_);
    shuffle.All();

    // allUnits = unitsToBuild.Actors.Where(!IsDead)
    int total = 0;
    std::vector<std::pair<std::string, int> > counts;
    for (size_t i = 0; i < s.unitsToBuild.entries.size(); ++i)
    {
        const int a = s.unitsToBuild.entries[i];
        if (a < 0 || actors_[size_t(a)].isDead)
            continue;
        ++total;
        bool found = false;
        for (size_t k = 0; k < counts.size() && !found; ++k)
            if (counts[k].first == actors_[size_t(a)].type)
            {
                ++counts[k].second;
                found = true;
            }
        if (!found)
            counts.push_back(std::make_pair(actors_[size_t(a)].type, 1));
    }

    int desired = -1;
    int desiredError = 0x7FFFFFFF;
    for (size_t i = 0; i < items.size(); ++i)
    {
        int share, delay, limit;
        if (!Lookup(info.toBuild, items[i], &share) || (info.hasDelays && Lookup(info.delays, items[i], &delay) && delay > int(worldTick_)))
            continue;
        int unitCount = 0;
        for (size_t k = 0; k < counts.size(); ++k)
            if (counts[k].first == items[i])
                unitCount = counts[k].second;
        if (info.hasLimits && Lookup(info.limits, items[i], &limit) && unitCount >= limit)
            continue;
        const int error = total > 0 ? unitCount * 100 / total - share : -1;
        if (error < 0)
        {
            *tmplOut = TemplateIndex(items[i].c_str()); // HasAdequateAirUnitReloadBuildings: true (no Rearmable aircraft in d2k)
            return true;
        }
        if (error < desiredError)
        {
            desiredError = error;
            desired = TemplateIndex(items[i].c_str());
        }
    }
    if (desired < 0)
        return false;
    *tmplOut = desired;
    return true;
}

void SimWorld::UnitBuilderTick(int player, int mod)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotUnitInfo& info = botUnits_[size_t(m.idx)];
    BotUnitState& s = botUnitState_[size_t(player) * botUnits_.size() + size_t(m.idx)];
    const EcoPlayer& pl = players_[size_t(player)];
    // PERF: we shouldn't be queueing new units when we're low on cash (or a module asks to pause unit production)
    if (pl.cash + pl.resources < info.minCash || BotPauseUnitProduction(player))
        return;

    ++s.ticks;
    if (s.ticks % 30 != 0) // FeedbackTime
        return;

    if (!s.requests.empty())
    {
        const std::string request = s.requests.front();
        BotBuildUnit(player, mod, request);
        s.requests.erase(s.requests.begin());
    }

    if (info.idleMax <= 0 || info.idleMax > s.idleCount)
    {
        for (size_t i = 0; i < info.queues.size(); ++i)
        {
            if (++s.currentQueue >= int(info.queues.size()))
                s.currentQueue = 0;
            std::vector<std::pair<int, int> > queues;
            BotQueuesByCategory(player, info.queues[size_t(s.currentQueue)], &queues);
            if (queues.empty())
                continue;
            // PERF: we tick only one type of valid queue at a time
            if (info.toBuild.empty())
                break;
            // BuildRandomUnit: the first free queue
            int pick = -1;
            for (size_t k = 0; k < queues.size() && pick < 0; ++k)
                if (players_[size_t(queues[k].first)].queues[size_t(queues[k].second)].queue.empty())
                    pick = int(k);
            if (pick < 0)
                break;
            int tmpl;
            if (!BotChooseRandomUnit(player, mod, queues[size_t(pick)].first, queues[size_t(pick)].second, &tmpl))
                break;
            if (queues[size_t(pick)].first != player)
            {
                LogLine("simworld: a bot orders %s in a handed-over player actor's queue (not modelled)", templateNames_[size_t(tmpl)].c_str());
                SimAbort();
            }
            BotQueue(player, BOT_START, -1, tmpl, CPos::Make(0, 0, 0));
            break;
        }
    }
}

// ------------------------------------------------------------------ McvManagerBotModule

// ChooseMcvDeployLocation: FindPos around a random construction yard (any, dead ones included: the index set) for the
// first cell where IntoActor fits at cell + offset.
bool SimWorld::McvChooseLocation(int player, int mod, int tmpl, CVec offset, bool distanceToBaseIsImportant, CPos* out)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotMcvInfo& info = botMcvs_[size_t(m.idx)];
    BotMcvState& s = botMcvState_[size_t(player) * botMcvs_.size() + size_t(m.idx)];
    if (!TemplateEco(tmpl).isBuilding)
        return false;
    // GetRandomBaseCenter: constructionYards.Actors.RandomOrDefault -- the HashSet is an IReadOnlyCollection: one draw of
    // Next(Count) (dead yards count), ElementAt in enumeration order
    CPos baseCenter = s.initialBaseCenter;
    const int n = s.conyards.Count();
    if (n > 0)
        baseCenter = actors_[size_t(s.conyards.ElementAt(botRandom_.Next(n)))].cell;
    std::vector<CPos> cells;
    FindTilesInAnnulus(baseCenter, info.minBaseRadius, distanceToBaseIsImportant ? info.maxBaseRadius : 50, &cells);
    BotShuffle<CPos> lazy(&cells, &botRandom_); // center == target: Shuffle
    CPos cell;
    while (lazy.Next(&cell))
        if (BotCanPlaceBuilding(tmpl, cell + offset))
        {
            *out = cell;
            return true;
        }
    return false;
}

void SimWorld::McvDeployAll(int player, int mod, bool chooseLocation)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotMcvInfo& info = botMcvs_[size_t(m.idx)];
    BotMcvState& s = botMcvState_[size_t(player) * botMcvs_.size() + size_t(m.idx)];
    // mcvs.Actors.Where(a => a.IsIdle): the snapshot of the set at this moment (the orders change no set)
    const BotSet mcvs = s.mcvs;
    for (size_t i = 0; i < mcvs.entries.size(); ++i)
    {
        const int mcv = mcvs.entries[i];
        if (mcv < 0 || !BotIdle(actors_[size_t(mcv)]))
            continue;
        const Actor& a = actors_[size_t(mcv)];
        if (chooseLocation)
        {
            const bool restrictToBase = info.restrictToBase && BotCountAlive(s.conyards) > 0;
            CPos desired;
            const EcoInfo& e = EcoOf(a);
            if (!McvChooseLocation(player, mod, e.transformTmpl, e.transformOffset, restrictToBase, &desired))
                continue; // desiredLocation == null: return (this MCV gets neither orders nor a position update)
            BotOrder& o = BotQueueOrder(player, BOT_MOVE, mcv);
            o.cell = desired;
            o.queued = true;
        }
        // IBotPositionsUpdated: base and defense centre = the MCV's location now
        BotPositionsUpdated(player, a.cell, false);
        BotPositionsUpdated(player, a.cell, true);
        BotOrder& d = BotQueueOrder(player, BOT_DEPLOY, mcv);
        d.queued = true;
    }
}

void SimWorld::McvManagerTick(int player, int mod)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotMcvInfo& info = botMcvs_[size_t(m.idx)];
    BotMcvState& s = botMcvState_[size_t(player) * botMcvs_.size() + size_t(m.idx)];
    if (s.firstTick)
    {
        McvDeployAll(player, mod, false);
        s.firstTick = false;
    }
    if (--s.scanInterval <= 0)
    {
        s.scanInterval = info.scanInterval;
        McvDeployAll(player, mod, true);
        // No construction yards: build a new MCV through the first enabled IBotRequestUnitProduction
        if (UnitBuilderRequested(player, "") >= 0 && !info.mcvTypes.empty() && BotCountAlive(s.mcvs) == 0 &&
            BotCountAlive(s.conyards) < info.minConyards && BotCountAlive(s.factories) > 0)
        {
            const std::string& type = info.mcvTypes[size_t(botRandom_.Next(int(info.mcvTypes.size())))];
            if (UnitBuilderRequested(player, type) == 0)
                UnitBuilderRequest(player, type);
        }
    }
}

// ------------------------------------------------------------------ ResourceMapBotModule

void SimWorld::ResourceMapUpdate(int player, int mod, int index)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotResInfo& info = botRess_[size_t(m.idx)];
    BotResState& s = botResState_[size_t(player) * botRess_.size() + size_t(m.idx)];
    if (s.indices.empty() || index >= int(s.indices.size()))
        return;
    BotIndice& ind = s.indices[size_t(index)];
    int sumX = 0, sumY = 0;
    std::vector<CPos> cells, resTiles;
    FindTilesInAnnulus(ind.center, 0, s.scanRadius, &cells);
    for (size_t i = 0; i < cells.size(); ++i)
        if (resourcesValuable_ && InMap(cells[i]) && resources_[CellIndex(cells[i])] > 0)
        {
            sumX += cells[i].X();
            sumY += cells[i].Y();
            resTiles.push_back(cells[i]);
        }
    const int count = int(resTiles.size());
    CPos bestCell = CPos::Make(0, 0, 0);
    if (count != 0)
    {
        const CPos avg = CPos::Make(sumX / count, sumY / count, 0);
        bestCell = resTiles[0];
        int64_t bestDist = CellDistSq(bestCell, avg);
        for (size_t i = 0; i < resTiles.size(); ++i)
        {
            const int64_t dist = CellDistSq(resTiles[i], avg);
            if (dist < bestDist)
            {
                bestDist = dist;
                bestCell = resTiles[i];
            }
        }
    }
    int refineryCount = 0, harvesterCount = 0, normalEnemy = 0, highThreat = 0;
    std::vector<CPos> creators;
    std::vector<int> near;
    FindActorsInCircle(CenterOfCell(ind.center), s.scanRadius * 1024, &near);
    for (size_t i = 0; i < near.size(); ++i)
    {
        const Actor& a = actors_[size_t(near[i])];
        const int rel = a.ownerIndex >= 0 ? Relationship(a.ownerIndex, player) : 2; // a.Owner.RelationshipWith(player)
        if (rel == 1)
        {
            if (Has(info.enemyBase, a.type))
                ++highThreat;
            else
                ++normalEnemy;
        }
        else if (rel == 4)
        {
            if (Has(info.enemyBase, a.type))
                ++ind.friendlyBases;
            else
                ++ind.friendlyUnits;
            if (a.ownerIndex == player)
            {
                if (Has(info.refineries, a.type))
                    ++refineryCount;
                if (Has(info.harvesters, a.type))
                    ++harvesterCount;
            }
        }
        if (Has(info.creators, a.type))
            creators.push_back(a.cell);
    }
    ind.resourceCells = count;
    ind.resourceCenter = bestCell;
    ind.creatorLocs = creators;
    ind.refineries = refineryCount;
    ind.harvesters = harvesterCount;
    ind.enemyUnits = normalEnemy;
    ind.enemyBases = highThreat;
}

void SimWorld::ResourceMapTick(int player, int mod)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotResInfo& info = botRess_[size_t(m.idx)];
    BotResState& s = botResState_[size_t(player) * botRess_.size() + size_t(m.idx)];
    if (s.firstTick)
    {
        s.interval = botRandom_.Next(info.interval, info.interval << 1);
        if (!info.legacy)
        {
            s.sideLength = info.strideRadius << 1;
            s.scanRadius = info.strideRadius * 12 / 10;
            const int actualW = bounds_[2], actualH = bounds_[3];
            int xoffset = bounds_[0], yoffset = bounds_[1];
            s.columns = (actualW + s.sideLength - 1) / s.sideLength;
            s.rows = (actualH + s.sideLength - 1) / s.sideLength;
            const int overallW = s.columns * s.sideLength, overallH = s.rows * s.sideLength;
            xoffset -= (overallW - actualW) >> 1;
            yoffset -= (overallH - actualH) >> 1;
            s.indices.resize(size_t(s.columns * s.rows));
            for (size_t i = 0; i < s.indices.size(); ++i)
            {
                BotIndice& ind = s.indices[i];
                ind.ix = int(i) % s.columns;
                ind.iy = int(i) / s.columns;
                ind.center = CPos::Make(xoffset + ind.ix * s.sideLength + (s.sideLength >> 1), yoffset + ind.iy * s.sideLength + (s.sideLength >> 1), 0);
                ind.resourceCells = 0;
                ind.resourceCenter = CPos::Make(0, 0, 0);
                ind.refineries = ind.harvesters = ind.enemyUnits = ind.enemyBases = ind.friendlyBases = ind.friendlyUnits = 0;
            }
            for (size_t i = 0; i < s.indices.size(); ++i)
                ResourceMapUpdate(player, mod, int(i));
        }
        s.firstTick = false;
    }
    if (info.legacy)
        return;
    if (--s.interval <= 0)
    {
        s.interval = info.interval;
        ResourceMapUpdate(player, mod, s.updateIndex);
        s.updateIndex = (s.updateIndex + 1) % int(s.indices.size());
    }
}

// ------------------------------------------------------------------ HarvesterBotModule

namespace {

// HarvesterBotModule.FindNextResource's custom cost: enemy actors near a "bin" of cellRadius cells make every cell of the
// bin cost more (the bins overlap: a box of 2 * cellRadius around the bin's origin).
class HarvesterAvoidance : public PathCellCallback
{
public:
    HarvesterAvoidance(const SimWorld* w, int self, int cellRadius, int minCellCost, int multiplier)
        : w_(w), self_(self), cellRadius_(cellRadius), minCellCost_(minCellCost), multiplier_(multiplier)
    {
    }
    bool IsTarget(CPos c) { (void)c; return false; }
    int32_t CustomCost(CPos loc)
    {
        const int bx = loc.X() / cellRadius_, by = loc.Y() / cellRadius_;
        for (size_t i = 0; i < keys_.size(); ++i)
            if (keys_[i].first == bx && keys_[i].second == by)
                return costs_[i];
        const int r = cellRadius_ * 1024;
        const CPos originCell = CPos::Make(bx * cellRadius_ + cellRadius_ / 2, by * cellRadius_ + cellRadius_ / 2, 0);
        const WPos origin = CenterOfCell(originCell);
        std::vector<int> found;
        w_->ActorsInBox(WPos::Make(origin.x - r, origin.y - r, origin.z), WPos::Make(origin.x + r, origin.y + r, origin.z), &found);
        int threats = 0;
        for (size_t i = 0; i < found.size(); ++i)
        {
            const SimActor& u = w_->Actors()[size_t(found[i])];
            if (!u.isDead && u.ownerIndex >= 0 && w_->Relationship(w_->Actors()[size_t(self_)].ownerIndex, u.ownerIndex) == 1)
                ++threats;
        }
        const int cost = threats * minCellCost_ * multiplier_;
        if (w_->BotLogEnabled())
        {
            std::string ids;
            for (size_t i = 0; i < found.size(); ++i)
                if (!w_->Actors()[size_t(found[i])].isDead && w_->Actors()[size_t(found[i])].ownerIndex >= 0 &&
                    w_->Relationship(w_->Actors()[size_t(self_)].ownerIndex, w_->Actors()[size_t(found[i])].ownerIndex) == 1)
                    ids += " " + std::to_string((unsigned long)w_->Actors()[size_t(found[i])].id) + ":" + w_->Actors()[size_t(found[i])].type;
            LogLine("bot: bin %d %d threats %d%s", bx, by, threats, ids.substr(0, 300).c_str());
        }
        keys_.push_back(std::make_pair(bx, by));
        costs_.push_back(cost);
        return cost;
    }

private:
    const SimWorld* w_;
    int self_, cellRadius_, minCellCost_, multiplier_;
    std::vector<std::pair<int, int> > keys_;
    std::vector<int> costs_;
};

} // namespace

// FindNextResource: a path search from the harvester's closest dock (else itself) over every resource cell the harvester
// can harvest; the found cell.
bool SimWorld::HarvesterFindNext(int player, int mod, Actor& a, CPos* out)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotHarvInfo& info = botHarvs_[size_t(m.idx)];
    (void)player;
    // Prefer resource nearby to the nearest drop off point, otherwise scan from the current location.
    const int dock = ClosestDock(a, true, false);
    const CPos scanFrom = dock >= 0 ? actors_[size_t(dock)].cell : a.cell;
    std::vector<CPos> targets;
    for (size_t i = 0; i < harvResources_.entries.size(); ++i)
        if (harvResources_.entries[i].key >= 0)
        {
            const int c = harvResources_.entries[i].key;
            targets.push_back(CPos::Make(c % mapW_, c / mapW_, 0));
        }
    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)];
    HarvesterAvoidance cost(this, a.index, info.avoidRadius / 1024, l.cheapestCost, info.avoidMultiplier);
    if (targets.size() == 1)
        LogLine("simworld: the harvester bot's single-target resource search ignores its avoidance cost (not ported)");
    const std::vector<CPos> path = FindPathToTargetCells(a, scanFrom, targets, BLOCK_STATIONARY, &cost);
    if (botLog_)
        LogLine("bot: harvest search actor %lu at %d,%d from %d,%d (dock %d, empty %d) targets %d -> %d,%d (path %d)", (unsigned long)a.id, a.cell.X(), a.cell.Y(),
                scanFrom.X(), scanFrom.Y(), dock, int(HarvIsEmpty(a)), int(targets.size()), path.empty() ? -1 : path[0].X(), path.empty() ? -1 : path[0].Y(), int(path.size()));
    if (path.empty())
        return false;
    *out = path[0];
    return true;
}

void SimWorld::HarvesterTick(int player, int mod)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotHarvInfo& info = botHarvs_[size_t(m.idx)];
    BotHarvState& s = botHarvState_[size_t(player) * botHarvs_.size() + size_t(m.idx)];
    --s.respondCooldown;
    if (harvResources_.Count() == 0) // resourceLayer.IsEmpty
        return;
    if (s.firstTick)
    {
        const BotPlayer& bp = botPlayerState_[size_t(player)];
        for (size_t k = 0; k < botMods_.size() && s.resourceMapMod < 0; ++k)
            if (botMods_[k].kind == BK_RESMAP && bp.enabled[k])
                s.resourceMapMod = int(k);
        s.firstTick = false;
    }

    // Find idle harvesters and give them orders. PERF: FindNextResource is expensive, so only one search per tick -- the
    // `while (TryPop(out hno) && !searched)` pops one harvester more after the search and drops it.
    bool searched = false;
    while (!s.needingOrders.empty())
    {
        const int h = s.needingOrders.back();
        s.needingOrders.pop_back();
        if (searched)
            break;
        Actor& a = actors_[size_t(h)];
        // HarvestIfAble
        if (a.isDead || !a.inWorld || a.mobileType < 0)
            continue;
        if (!BotIdle(a))
        {
            // ignore this actor if FindAndDeliverResources is working fine or it is performing a different activity
            if (strcmp(a.current->Name(), "FindAndDeliverResources") != 0 ||
                !static_cast<FindAndDeliverResourcesActivity*>(a.current)->LastSearchFailed())
                continue;
        }
        BotHarvWrap* wrap = NULL;
        const int at = s.harvesters.Find(h);
        if (at >= 0)
            wrap = &s.harvesters.entries[size_t(at)].value;
        if (wrap && wrap->noResourcesCooldown > 1)
        {
            --wrap->noResourcesCooldown;
            continue;
        }
        CPos patch;
        if (HarvesterFindNext(player, mod, a, &patch))
        {
            BotOrder& o = BotQueueOrder(player, BOT_HARVEST, h);
            o.cell = patch;
        }
        else if (wrap)
            wrap->noResourcesCooldown = info.noResourcesMultiplier;
        searched = true;
    }

    if (--s.scanIdleTicks <= 0)
    {
        s.scanIdleTicks = info.scanIdle;
        // FindIdleHarvester: forget what cannot be ordered, adopt new harvesters (ActorID order), stack all in dictionary order
        std::vector<int> toRemove;
        for (size_t i = 0; i < s.harvesters.entries.size(); ++i)
        {
            const int k = s.harvesters.entries[i].key;
            if (k >= 0 && (actors_[size_t(k)].ownerIndex != player || actors_[size_t(k)].isDead || !actors_[size_t(k)].inWorld))
                toRemove.push_back(k);
        }
        for (size_t i = 0; i < toRemove.size(); ++i)
            s.harvesters.Remove(toRemove[i]);
        for (size_t i = 0; i < actors_.size(); ++i)
        {
            const Actor& a = actors_[i];
            if (a.eco < 0 || !EcoOf(a).harvester || a.ownerIndex != player || a.isDead || !a.inWorld || s.harvesters.Find(int(i)) >= 0)
                continue;
            BotHarvWrap w = { 0 };
            s.harvesters.Set(int(i), w);
        }
        s.needingOrders.clear();
        for (size_t i = 0; i < s.harvesters.entries.size(); ++i)
            if (s.harvesters.entries[i].key >= 0)
                s.needingOrders.push_back(s.harvesters.entries[i].key);

        // Fewer harvesters than refineries: build a new one through the first enabled IBotRequestUnitProduction
        if (UnitBuilderRequested(player, "") >= 0 && !info.harvesters.empty())
        {
            const int harvsNum = BotCountAlive(s.harvesterIdx);
            const bool tooLow = harvsNum < info.initialHarvesters || harvsNum < BotCountAlive(s.refineryIdx);
            if (tooLow)
            {
                const std::string& type = info.harvesters[size_t(botRandom_.Next(int(info.harvesters.size())))];
                if (UnitBuilderRequested(player, type) == 0)
                    UnitBuilderRequest(player, type);
            }
        }
    }

    if (--s.scanLowTicks <= 0)
    {
        s.scanLowTicks = info.scanLowEffect;
        if (s.resourceMapMod >= 0)
            HarvesterLowEffect(player, mod);
    }
}

// FindAndOrderLowEffectHarvesterOnResourceMap: with a ResourceMap that counts no resource cell (d2k: "spice" is not the
// layer's "Spice") no index lacks harvesters, so no order and no draw follows; the general case is ported.
void SimWorld::HarvesterLowEffect(int player, int mod)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotHarvInfo& info = botHarvs_[size_t(m.idx)];
    BotHarvState& s = botHarvState_[size_t(player) * botHarvs_.size() + size_t(m.idx)];
    const BotMod& rmMod = botMods_[size_t(s.resourceMapMod)];
    const BotResState& rs = botResState_[size_t(player) * botRess_.size() + size_t(rmMod.idx)];
    if (rs.indices.empty())
        return;
    const int sideSq = rs.sideLength * rs.sideLength;

    struct Lack { int attraction, lack; CPos center; };
    std::vector<Lack> lacking;
    int worstCount = 0x7FFFFFFF;
    bool hasWorst = false;
    CPos worst = CPos::Make(0, 0, 0);
    for (size_t i = 0; i < rs.indices.size(); ++i)
    {
        const BotIndice& ind = rs.indices[i];
        int attraction = sideSq >> 5; // initial attraction
        attraction += ind.resourceCells - ind.harvesters * info.cellsPerHarvester;
        int lack = attraction > 0 ? attraction / info.cellsPerHarvester : (attraction == 0 && ind.resourceCells > 0 ? 1 : -1);
        attraction >>= 1;
        if (ind.refineries <= 0 && lack > 0)
            lack = 1;
        if (ind.enemyBases > 0 || ind.enemyUnits > 0)
            attraction -= sideSq << 4;
        else
        {
            // GetNearbyIndicesThreat
            int nearbyBase = 0, nearbyUnit = 0;
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                {
                    const int off = ind.ix + dx + (ind.iy + dy) * rs.columns;
                    if (off != int(i) && off >= 0 && off < int(rs.indices.size()))
                    {
                        nearbyBase += rs.indices[size_t(off)].enemyBases - rs.indices[size_t(off)].friendlyBases;
                        nearbyUnit += rs.indices[size_t(off)].enemyUnits - rs.indices[size_t(off)].friendlyUnits;
                    }
                }
            nearbyUnit = nearbyUnit > 0 ? nearbyUnit : 0;
            nearbyBase = nearbyBase > 0 ? nearbyBase : 0;
            if (nearbyBase + nearbyUnit > 0)
                attraction -= sideSq >> 5;
        }
        if (ind.refineries > 0)
            attraction += sideSq;
        if (ind.resourceCells > 0 && attraction > 0 && lack > 0)
        {
            Lack l = { attraction, lack, ind.resourceCenter };
            lacking.push_back(l);
        }
        if (lack < worstCount && lack < 0)
        {
            worstCount = lack;
            worst = ind.center;
            hasWorst = true;
        }
    }
    if (!hasWorst)
        return;
    if (!lacking.empty())
    {
        // an index with resource cells that lacks harvesters while another has too many: the reassignment (needs
        // valuable resources, which d2k's ResourceMap never counts)
        LogLine("simworld: HarvesterBotModule low-effect reassignment (not ported)");
        SimAbort();
    }
}

// HarvesterBotModule.RespondToAttack
void SimWorld::HarvesterRespond(int player, int mod, Actor& self, int attacker)
{
    const BotMod& m = botMods_[size_t(mod)];
    const BotHarvInfo& info = botHarvs_[size_t(m.idx)];
    BotHarvState& s = botHarvState_[size_t(player) * botHarvs_.size() + size_t(m.idx)];
    if (s.respondCooldown > 0 || !Has(info.harvesters, self.type) || attacker < 0 || actors_[size_t(attacker)].isDead)
        return;
    // attacker.AppearsHostileTo(self): an enemy of the harvester's owner
    if (actors_[size_t(attacker)].ownerIndex < 0 || Relationship(actors_[size_t(attacker)].ownerIndex, self.ownerIndex) != 1)
        return;
    if (self.reservedHost >= 0) // dockClientManager.ReservedHostActor != null
        return;
    s.respondCooldown = 30;
    const int dock = ClosestDock(self, true, true);
    if (dock >= 0)
    {
        BotOrder& o = BotQueueOrder(player, BOT_DOCK, self.index);
        o.target = dock;
    }
}

// ResourceLayer.CellChanged: a resource appeared in (or vanished from) a cell.
void SimWorld::HarvesterCellChanged(int cellIndex, bool hasResource)
{
    if (botHarvs_.empty())
        return;
    if (hasResource)
        harvResources_.Set(cellIndex, 1);
    else
        harvResources_.Remove(cellIndex);
}

} // namespace openra_port
