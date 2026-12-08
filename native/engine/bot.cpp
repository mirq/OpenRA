// engine/bot.cpp -- the campaign bot (SimWorld members): ModularBot and the BaseBuilderBotModule the mission
// script enables (03a / 03b above easy: Ordos.GrantCondition("base-rebuilder")), from PackBuilder's "bot" entry
// (BOT2, D2kBot.cs). Ported from
//   OpenRA.Mods.Common/Traits/Player/ModularBot.cs (Tick: modules, then ceil(n / MinOrderQuotientPerTick) orders),
//   OpenRA.Mods.Common/Traits/BotModules/BaseBuilderBotModule.cs (TraitEnabled, BotTick, SetRallyPoint,
//     ChooseRallyLocationNear, LocomotorsForProducibles, IsRallyPointValid, HasAdequateRefineryCount),
//   OpenRA.Mods.Common/Traits/BotModules/BotModuleLogic/BaseBuilderQueueManager.cs (Tick, TickQueue,
//     GetProducibleBuilding, ChooseBuildingToBuild, ChooseBuildLocation, FindPos),
//   OpenRA.Mods.Common/ActorIndex.cs (HashSet<Actor> order), OpenRA.Mods.Common/AIUtils.cs (FindQueuesByCategory),
//   OpenRA.Mods.Common/Traits/Buildings/BuildingUtils.cs (IsCellBuildable), Util.Shuffle (lazy Fisher-Yates),
//   OpenRA.Mods.Common/Traits/Player/ProductionQueue.cs (CancelProduction),
//   OpenRA.Mods.Common/Scripting/Properties/PlayerConditionProperties.cs (GrantCondition).
// World.LocalRandom: the bot modules draw from botRandom_ = MersenneTwister(0), as OpenRA.WorldHarness gives them
// (BotTickSwap): OpenRA seeds LocalRandom from the clock and shares it with cosmetic code.
// Not modelled (PackBuilder refuses them): defenses, naval production, refinery selling, plugs / variants,
// building delays, ResourceMapBotModule, base expansion modules (d2k has none: BaseExpansionModules is empty).
#include "simworld.h"

#include <algorithm>
#include <string.h>

#include "log.h"
#include "pack.h"

namespace openra_port {

namespace {

struct BotReader
{
    const uint8_t* p;
    const uint8_t* end;
    bool ok;

    bool Need(size_t n)
    {
        if (!ok || size_t(end - p) < n)
            ok = false;
        return ok;
    }
    int U8() { return Need(1) ? *p++ : 0; }
    int U16()
    {
        if (!Need(2))
            return 0;
        const int v = PackFile::ReadU16(p);
        p += 2;
        return v;
    }
    int32_t S32()
    {
        if (!Need(4))
            return 0;
        const int32_t v = int32_t(PackFile::ReadU32(p));
        p += 4;
        return v;
    }
    std::string Str()
    {
        const int n = U8();
        if (!Need(size_t(n)))
            return std::string();
        std::string s(reinterpret_cast<const char*>(p), size_t(n));
        p += n;
        return s;
    }
    void Strs(std::vector<std::string>* out)
    {
        out->resize(size_t(U8()));
        for (size_t i = 0; i < out->size(); ++i)
            (*out)[i] = Str();
    }
};

bool Has(const std::vector<std::string>& v, const std::string& s)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == s)
            return true;
    return false;
}

int Lookup(const std::vector<std::pair<std::string, int> >& v, const std::string& k, bool* found)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i].first == k)
        {
            *found = true;
            return v[i].second;
        }
    *found = false;
    return 0;
}

int CountNamed(const std::vector<SimActor>& actors, const std::vector<int>& indices, const std::string& name)
{
    int n = 0;
    for (size_t i = 0; i < indices.size(); ++i)
        if (actors[size_t(indices[i])].type == name)
            ++n;
    return n;
}

int64_t CellDistSq(CPos a, CPos b)
{
    const int64_t dx = a.X() - b.X(), dy = a.Y() - b.Y();
    return dx * dx + dy * dy;
}

// Enumerable.OrderBy / OrderByDescending: a stable sort by key.
struct ByKey
{
    const std::vector<int64_t>* keys;
    bool descending;
    bool operator()(int a, int b) const
    {
        return descending ? (*keys)[size_t(a)] > (*keys)[size_t(b)] : (*keys)[size_t(a)] < (*keys)[size_t(b)];
    }
};

void StableOrder(const std::vector<CPos>& cells, const std::vector<int64_t>& keys, bool descending, std::vector<CPos>* out)
{
    std::vector<int> idx(cells.size());
    for (size_t i = 0; i < idx.size(); ++i)
        idx[i] = int(i);
    ByKey k = { &keys, descending };
    std::stable_sort(idx.begin(), idx.end(), k);
    out->resize(cells.size());
    for (size_t i = 0; i < idx.size(); ++i)
        (*out)[i] = cells[size_t(idx[i])];
}

} // namespace

void SimWorld::DotNetSet::Add(int v)
{
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i] == v)
            return;
    if (!freeList.empty())
    {
        entries[size_t(freeList.back())] = v;
        freeList.pop_back();
    }
    else
        entries.push_back(v);
}

void SimWorld::DotNetSet::Remove(int v)
{
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i] == v)
        {
            entries[i] = -1;
            freeList.push_back(int(i));
            return;
        }
}

bool SimWorld::LoadBot(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("bot");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_BOT2)
    {
        snprintf(err, errLen, "bot entry missing (rebuild the mission pack)");
        return false;
    }
    std::vector<uint8_t> buf(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "bot entry unreadable");
        return false;
    }
    BotReader r = { &buf[0], &buf[0] + buf.size(), true };
    botPlayers_.resize(size_t(r.U8()));
    for (size_t i = 0; i < botPlayers_.size(); ++i)
        botPlayers_[i] = uint8_t(r.U8());
    resourceMapInterval_ = r.S32();
    resourcesValuable_ = r.U8() != 0; // BOT2: the ResourceMapModule's ValuableResourceTypes match the resource type
    botModules_.resize(size_t(r.U8()));
    for (size_t m = 0; m < botModules_.size() && r.ok; ++m)
    {
        BotModuleInfo& b = botModules_[m];
        b.condition = r.Str();
        std::vector<std::string> defense;
        r.Strs(&b.categories);
        r.Strs(&defense);
        b.categories.insert(b.categories.end(), defense.begin(), defense.end());
        r.Strs(&b.conyards);
        r.Strs(&b.refineries);
        r.Strs(&b.powers);
        r.Strs(&b.productions);
        r.Strs(&b.techs);
        r.Strs(&b.silos);
        r.Strs(&b.defenses);
        int* ints[] = { &b.minBaseRadius, &b.maxBaseRadius, &b.minExcessPower, &b.maxExcessPower, &b.excessPowerIncrement,
                        &b.excessPowerThreshold, &b.initialRefineries, &b.additionalRefineries, &b.inactiveDelay,
                        &b.activeDelay, &b.randomBonusDelay, &b.maxFailed, &b.maxResourceCells, &b.newProductionCash,
                        &b.newProductionChance, &b.rallyScanRadius, &b.minCash, &b.rallyInterval, &b.resourceInterval,
                        &b.tolerateOnCash };
        for (size_t k = 0; k < sizeof(ints) / sizeof(ints[0]); ++k)
            *ints[k] = r.S32();
        b.expansionTolerate.resize(size_t(r.U8()));
        for (size_t k = 0; k < b.expansionTolerate.size(); ++k)
            b.expansionTolerate[k] = r.S32();
        b.forceExpansionTolerate.resize(size_t(r.U8()));
        for (size_t k = 0; k < b.forceExpansionTolerate.size(); ++k)
            b.forceExpansionTolerate[k] = r.S32();
        b.fractions.resize(size_t(r.U8()));
        for (size_t k = 0; k < b.fractions.size(); ++k)
        {
            b.fractions[k].first = r.Str();
            b.fractions[k].second = r.S32();
        }
        b.limits.resize(size_t(r.U8()));
        for (size_t k = 0; k < b.limits.size(); ++k)
        {
            b.limits[k].first = r.Str();
            b.limits[k].second = r.S32();
        }
    }
    botBuildings_.resize(size_t(r.U16()));
    for (size_t i = 0; i < botBuildings_.size(); ++i)
    {
        botBuildings_[i].first = r.Str();
        botBuildings_[i].second.power = r.S32();
        botBuildings_[i].second.unsupported = r.U8() != 0;
    }
    if (!r.ok || r.p != r.end || botPlayers_.size() != players_.size())
    {
        snprintf(err, errLen, "bot entry malformed");
        return false;
    }
    bots_.assign(players_.size() * (botModules_.empty() ? 1 : botModules_.size()), BotState());
    botQueued_.assign(players_.size(), std::vector<BotOrder>());
    botResourceMapTicked_.assign(players_.size(), 0);
    for (size_t i = 0; i < actors_.size(); ++i) // the map actors joined the ActorIndexes in ActorID order
        if (actors_[i].inWorld)
            BotIndexAdded(int(i));
    return true;
}

// PlayerConditionProperties.GrantCondition -> ExternalCondition.GrantCondition; the module requiring the
// condition is enabled: BaseBuilderBotModule.TraitEnabled draws its initial delays.
int SimWorld::GrantPlayerCondition(int player, const char* condition)
{
    // every module requiring the condition is enabled (harkonnen-06b's OrdosMain runs two at once)
    bool any = false;
    for (size_t m = 0; m < botModules_.size(); ++m)
    {
        if (botModules_[m].condition != condition)
            continue;
        any = true;
        BotState& b = bots_[size_t(player) * botModules_.size() + m];
        if (!b.enabled)
        {
            const BotModuleInfo& info = botModules_[m];
            b.enabled = true;
            b.firstTick = true;
            // SellRefineryInterval < 0 (PackBuilder): sellRefineryTick = 0, no draw
            b.builders.assign(info.categories.size(), BotBuilder());
            for (size_t k = 0; k < b.builders.size(); ++k)
            {
                b.builders[k].waitTicks = b.builders[k].failCount = 0;
                b.builders[k].hasKeepsFailing = false;
            }
            b.currentBuilder = 0;
            b.hasResourceCenter = false;
        }
    }
    return any ? ++conditionTokens_ : -1;
}

bool SimWorld::BotNameIn(const std::vector<std::string>& v, const Actor& a) const { return Has(v, a.type); }

int SimWorld::BotPower(int tmpl) const
{
    for (size_t i = 0; i < botBuildings_.size(); ++i)
        if (botBuildings_[i].first == templateNames_[size_t(tmpl)])
        {
            if (botBuildings_[i].second.unsupported)
            {
                LogLine("simworld: the bot chose a plug / building variant (not ported)");
                SimAbort();
            }
            return botBuildings_[i].second.power;
        }
    return 0;
}

// The ActorIndex.OwnerAndNamesAndTrait<BuildingInfo> sets of every bot module (World.ActorAdded).
void SimWorld::BotIndexAdded(int index)
{
    const Actor& a = actors_[size_t(index)];
    if (a.ownerIndex < 0 || a.eco < 0 || !EcoOf(a).isBuilding || botModules_.empty())
        return;
    // each module's ActorIndexes (created with the module: tracked whether it is enabled or not)
    for (size_t k = 0; k < botModules_.size(); ++k)
    {
        const BotModuleInfo& m = botModules_[k];
        BotState& b = bots_[size_t(a.ownerIndex) * botModules_.size() + k];
        if (BotNameIn(m.refineries, a))
            b.refineries.Add(index);
        if (BotNameIn(m.powers, a))
            b.powers.Add(index);
        if (BotNameIn(m.conyards, a))
            b.conyards.Add(index);
        if (BotNameIn(m.productions, a))
            b.productions.Add(index);
    }
}

void SimWorld::BotIndexRemoved(int index)
{
    const Actor& a = actors_[size_t(index)];
    if (a.ownerIndex < 0 || bots_.empty())
        return;
    for (size_t k = 0; k < botModules_.size(); ++k)
    {
        BotState& b = bots_[size_t(a.ownerIndex) * botModules_.size() + k];
        b.refineries.Remove(index);
        b.powers.Remove(index);
        b.conyards.Remove(index);
        b.productions.Remove(index);
    }
}

void SimWorld::BotQueue(int player, int kind, int actor, int tmpl, CPos cell)
{
    BotOrder o;
    o.kind = kind;
    o.player = player;
    o.actor = actor;
    o.tmpl = tmpl;
    o.cell = cell;
    o.issued = 0;
    botQueued_[size_t(player)].push_back(o);
}

// ModularBot.Tick (the player actor's ITick, before its production queues).
void SimWorld::BotTick(int player)
{
    if (size_t(player) >= botPlayers_.size() || !botPlayers_[size_t(player)])
        return;
    // ResourceMapBotModule.BotTick (no ConditionalTrait: it ticks for every active bot, first in module
    // order): its first tick draws updateResourceMapInterval; the rest only updates its own map.
    if (resourceMapInterval_ >= 0 && !botResourceMapTicked_[size_t(player)])
    {
        botResourceMapTicked_[size_t(player)] = 1;
        botRandom_.Next(resourceMapInterval_, resourceMapInterval_ << 1);
    }
    // the enabled BaseBuilderBotModules, in trait (export) order
    for (size_t m = 0; m < botModules_.size(); ++m)
        if (bots_[size_t(player) * botModules_.size() + m].enabled)
        {
            botCur_ = int(m);
            BaseBuilderTick(player);
        }
    std::vector<BotOrder>& q = botQueued_[size_t(player)];
    const size_t n = (q.size() + 4) / 5; // MinOrderQuotientPerTick 5
    for (size_t i = 0; i < n && !q.empty(); ++i)
    {
        q.front().issued = worldTick_; // World.IssueOrder: the next net frame after this tick
        botIssued_.push_back(q.front());
        q.erase(q.begin());
    }
}

void SimWorld::ApplyBotOrders(long tick, long issuedUpTo)
{
    for (size_t i = 0; i < botIssued_.size();)
    {
        const BotOrder o = botIssued_[i];
        if (o.issued > issuedUpTo || OrderTick(o.issued) != tick)
        {
            ++i;
            continue;
        }
        botIssued_.erase(botIssued_.begin() + long(i));
        LogLine("bot: tick %ld order %d actor %d %s %d,%d (issued %ld)", tick, o.kind, o.actor,
                o.tmpl >= 0 ? templateNames_[size_t(o.tmpl)].c_str() : "-", o.cell.X(), o.cell.Y(), o.issued);
        const char* type = o.tmpl >= 0 ? templateNames_[size_t(o.tmpl)].c_str() : "";
        if (o.kind == BOT_START)
            StartProduction(o.player, type, 1);
        else if (o.kind == BOT_PLACE)
            PlaceBuilding(o.player, type, o.cell);
        else if (o.kind == BOT_CANCEL)
            CancelProduction(o.player, type, 1);
        else if (o.kind == BOT_RALLY && actors_[size_t(o.actor)].inWorld)
            SetRallyPoint(o.actor, o.cell);
    }
}

void SimWorld::CancelProduction(int player, const char* type, int count)
{
    const int tmpl = TemplateIndex(type);
    for (int q = 0; q < QueueCount(player) && tmpl >= 0; ++q)
    {
        EcoQueue& p = players_[size_t(player)].queues[size_t(q)];
        if (!p.enabled)
            continue;
        for (int n = 0; n < count; ++n)
        {
            int last = -1;
            for (size_t i = 0; i < p.queue.size(); ++i)
                if (p.queue[i].tmpl == tmpl)
                    last = int(i);
            if (last < 0)
                break;
            RefundItem(player, p.queue[size_t(last)]);
            p.queue.erase(p.queue.begin() + last); // EndProduction
        }
    }
}

// BuildingUtils.IsCellBuildable(cell, null, bi): in the map, no actor, no building, the building's terrain.
bool SimWorld::BotCellBuildable(const EcoInfo& e, CPos c) const
{
    if (!CanStayInCell(c))
        return false;
    if (!e.allowInvalidPlacement)
    {
        std::vector<uint32_t> ids;
        std::vector<int> subs;
        map_.GetInfluenceAt(c, &ids, &subs);
        if (!ids.empty())
            return false;
    }
    if (AnyBuildingAt(c, -1))
        return false;
    return (e.terrainTypes & (uint64_t(1) << terrain_[CellIndex(c)])) != 0;
}

// BaseBuilderBotModule.IsRallyPointValid
bool SimWorld::BotRallyPointValid(const Actor& producer, CPos cell, const std::vector<int>& locomotors) const
{
    for (size_t i = 0; i < locomotors.size(); ++i)
    {
        const Locomotor& l = locomotors_[size_t(locomotors[i])];
        if (!l.hpfImmovable || !l.hpfImmovable->PathExists(producer.cell, cell)) // PathMightExistForLocomotorBlockedByImmovable
            return false;
    }
    return !EcoOf(producer).isBuilding || BotCellBuildable(EcoOf(producer), cell);
}

// BaseBuilderBotModule.SetRallyPoint (+ LocomotorsForProducibles, ChooseRallyLocationNear)
void SimWorld::BotSetRallyPoint(int player, int index)
{
    const Actor& rp = actors_[size_t(index)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    // LocomotorsForProducibles: the player's queues of the producer's Produces types, their BuildableItems'
    // Mobile locomotors, in the world's Locomotor order.
    std::vector<int> locos;
    const std::vector<std::string>& produces = EcoOf(rp).produces;
    std::vector<uint8_t> used(locomotors_.size(), 0);
    for (int q = 0; q < QueueCount(player); ++q)
    {
        if (!Has(produces, players_[size_t(player)].queues[size_t(q)].type))
            continue;
        std::vector<std::string> items;
        BuildableItemsAt(player, q, &items);
        for (size_t i = 0; i < items.size(); ++i)
        {
            const int l = TemplateEco(TemplateIndex(items[i].c_str())).locomotor;
            if (l >= 0 && size_t(l) < used.size())
                used[size_t(l)] = 1;
        }
    }
    const std::vector<int>& bulk = EcoOf(rp).bulkLocomotors; // the starport's BulkProductionQueue (not modelled)
    for (size_t i = 0; i < bulk.size(); ++i)
        if (size_t(bulk[i]) < used.size())
            used[size_t(bulk[i])] = 1;
    for (size_t l = 0; l < used.size(); ++l)
        if (used[l])
            locos.push_back(int(l));

    bool needs = rp.rallyPath.empty();
    if (!needs)
        needs = !BotRallyPointValid(rp, rp.rallyPath[0], locos);
    if (!needs)
        return;
    std::vector<CPos> cells, valid;
    FindTilesInAnnulus(rp.cell, 0, m.rallyScanRadius, &cells); // Map.FindTilesInCircle
    for (size_t i = 0; i < cells.size(); ++i)
        if (BotRallyPointValid(rp, cells[i], locos))
            valid.push_back(cells[i]);
    const CPos cell = valid.empty() ? rp.cell : valid[size_t(botRandom_.Next(int(valid.size())))];
    BotQueue(player, BOT_RALLY, index, -1, cell);
}

// BaseBuilderBotModule.GetRandomBaseCenter: a random live construction yard's location (initialBaseCenter
// stays (0, 0): no module calls UpdatedBaseCenter here).
int SimWorld::BotRandomBaseCenter(int player, CPos* out)
{
    std::vector<int> alive;
    const BotState& b = bots_[BotSlot(player)];
    for (size_t i = 0; i < b.conyards.entries.size(); ++i)
        if (b.conyards.entries[i] >= 0 && !actors_[size_t(b.conyards.entries[i])].isDead)
            alive.push_back(b.conyards.entries[i]);
    *out = alive.empty() ? CPos::Make(0, 0, 0) : actors_[size_t(alive[size_t(botRandom_.Next(int(alive.size())))])].cell;
    return 0;
}

// BaseBuilderBotModule.BotTick
void SimWorld::BaseBuilderTick(int player)
{
    BotState& b = bots_[BotSlot(player)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    if (b.firstTick)
    {
        // TraitEnabled's draws, redone with the bot stream before the first tick (as the harness does)
        b.assignTicks = botRandom_.Next(0, m.rallyInterval);
        b.resourceTicks = botRandom_.Next(0, m.resourceInterval);
        b.firstTick = false; // ResourceMapModule: the ResourceMapBotModule (only ValuableResourceTypes is used)
    }

    if (--b.assignTicks <= 0)
    {
        b.assignTicks = m.rallyInterval > 2 ? m.rallyInterval : 2;
        for (size_t i = 0; i < actors_.size(); ++i) // ActorsWithTrait<RallyPoint> (ActorID order), owner == player
            if (actors_[i].ownerIndex == player && actors_[i].eco >= 0 && EcoOf(actors_[i]).rallyPoint && !Disposed(actors_[i]))
                b.rallyStack.push_back(int(i));
    }
    else
    {
        const int count = int(b.rallyStack.size());
        const int updates = count / b.assignTicks + (count % b.assignTicks != 0 ? 1 : 0); // IntegerDivisionRoundingAwayFromZero
        for (int i = 0; i < updates; ++i)
        {
            const int rp = b.rallyStack.back();
            b.rallyStack.pop_back();
            if (actors_[size_t(rp)].ownerIndex == player && !(actors_[size_t(rp)].disposing || !actors_[size_t(rp)].inWorld))
                BotSetRallyPoint(player, rp);
        }
    }

    if (--b.resourceTicks <= 0)
    {
        b.resourceTicks = m.resourceInterval;
        int best = -0x7FFFFFFF - 1;
        int bestConyard = -1;
        for (size_t k = 0; k < b.conyards.entries.size(); ++k)
        {
            const int c = b.conyards.entries[k];
            if (c < 0 || actors_[size_t(c)].isDead)
                continue;
            std::vector<CPos> cells;
            FindTilesInAnnulus(actors_[size_t(c)].cell, m.minBaseRadius, m.maxBaseRadius, &cells);
            bool any = false;
            for (size_t i = 0; i < cells.size() && !any && resourcesValuable_; ++i)
                any = resources_[CellIndex(cells[i])] > 0;
            if (!any)
                continue;
            std::vector<int> near;
            FindActorsInCircle(actors_[size_t(c)].pos, m.maxBaseRadius * 1024, &near);
            int refs = 0, enemies = 0;
            for (size_t i = 0; i < near.size(); ++i)
            {
                const Actor& a = actors_[size_t(near[i])];
                if (a.ownerIndex == player && BotNameIn(m.refineries, a))
                    ++refs;
                if (a.ownerIndex >= 0 && (Relationship(a.ownerIndex, player) & 1) != 0)
                    ++enemies;
            }
            const int suitable = -enemies - refs;
            if (suitable > best)
            {
                best = suitable;
                bestConyard = c;
            }
        }
        b.hasResourceCenter = bestConyard >= 0;
        if (bestConyard >= 0)
            b.resourceCenter = actors_[size_t(bestConyard)].cell;
    }

    b.beingProduced.clear();
    bool findQueue = false;
    const EcoPlayer& pl = players_[size_t(player)];
    for (size_t i = 0, bi = size_t(b.currentBuilder); i < b.builders.size(); ++i)
    {
        if (++bi >= b.builders.size())
            bi = 0;
        --b.builders[bi].waitTicks;
        bool any = false;
        for (size_t qo = 0; qo < players_.size(); ++qo)
        for (size_t q = 0; q < players_[qo].queues.size() && players_[qo].actorOwner == player; ++q)
        {
            const EcoQueue& eq = players_[qo].queues[q];
            if (eq.type != m.categories[bi] || !eq.enabled)
                continue;
            any = true;
            if (pl.cash + pl.resources < m.minCash || eq.queue.empty())
                continue;
            const int item = eq.queue[0].tmpl;
            bool found = false;
            for (size_t k = 0; k < b.beingProduced.size() && !found; ++k)
                if (b.beingProduced[k].first == item)
                {
                    ++b.beingProduced[k].second;
                    found = true;
                }
            if (!found)
                b.beingProduced.push_back(std::make_pair(item, 1));
        }
        if (any && !findQueue)
        {
            b.currentBuilder = int(bi);
            findQueue = true;
        }
    }
    BuilderTick(player, b.currentBuilder);
}

// BaseBuilderQueueManager.Tick
void SimWorld::BuilderTick(int player, int builder)
{
    BotState& b = bots_[BotSlot(player)];
    BotBuilder& u = b.builders[size_t(builder)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    if (u.failCount >= m.maxFailed)
    {
        // BaseExpansionModules is an empty array (not null): with a failing base centre, failCount resets.
        if (u.hasKeepsFailing)
            u.failCount = 0;
        if (u.failCount >= m.maxFailed)
            return;
    }
    // waterState: DontCheck (no NavalProductionTypes)
    if (u.waitTicks > 0)
        return;

    std::vector<int> buildings; // ActorsHavingTrait<Building>, owner == player (ActorID order)
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].ownerIndex == player && actors_[i].inWorld && actors_[i].eco >= 0 && EcoOf(actors_[i]).isBuilding)
            buildings.push_back(int(i));
    const int threshold = m.excessPowerThreshold < 1 ? 1 : m.excessPowerThreshold;
    int minExcess = m.minExcessPower + m.excessPowerIncrement * (int(buildings.size()) / threshold);
    minExcess = minExcess < m.minExcessPower ? m.minExcessPower : minExcess > m.maxExcessPower ? m.maxExcessPower : minExcess;

    bool queuedThisTick = false, active = false;
    // AIUtils.FindQueuesByCategory: the queues of the player actors this player owns, in ActorID (player) order
    for (size_t qo = 0; qo < players_.size(); ++qo)
    {
        const EcoPlayer& pl = players_[qo];
        if (pl.actorOwner != player)
            continue;
        for (size_t q = 0; q < pl.queues.size(); ++q)
            if (pl.queues[q].type == m.categories[size_t(builder)] && pl.queues[q].enabled &&
                BuilderTickQueue(player, builder, int(qo), int(q), buildings, &queuedThisTick))
                active = true;
    }
    (void)minExcess;
    const int randomFactor = botRandom_.Next(0, m.randomBonusDelay);
    u.waitTicks = (active ? m.activeDelay : m.inactiveDelay) + randomFactor;
}

// BaseBuilderQueueManager.TickQueue
// queueOwner: the player whose player actor holds the queue (the bot's own, or one handed over to it: its BuildableItems
// are then the bot player's, as for its own queue of that type).
bool SimWorld::BuilderTickQueue(int player, int builder, int queueOwner, int queue, const std::vector<int>& buildings, bool* queuedThisTick)
{
    BotState& b = bots_[BotSlot(player)];
    BotBuilder& u = b.builders[size_t(builder)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    const EcoPlayer& pl = players_[size_t(player)];
    const EcoQueue& q = players_[size_t(queueOwner)].queues[size_t(queue)];
    const ProductionItem* current = q.queue.empty() ? NULL : &q.queue[0];

    if (!current && u.failCount < m.maxFailed)
    {
        if (pl.cash + pl.resources < m.minCash || *queuedThisTick)
            return false;
        const int threshold = m.excessPowerThreshold < 1 ? 1 : m.excessPowerThreshold;
        int minExcess = m.minExcessPower + m.excessPowerIncrement * (int(buildings.size()) / threshold);
        minExcess = minExcess < m.minExcessPower ? m.minExcessPower : minExcess > m.maxExcessPower ? m.maxExcessPower : minExcess;
        const int item = ChooseBuildingToBuild(player, builder, queue, buildings, minExcess);
        if (item < 0)
            return false;
        if (queueOwner != player)
        {
            LogLine("simworld: a bot orders %s in a handed-over player actor's queue (not modelled)", templateNames_[size_t(item)].c_str());
            SimAbort();
        }
        BotQueue(player, BOT_START, -1, item, CPos::Make(0, 0, 0));
        *queuedThisTick = true;
    }
    else if (current && current->done)
    {
        const int tmpl = current->tmpl;
        const std::string& name = templateNames_[size_t(tmpl)];
        BotPower(tmpl); // aborts on a plug / variant
        if (Has(m.defenses, name))
        {
            LogLine("simworld: the bot places a defense %s (not ported)", name.c_str());
            SimAbort();
        }
        const bool refinery = Has(m.refineries, name);
        CPos location;
        const bool found = ChooseBuildLocation(player, builder, tmpl, refinery, &location);
        if (!found)
        {
            if (++u.failCount >= m.maxFailed)
            {
                BotQueue(player, BOT_CANCEL, -1, tmpl, CPos::Make(0, 0, 0));
                u.lastFailed = name;
            }
        }
        else
        {
            u.failCount = 0;
            BotQueue(player, BOT_PLACE, -1, tmpl, location);
            if (Has(m.productions, name) || Has(m.techs, name) || refinery)
            {
                int numRef = refinery ? 1 : 0, numProd = Has(m.productions, name) ? 1 : 0, numTech = Has(m.techs, name) ? 1 : 0;
                for (size_t i = 0; i < b.refineries.entries.size(); ++i)
                    if (b.refineries.entries[i] >= 0 && !actors_[size_t(b.refineries.entries[i])].isDead)
                        ++numRef;
                for (size_t i = 0; i < b.productions.entries.size(); ++i)
                    if (b.productions.entries[i] >= 0 && !actors_[size_t(b.productions.entries[i])].isDead)
                        ++numProd;
                for (size_t i = 0; i < buildings.size(); ++i)
                    if (BotNameIn(m.techs, actors_[size_t(buildings[i])]))
                        ++numTech;
                const int tolerate = (pl.cash + pl.resources) / (m.tolerateOnCash > 1 ? m.tolerateOnCash : 1);
                if (numRef >= m.initialRefineries + m.additionalRefineries && numProd > 0 && !m.expansionTolerate.empty() &&
                    numProd + numTech - m.expansionTolerate[size_t(botRandom_.Next(int(m.expansionTolerate.size())))] - tolerate >= numRef &&
                    !m.forceExpansionTolerate.empty())
                    botRandom_.Next(int(m.forceExpansionTolerate.size())); // undeployEvenNoBase: no expansion module listens
            }
            return true;
        }
    }
    return true;
}

// BaseBuilderQueueManager.ChooseBuildingToBuild (GetProducibleBuilding, HasSufficientPowerForActor)
int SimWorld::ChooseBuildingToBuild(int player, int builder, int queue, const std::vector<int>& buildings, int minExcessPower)
{
    (void)builder;
    BotState& b = bots_[BotSlot(player)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    const EcoPlayer& pl = players_[size_t(player)];
    std::vector<std::string> buildable;
    BuildableItemsAt(player, queue, &buildable);
    const int excess = pl.powerProvided - pl.powerDrained; // PowerManager.ExcessPower

    // GetProducibleBuilding: buildables in the set and under their BuildingLimits; MaxBy or RandomOrDefault
    std::vector<int> avail;
#define BOT_AVAILABLE(set)                                                                                    \
    avail.clear();                                                                                            \
    for (size_t i = 0; i < buildable.size(); ++i)                                                             \
    {                                                                                                         \
        if (!Has(set, buildable[i]))                                                                          \
            continue;                                                                                         \
        bool limited;                                                                                         \
        const int limit = Lookup(m.limits, buildable[i], &limited);                                           \
        if (!limited || CountNamed(actors_, buildings, buildable[i]) < limit)                            \
            avail.push_back(TemplateIndex(buildable[i].c_str()));                                             \
    }
    BOT_AVAILABLE(m.powers)
    int power = -1;
    for (size_t i = 0; i < avail.size(); ++i) // MaxByOrDefault: the first maximum
        if (power < 0 || BotPower(avail[i]) > BotPower(power))
            power = avail[i];
    const int powerAmount = power >= 0 ? BotPower(power) : 0;

    if (pl.hasPower && excess < minExcessPower && power >= 0 && powerAmount > 0)
        return power;

    int refineryCount = 0, powerCount = 0, conyardCount = 0, productionCount = 0;
    for (size_t i = 0; i < b.refineries.entries.size(); ++i)
        refineryCount += b.refineries.entries[i] >= 0 && !actors_[size_t(b.refineries.entries[i])].isDead;
    for (size_t i = 0; i < b.powers.entries.size(); ++i)
        powerCount += b.powers.entries[i] >= 0 && !actors_[size_t(b.powers.entries[i])].isDead;
    for (size_t i = 0; i < b.conyards.entries.size(); ++i)
        conyardCount += b.conyards.entries[i] >= 0 && !actors_[size_t(b.conyards.entries[i])].isDead;
    for (size_t i = 0; i < b.productions.entries.size(); ++i)
        productionCount += b.productions.entries[i] >= 0 && !actors_[size_t(b.productions.entries[i])].isDead;
    const int optimal = productionCount > 0 ? m.initialRefineries + m.additionalRefineries : m.initialRefineries;
    const bool adequate = m.refineries.empty() || refineryCount >= optimal || powerCount == 0 || conyardCount == 0;
    // HasSufficientPowerForActor (against Info.MinimumExcessPower)
#define BOT_SUFFICIENT(t) (!pl.hasPower || BotPower(t) + excess >= m.minExcessPower)
#define BOT_RANDOM_AVAILABLE() (avail.empty() ? -1 : avail[size_t(botRandom_.Next(int(avail.size())))])

    if (!adequate) // RequestedRefineries: always empty (no expansion module)
    {
        BOT_AVAILABLE(m.refineries)
        const int refinery = BOT_RANDOM_AVAILABLE();
        if (refinery >= 0 && BOT_SUFFICIENT(refinery))
            return refinery;
        if (power >= 0 && refinery >= 0 && !BOT_SUFFICIENT(refinery))
            return power;
    }

    if (m.newProductionCash > 0 && pl.cash + pl.resources > m.newProductionCash && botRandom_.Next(100) < m.newProductionChance)
    {
        BOT_AVAILABLE(m.productions)
        const int production = BOT_RANDOM_AVAILABLE();
        if (production >= 0 && BOT_SUFFICIENT(production))
            return production;
        if (power >= 0 && production >= 0 && !BOT_SUFFICIENT(production))
            return power;
    }

    // naval production: never (no NavalProductionTypes)
    if (int64_t(pl.resources) * 5 > int64_t(pl.capacity) * 4) // Resources > 0.8 * ResourceCapacity
    {
        BOT_AVAILABLE(m.silos)
        const int silo = BOT_RANDOM_AVAILABLE();
        if (silo >= 0 && BOT_SUFFICIENT(silo))
            return silo;
        if (power >= 0 && silo >= 0 && !BOT_SUFFICIENT(silo))
            return power;
    }

    // BuildingFractions.Shuffle(LocalRandom): lazy Fisher-Yates, one draw per element taken
    std::vector<std::pair<std::string, int> > fr = m.fractions;
    for (size_t i = 0; i < fr.size(); ++i)
    {
        if (i + 1 < fr.size())
        {
            const int j = botRandom_.Next(int(fr.size() - i));
            std::swap(fr[i], fr[i + size_t(j)]);
        }
        const std::string& name = fr[i].first;
        if (!Has(buildable, name))
            continue;
        int count = CountNamed(actors_, buildings, name);
        const int t = TemplateIndex(name.c_str());
        for (size_t k = 0; k < b.beingProduced.size(); ++k)
            if (b.beingProduced[k].first == t)
                count += b.beingProduced[k].second; // BuildingsBeingProduced
        if (int64_t(count) * 100 > int64_t(fr[i].second) * int64_t(buildings.size()))
            continue;
        bool limited;
        const int limit = Lookup(m.limits, name, &limited);
        if (limited && limit <= count)
            continue;
        const int actor = TemplateIndex(name.c_str());
        if (pl.hasPower && (excess < minExcessPower || !BOT_SUFFICIENT(actor)))
            if (power >= 0 && powerAmount > 0)
                return power;
        return actor;
    }
#undef BOT_AVAILABLE
#undef BOT_SUFFICIENT
#undef BOT_RANDOM_AVAILABLE
    return -1;
}

// BaseBuilderQueueManager.ChooseBuildLocation's FindPos (no variants): annulus cells ordered by the distance
// to target (center != target), else lazily shuffled; the first placeable, close enough to the base.
bool SimWorld::BotFindPos(int player, int tmpl, CPos center, CPos target, int minRange, int maxRange, CPos* out)
{
    std::vector<CPos> cells;
    FindTilesInAnnulus(center, minRange, maxRange, &cells);
    const bool shuffle = center.bits == target.bits;
    if (!shuffle)
    {
        std::vector<int64_t> keys(cells.size());
        for (size_t i = 0; i < cells.size(); ++i)
            keys[i] = CellDistSq(cells[i], target);
        std::vector<CPos> sorted;
        StableOrder(cells, keys, false, &sorted);
        cells.swap(sorted);
    }
    for (size_t i = 0; i < cells.size(); ++i)
    {
        if (shuffle && i + 1 < cells.size())
        {
            const int j = botRandom_.Next(int(cells.size() - i));
            std::swap(cells[i], cells[i + size_t(j)]);
        }
        // World.CanPlaceBuilding(cell, ai, bi, null): every tile IsCellBuildable
        const EcoInfo& e = TemplateEco(tmpl);
        bool placeable = true;
        for (size_t k = 0; k < e.tiles.size() && placeable && !e.allowInvalidPlacement; ++k)
            placeable = BotCellBuildable(e, cells[i] + e.tiles[k]);
        if (!placeable)
            continue;
        if (!IsCloseEnoughToBase(player, tmpl, cells[i]))
            continue;
        *out = cells[i];
        return true;
    }
    return false;
}

// BaseBuilderQueueManager.ChooseBuildLocation (Building / Refinery; RequestedRefineries is always empty)
bool SimWorld::ChooseBuildLocation(int player, int builder, int tmpl, bool refinery, CPos* out)
{
    BotState& b = bots_[BotSlot(player)];
    BotBuilder& u = b.builders[size_t(builder)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    CPos baseCenter;
    BotRandomBaseCenter(player, &baseCenter);
    u.hasKeepsFailing = true; // (location, baseCenterKeepsFailing, variant) = ...: always a centre here
    if (refinery)
    {
        const CPos resourceCenter = u.failCount > 0 ? baseCenter : (b.hasResourceCenter ? b.resourceCenter : baseCenter);
        std::vector<CPos> annulus, nearby;
        FindTilesInAnnulus(resourceCenter, m.minBaseRadius, m.maxBaseRadius, &annulus);
        for (size_t i = 0; i < annulus.size(); ++i)
            if (resourcesValuable_ && resources_[CellIndex(annulus[i])] > 0)
                nearby.push_back(annulus[i]);
        int closest = -1;
        if (u.failCount <= 0)
        {
            // ClosestToIgnoringPath(CenterOfCell(resourceCenter)): MinBy squared distance, first minimum
            const WPos c = CenterOfCell(resourceCenter);
            int64_t best = 0;
            for (size_t i = 0; i < b.refineries.entries.size(); ++i)
            {
                const int r = b.refineries.entries[i];
                if (r < 0 || actors_[size_t(r)].isDead)
                    continue;
                const WPos p = actors_[size_t(r)].pos;
                const int64_t d = int64_t(p.x - c.x) * (p.x - c.x) + int64_t(p.y - c.y) * (p.y - c.y) + int64_t(p.z - c.z) * (p.z - c.z);
                if (closest < 0 || d < best)
                {
                    closest = r;
                    best = d;
                }
            }
        }
        if (closest < 0)
        {
            // nearbyResources.Shuffle(LocalRandom).Take(MaxResourceCellsToCheck), consumed lazily
            for (size_t i = 0; i < nearby.size() && int(i) < m.maxResourceCells; ++i)
            {
                if (i + 1 < nearby.size())
                {
                    const int j = botRandom_.Next(int(nearby.size() - i));
                    std::swap(nearby[i], nearby[i + size_t(j)]);
                }
                if (BotFindPos(player, tmpl, resourceCenter, nearby[i], m.minBaseRadius, m.maxBaseRadius, out))
                    return true;
            }
        }
        else
        {
            std::vector<int64_t> keys(nearby.size());
            for (size_t i = 0; i < nearby.size(); ++i)
                keys[i] = CellDistSq(nearby[i], actors_[size_t(closest)].cell);
            std::vector<CPos> sorted;
            StableOrder(nearby, keys, true, &sorted);
            for (size_t i = 0; i < sorted.size() && int(i) < m.maxResourceCells; ++i)
                if (BotFindPos(player, tmpl, resourceCenter, sorted[i], m.minBaseRadius, m.maxBaseRadius, out))
                    return true;
        }
    }
    return BotFindPos(player, tmpl, baseCenter, baseCenter, m.minBaseRadius, m.maxBaseRadius, out);
}

} // namespace openra_port
