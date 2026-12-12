// engine/bot.cpp -- the bots (SimWorld members): ModularBot, its module registry and the BaseBuilderBotModule, from
// PackBuilder's "bot3" entry (BOT3, D2kBot3.cs: the skirmish AIs, every module of the player actor) or "bot" (BOT2,
// D2kBot.cs: the campaign's conditional BaseBuilderBotModule, enabled by the mission script, converted into the same
// registry). The other modules live in botmods.cpp (UnitBuilder, McvManager, ResourceMap, Harvester); package B / C hook in
// at BotModuleTick / BotRespondToAttack. Ported from
//   OpenRA.Mods.Common/Traits/Player/ModularBot.cs (Tick: modules, then ceil(n / MinOrderQuotientPerTick) orders;
//     Damaged: the IBotRespondToAttack modules),
//   OpenRA.Mods.Common/Traits/BotModules/BaseBuilderBotModule.cs (TraitEnabled, BotTick, SetRallyPoint,
//     ChooseRallyLocationNear, LocomotorsForProducibles, IsRallyPointValid, HasAdequateRefineryCount, RespondToAttack,
//     GetRandomBaseCenter, GetDefenseBaseCenter),
//   OpenRA.Mods.Common/Traits/BotModules/BotModuleLogic/BaseBuilderQueueManager.cs (Tick, TickQueue,
//     GetProducibleBuilding, ChooseBuildingToBuild, ChooseBuildLocation, FindPos),
//   OpenRA.Mods.Common/ActorIndex.cs (HashSet<Actor> order), OpenRA.Mods.Common/AIUtils.cs (FindQueuesByCategory),
//   OpenRA.Mods.Common/Traits/Buildings/BuildingUtils.cs (IsCellBuildable), Util.Shuffle (lazy Fisher-Yates),
//   OpenRA.Mods.Common/Traits/Player/ProductionQueue.cs (CancelProduction),
//   OpenRA.Mods.Common/Scripting/Properties/PlayerConditionProperties.cs (GrantCondition),
//   OpenRA.Mods.Common/Traits/Health.cs (InflictDamage: the player actor's INotifyDamage).
// World.LocalRandom: the bot modules draw from botRandom_ = MersenneTwister(0), as OpenRA.WorldHarness gives them
// (BotTickSwap): OpenRA seeds LocalRandom from the clock and shares it with cosmetic code.
// Not modelled (PackBuilder / the loader refuse them): naval production, refinery selling, plugs / building variants,
// base expansion modules (d2k has none: BaseExpansionModules is an empty array), a producible type the pack left out.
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
    std::string Str16() // BOT3: u16 length
    {
        const int n = U16();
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

// BooleanExpression (OpenRA.Game/Support/VariableExpression.cs) of a RequiresCondition, reduced to what d2k's rules use:
// identifiers, true / false, !, &&, ||, parentheses. Anything else makes `ok` false (the loader refuses the pack).
struct CondParser
{
    const std::string& s;
    size_t p;
    const std::vector<std::pair<std::string, int> >& vars;
    bool ok;

    void Skip()
    {
        while (p < s.size() && s[p] == ' ')
            ++p;
    }
    bool Or()
    {
        bool v = And();
        for (Skip(); p + 1 < s.size() && s[p] == '|' && s[p + 1] == '|'; Skip())
        {
            p += 2;
            const bool r = And();
            v = v || r;
        }
        return v;
    }
    bool And()
    {
        bool v = Not();
        for (Skip(); p + 1 < s.size() && s[p] == '&' && s[p + 1] == '&'; Skip())
        {
            p += 2;
            const bool r = Not();
            v = v && r;
        }
        return v;
    }
    bool Not()
    {
        Skip();
        if (p < s.size() && s[p] == '!')
        {
            ++p;
            return !Not();
        }
        if (p < s.size() && s[p] == '(')
        {
            ++p;
            const bool v = Or();
            Skip();
            if (p < s.size() && s[p] == ')')
                ++p;
            else
                ok = false;
            return v;
        }
        const size_t b = p;
        while (p < s.size() && (isalnum(static_cast<unsigned char>(s[p])) || s[p] == '-' || s[p] == '_' || s[p] == '.'))
            ++p;
        if (b == p)
        {
            ok = false;
            return false;
        }
        const std::string id = s.substr(b, p - b);
        if (id == "true")
            return true;
        if (id == "false")
            return false;
        for (size_t i = 0; i < vars.size(); ++i)
            if (vars[i].first == id)
                return vars[i].second > 0;
        return false;
    }
};

// the module-info strings of the reflection tree
void Strs3(const BotVal& v, const char* name, std::vector<std::string>* out) { v.Strs(name, out); }

} // namespace

const char* SimWorld::BotOrderName(int kind)
{
    switch (kind)
    {
    case BOT_START: return "StartProduction";
    case BOT_PLACE: return "PlaceBuilding";
    case BOT_CANCEL: return "CancelProduction";
    case BOT_RALLY: return "SetRallyPoint";
    case BOT_MOVE: return "Move";
    case BOT_DEPLOY: return "DeployTransform";
    case BOT_HARVEST: return "Harvest";
    case BOT_DOCK: return "Dock";
    case BOT_ATTACKMOVE: return "AttackMove";
    case BOT_STOP: return "Stop";
    case BOT_ATTACK: return "Attack";
    case BOT_REPAIR: return "RepairBuilding";
    case BOT_SUPPORT: return "SupportPower";
    }
    return "?";
}

// ------------------------------------------------------------------ loading

bool SimWorld::LoadBot(const PackFile& pack, char* err, size_t errLen)
{
    const int idx3 = pack.FindEntry("bot3");
    if (idx3 >= 0 && pack.EntryType(idx3) == PACK_TYPE_BOT3)
        return LoadBot3(pack, idx3, err, errLen);
    const int idx = pack.FindEntry("bot");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_BOT2)
    {
        snprintf(err, errLen, "bot entry missing (rebuild the mission pack)");
        return false;
    }
    return LoadBot2(pack, idx, err, errLen);
}

bool SimWorld::LoadBot2(const PackFile& pack, int idx, char* err, size_t errLen)
{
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
    const int resourceMapInterval = r.S32();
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
        b.hasDelays = false;
        b.placeDefenseChance = 0; // BOT2: a defense is refused at placement (the campaign has none)
        b.tryMaintainDefenseRange = 5;
        b.resumeDelay = 1500;
        b.maxRefineryPerIndice = 2;
        b.sellInterval = -1;
        b.navalProduction = false;
    }
    const int buildingCount = r.U16();
    for (int i = 0; i < buildingCount; ++i)
    {
        const std::string name = r.Str();
        BotBuildingInfo bi;
        bi.power = r.S32();
        bi.flags = (r.U8() != 0 ? 128 : 0) | 1;
        bi.cost = 0;
        botBuildings_.push_back(std::make_pair(name, bi));
    }
    if (!r.ok || r.p != r.end || botPlayers_.size() != players_.size())
    {
        snprintf(err, errLen, "bot entry malformed");
        return false;
    }
    // the registry: the always-ticking ResourceMapBotModule (first), then the BaseBuilderBotModules in export order
    if (resourceMapInterval >= 0)
    {
        BotMod rm;
        rm.kind = BK_RESMAP;
        rm.idx = int(botRess_.size());
        rm.type = "ResourceMapBotModule";
        rm.off = false;
        rm.mask = BI_TICK;
        botMods_.push_back(rm);
        BotResInfo ri;
        ri.interval = resourceMapInterval;
        ri.strideRadius = 12;
        ri.legacy = true;
        botRess_.push_back(ri);
    }
    for (size_t m = 0; m < botModules_.size(); ++m)
    {
        BotMod bb;
        bb.kind = BK_BASEBUILDER;
        bb.idx = int(m);
        bb.type = "BaseBuilderBotModule";
        bb.condition = botModules_[m].condition;
        bb.off = false;
        bb.mask = BI_TICK | BI_RESPOND | BI_POSITIONS | BI_PAUSE_UNIT;
        botMods_.push_back(bb);
    }
    botTypes_.assign(players_.size(), std::string());
    BotFinishLoad();
    return true;
}

bool SimWorld::LoadBot3(const PackFile& pack, int idx, char* err, size_t errLen)
{
    std::vector<uint8_t> buf(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "bot3 entry unreadable");
        return false;
    }
    BotReader r = { &buf[0], &buf[0] + buf.size(), true };
    const size_t playerCount = size_t(r.U8());
    botPlayers_.assign(playerCount, 0);
    botTypes_.assign(playerCount, std::string());
    botPlayerState_.assign(playerCount, BotPlayer());
    for (size_t i = 0; i < playerCount && r.ok; ++i)
    {
        botPlayers_[i] = uint8_t(r.U8());
        botTypes_[i] = r.Str16();
        botPlayerState_[i].conditions.resize(size_t(r.U16()));
        for (size_t k = 0; k < botPlayerState_[i].conditions.size(); ++k)
        {
            botPlayerState_[i].conditions[k].first = r.Str16();
            botPlayerState_[i].conditions[k].second = r.S32();
        }
    }
    const int moduleCount = r.U16();
    std::vector<std::vector<uint8_t> > enabled0;
    for (int m = 0; m < moduleCount && r.ok; ++m)
    {
        BotMod mod;
        mod.type = r.Str16();
        mod.condition = r.Str16();
        mod.off = r.U8() != 0;
        mod.mask = uint32_t(r.S32());
        std::vector<uint8_t> en(playerCount);
        for (size_t p = 0; p < playerCount; ++p)
            en[p] = uint8_t(r.U8());
        enabled0.push_back(en);
        const uint8_t* vp = r.p;
        if (!r.ok || !BotValRead(&vp, r.end, &mod.info))
        {
            snprintf(err, errLen, "bot3 module %s malformed", mod.type.c_str());
            return false;
        }
        r.p = vp;
        mod.kind = BK_OTHER;
        mod.idx = -1;
        const BotVal& v = mod.info;
        if (mod.type == "ResourceMapBotModule")
        {
            mod.kind = BK_RESMAP;
            mod.idx = int(botRess_.size());
            BotResInfo ri;
            Strs3(v, "ValuableResourceTypes", &ri.valuable);
            Strs3(v, "ResourceCreatorTypes", &ri.creators);
            Strs3(v, "RefineryTypes", &ri.refineries);
            Strs3(v, "HarvesterTypes", &ri.harvesters);
            Strs3(v, "EnemyBaseBuildingTypes", &ri.enemyBase);
            ri.interval = v.Int("UpdateResourceMapInverval", 67);
            ri.strideRadius = v.Int("ResourceMapStrideRadius", 12);
            ri.legacy = false;
            botRess_.push_back(ri);
        }
        else if (mod.type == "HarvesterBotModule")
        {
            mod.kind = BK_HARVESTER;
            mod.idx = int(botHarvs_.size());
            BotHarvInfo hi;
            Strs3(v, "HarvesterTypes", &hi.harvesters);
            Strs3(v, "RefineryTypes", &hi.refineries);
            hi.scanIdle = v.Int("ScanForIdleHarvestersInterval", 50);
            hi.scanLowEffect = v.Int("ScanForLowEffectHarvestersInterval", 433);
            hi.noResourcesMultiplier = v.Int("ScanIntervalMultiplerWhenNoResources", 5);
            hi.avoidRadius = v.Int("HarvesterEnemyAvoidanceRadius", 10 * 1024);
            hi.avoidMultiplier = v.Int("HarvesterEnemyAvoidanceCostMultipler", 20);
            hi.cellsPerHarvester = v.Int("ResourceCellsPerHarvester", 4);
            hi.initialHarvesters = v.Int("InitialHarvesters", 4);
            botHarvs_.push_back(hi);
        }
        else if (mod.type == "UnitBuilderBotModule")
        {
            mod.kind = BK_UNITBUILDER;
            mod.idx = int(botUnits_.size());
            BotUnitInfo ui;
            ui.idleMax = v.Int("IdleBaseUnitsMaximum", -1);
            ui.minCash = v.Int("ProductionMinCashRequirement", 500);
            Strs3(v, "UnitQueues", &ui.queues);
            ui.hasLimits = v.StrIntPairs("UnitLimits", &ui.limits);
            ui.hasDelays = v.StrIntPairs("UnitDelays", &ui.delays);
            v.StrIntPairs("UnitsToBuild", &ui.toBuild);
            botUnits_.push_back(ui);
        }
        else if (mod.type == "McvManagerBotModule")
        {
            mod.kind = BK_MCV;
            mod.idx = int(botMcvs_.size());
            BotMcvInfo mi;
            Strs3(v, "McvTypes", &mi.mcvTypes);
            Strs3(v, "ConstructionYardTypes", &mi.conyards);
            Strs3(v, "McvFactoryTypes", &mi.factories);
            mi.minConyards = v.Int("MinimumConstructionYardCount", 1);
            mi.scanInterval = v.Int("ScanForNewMcvInterval", 20);
            mi.minBaseRadius = v.Int("MinBaseRadius", 2);
            mi.maxBaseRadius = v.Int("MaxBaseRadius", 20);
            mi.restrictToBase = v.Bool("RestrictMCVDeploymentFallbackToBase", true);
            botMcvs_.push_back(mi);
        }
        else if (mod.type == "BaseBuilderBotModule")
        {
            mod.kind = BK_BASEBUILDER;
            mod.idx = int(botModules_.size());
            BotModuleInfo b;
            b.condition = mod.condition;
            std::vector<std::string> defense;
            Strs3(v, "BuildingQueues", &b.categories);
            Strs3(v, "DefenseQueues", &defense);
            b.categories.insert(b.categories.end(), defense.begin(), defense.end());
            Strs3(v, "ConstructionYardTypes", &b.conyards);
            Strs3(v, "RefineryTypes", &b.refineries);
            Strs3(v, "PowerTypes", &b.powers);
            Strs3(v, "ProductionTypes", &b.productions);
            Strs3(v, "TechTypes", &b.techs);
            Strs3(v, "SiloTypes", &b.silos);
            Strs3(v, "DefenseTypes", &b.defenses);
            std::vector<std::string> naval;
            Strs3(v, "NavalProductionTypes", &naval);
            b.navalProduction = !naval.empty();
            b.minBaseRadius = v.Int("MinBaseRadius", 2);
            b.maxBaseRadius = v.Int("MaxBaseRadius", 20);
            b.minExcessPower = v.Int("MinimumExcessPower", 0);
            b.maxExcessPower = v.Int("MaximumExcessPower", 0);
            b.excessPowerIncrement = v.Int("ExcessPowerIncrement", 0);
            b.excessPowerThreshold = v.Int("ExcessPowerIncreaseThreshold", 1);
            b.initialRefineries = v.Int("InititalMinimumRefineryCount", 1);
            b.additionalRefineries = v.Int("AdditionalMinimumRefineryCount", 1);
            b.inactiveDelay = v.Int("StructureProductionInactiveDelay", 125);
            b.activeDelay = v.Int("StructureProductionActiveDelay", 25);
            b.randomBonusDelay = v.Int("StructureProductionRandomBonusDelay", 10);
            b.resumeDelay = v.Int("StructureProductionResumeDelay", 1500);
            b.maxFailed = v.Int("MaximumFailedPlacementAttempts", 3);
            b.maxResourceCells = v.Int("MaxResourceCellsToCheck", 3);
            b.placeDefenseChance = v.Int("PlaceDefenseTowardsEnemyChance", 100);
            b.tryMaintainDefenseRange = v.Int("TryMaintainDefenseRange", 5);
            b.newProductionCash = v.Int("NewProductionCashThreshold", 5000);
            b.newProductionChance = v.Int("NewProductionChance", 50);
            b.rallyScanRadius = v.Int("RallyPointScanRadius", 8);
            b.minCash = v.Int("ProductionMinCashRequirement", 500);
            b.rallyInterval = v.Int("AssignRallyPointsInterval", 100);
            b.resourceInterval = v.Int("CheckBestResourceLocationInterval", 151);
            b.sellInterval = v.Int("SellRefineryInterval", 5000);
            b.maxRefineryPerIndice = v.Int("MaxRefineryPerIndice", 2);
            b.tolerateOnCash = v.Int("PerExpansionTolerateOnCash", 12000);
            v.Ints("ExpansionTolerate", &b.expansionTolerate);
            v.Ints("ForceExpansionTolerate", &b.forceExpansionTolerate);
            if (!v.StrIntPairs("BuildingFractions", &b.fractions) || !v.StrIntPairs("BuildingLimits", &b.limits))
            {
                snprintf(err, errLen, "bot3: a BaseBuilderBotModule without BuildingFractions / BuildingLimits");
                return false;
            }
            b.hasDelays = v.StrIntPairs("BuildingDelays", &b.delays);
            if (!mod.off && (b.navalProduction || b.sellInterval >= 0))
            {
                snprintf(err, errLen, "bot3: naval production / refinery selling is not modelled");
                return false;
            }
            botModules_.push_back(b);
        }
        else if (mod.type == "SupportPowerBotModule")
            mod.kind = BK_SUPPORT;
        else if (mod.type == "SquadManagerBotModule")
            mod.kind = BK_SQUAD;
        else if (mod.type == "BuildingRepairBotModule")
            mod.kind = BK_REPAIR;
        botMods_.push_back(mod);
    }
    botGrants_.resize(size_t(r.U16()));
    for (size_t i = 0; i < botGrants_.size() && r.ok; ++i)
    {
        botGrants_[i].condition = r.Str16();
        botGrants_[i].bots.resize(size_t(r.U16()));
        for (size_t k = 0; k < botGrants_[i].bots.size(); ++k)
            botGrants_[i].bots[k] = r.Str16();
    }
    botProvides_.resize(size_t(r.U16()));
    for (size_t i = 0; i < botProvides_.size() && r.ok; ++i)
    {
        botProvides_[i].prereq = r.Str16();
        botProvides_[i].factions.resize(size_t(r.U16()));
        for (size_t k = 0; k < botProvides_[i].factions.size(); ++k)
            botProvides_[i].factions[k] = r.Str16();
        botProvides_[i].expr = r.Str16();
    }
    const int resourceFlag = r.U8();
    resourcesValuable_ = resourceFlag != 0;
    const int typeCount = r.U16();
    for (int i = 0; i < typeCount && r.ok; ++i)
    {
        const std::string name = r.Str16();
        BotBuildingInfo bi;
        bi.flags = r.S32();
        bi.power = r.S32();
        bi.cost = r.S32();
        botBuildings_.push_back(std::make_pair(name, bi));
    }
    if (!r.ok || botPlayers_.size() != players_.size())
    {
        snprintf(err, errLen, "bot3 entry malformed");
        return false;
    }
    botQueueLists_.assign(playerCount, std::vector<BotQList>());
    for (size_t p = 0; p < playerCount && r.ok; ++p)
    {
        botQueueLists_[p].resize(size_t(r.U16()));
        for (size_t q = 0; q < botQueueLists_[p].size() && r.ok; ++q)
        {
            BotQList& l = botQueueLists_[p][q];
            l.type = r.Str16();
            l.items.resize(size_t(r.U16()));
            for (size_t i = 0; i < l.items.size() && r.ok; ++i)
            {
                BotQItem& it = l.items[i];
                it.name = r.Str16();
                it.prereqs.resize(size_t(r.U8()));
                for (size_t k = 0; k < it.prereqs.size(); ++k)
                    it.prereqs[k] = r.Str16();
                it.buildLimit = r.S32();
                it.cost = r.S32();
            }
        }
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "bot3 entry malformed (queues)");
        return false;
    }
    BotFinishLoad();
    // the condition evaluator must agree with the real world's IsTraitDisabled at tick 0
    for (size_t m = 0; m < botMods_.size(); ++m)
        for (size_t p = 0; p < players_.size(); ++p)
            if (!botMods_[m].off && botPlayerState_[p].enabled[m] != enabled0[m][p])
            {
                snprintf(err, errLen, "bot3: module %s enabled differs at tick 0 for player %d (condition '%s')",
                         botMods_[m].type.c_str(), int(p), botMods_[m].condition.c_str());
                return false;
            }
    return true;
}

bool SimWorld::SkirmishBots(const SkirmishSetup& setup, int np, char* err, size_t errLen)
{
    bool any = false;
    for (size_t i = 0; i < setup.slots.size(); ++i)
        any = any || !setup.slots[i].bot.empty();
    if (!any)
        return true;
    if (botMods_.empty() || botPlayerState_.size() != players_.size())
    {
        snprintf(err, errLen, "skirmish: the pack has no bot3 entry (rebuild it: PackBuilder d2kskirmish)");
        return false;
    }
    // the test option "botoff": Module+Module removed from every bot (the harness' BotTickSwap does the same)
    for (size_t k = 0; k < setup.options.size(); ++k)
        if (setup.options[k].first == "botoff")
        {
            const std::string& v = setup.options[k].second; // "Squad+Support": module type name prefixes
            size_t b = 0;
            while (b <= v.size())
            {
                size_t e = v.find('+', b);
                if (e == std::string::npos)
                    e = v.size();
                const std::string prefix = v.substr(b, e - b);
                for (size_t m = 0; m < botMods_.size(); ++m)
                    if (!prefix.empty() && botMods_[m].type.compare(0, prefix.size(), prefix) == 0)
                        botMods_[m].off = true;
                b = e + 1;
            }
        }
    for (size_t i = 0; i < setup.slots.size(); ++i)
    {
        if (setup.slots[i].bot.empty())
            continue;
        const int p = np + int(i);
        bool known = false;
        for (size_t g = 0; g < botGrants_.size(); ++g)
            if (Has(botGrants_[g].bots, setup.slots[i].bot))
            {
                known = true;
                bool found = false;
                BotPlayer& bp = botPlayerState_[size_t(p)];
                for (size_t c = 0; c < bp.conditions.size(); ++c)
                    if (bp.conditions[c].first == botGrants_[g].condition)
                    {
                        ++bp.conditions[c].second;
                        found = true;
                    }
                if (!found)
                    bp.conditions.push_back(std::make_pair(botGrants_[g].condition, 1));
            }
        if (!known)
        {
            snprintf(err, errLen, "skirmish: unknown bot type %s", setup.slots[i].bot.c_str());
            return false;
        }
        botPlayers_[size_t(p)] = 1;
        botTypes_[size_t(p)] = setup.slots[i].bot;
        shroud_[size_t(p)].isBot = true; // Player.IsBot: InitialStanceAI, the bot-owned AutoTarget priorities, attack-move conditions
        BotRecomputeEnabled(p);
        // ProvidesPrerequisite with a RequiresCondition (global-auto-concrete while an AI is enabled)
        const std::string faction = skFaction_[size_t(p)] >= 0 ? sk_.factions[size_t(skFaction_[size_t(p)])].name : std::string();
        for (size_t g = 0; g < botProvides_.size(); ++g)
            if ((botProvides_[g].factions.empty() || Has(botProvides_[g].factions, faction)) && BotCondition(botProvides_[g].expr, p))
                players_[size_t(p)].prerequisites.push_back(botProvides_[g].prereq);
    }
    for (size_t p = 0; p < players_.size(); ++p) // modules removed by botoff on a player that is no bot: no effect
        BotRecomputeEnabled(int(p));
    return true;
}

void SimWorld::BotFinishLoad()
{
    botPlayerState_.resize(players_.size());
    bots_.assign(players_.size() * (botModules_.empty() ? 1 : botModules_.size()), BotState());
    botUnitState_.assign(players_.size() * (botUnits_.empty() ? 1 : botUnits_.size()), BotUnitState());
    botMcvState_.assign(players_.size() * (botMcvs_.empty() ? 1 : botMcvs_.size()), BotMcvState());
    botHarvState_.assign(players_.size() * (botHarvs_.empty() ? 1 : botHarvs_.size()), BotHarvState());
    botResState_.assign(players_.size() * (botRess_.empty() ? 1 : botRess_.size()), BotResState());
    for (size_t p = 0; p < players_.size(); ++p)
    {
        botPlayerState_[p].enabled.assign(botMods_.size(), 0);
        botPlayerState_[p].was.assign(botMods_.size(), 0);
        botPlayerState_[p].queued.clear();
        BotRecomputeEnabled(int(p));
        for (size_t m = 0; m < botModules_.size(); ++m)
        {
            BotState& b = bots_[p * botModules_.size() + m];
            b.firstTick = true;
            b.enabled = false;
            b.assignTicks = b.resourceTicks = 0;
            b.hasResourceCenter = false;
            b.hasDefenseCenter = false;
            b.currentBuilder = 0;
            b.resourceMapMod = -1;
            b.resourceMapLooked = false;
            b.initialBaseCenter = CPos::Make(0, 0, 0);
            b.builders.assign(botModules_[m].categories.size(), BotBuilder());
            for (size_t k = 0; k < b.builders.size(); ++k)
            {
                b.builders[k].waitTicks = b.builders[k].failCount = 0;
                b.builders[k].hasKeepsFailing = false;
                b.builders[k].failRetryTicks = b.builders[k].cachedBuildings = b.builders[k].cachedBases = 0;
            }
        }
        for (size_t m = 0; m < botUnits_.size(); ++m)
        {
            BotUnitState& u = botUnitState_[p * botUnits_.size() + m];
            u.ticks = u.currentQueue = u.idleCount = 0;
        }
        for (size_t m = 0; m < botMcvs_.size(); ++m)
        {
            BotMcvState& u = botMcvState_[p * botMcvs_.size() + m];
            u.scanInterval = 0;
            u.firstTick = true;
            u.initialBaseCenter = CPos::Make(0, 0, 0);
        }
        for (size_t m = 0; m < botHarvs_.size(); ++m)
        {
            BotHarvState& u = botHarvState_[p * botHarvs_.size() + m];
            u.scanLowTicks = u.scanIdleTicks = 0;
            u.respondCooldown = 40;
            u.firstTick = true;
            u.resourceMapMod = -1;
        }
        for (size_t m = 0; m < botRess_.size(); ++m)
        {
            BotResState& u = botResState_[p * botRess_.size() + m];
            u.firstTick = true;
            u.updateIndex = u.interval = 0;
            u.columns = u.rows = u.sideLength = u.scanRadius = 0;
        }
    }
    for (size_t i = 0; i < actors_.size(); ++i) // the map actors joined the ActorIndexes in ActorID order
        if (actors_[i].inWorld)
            BotIndexAdded(int(i));
    if (!botHarvs_.empty()) // HarvesterBotModule.WorldLoaded: resourceTypesByCell in Map.AllCells order (shared: every module's is equal)
        for (int y = 0; y < mapH_; ++y)
            for (int x = 0; x < mapW_; ++x)
                if (resources_[size_t(y) * mapW_ + x] > 0)
                    harvResources_.Set(int(size_t(y) * mapW_ + x), 1);
}

// ------------------------------------------------------------------ conditions

bool SimWorld::BotCondition(const std::string& expr, int player) const
{
    if (expr.empty())
        return true;
    CondParser c = { expr, 0, botPlayerState_[size_t(player)].conditions, true };
    const bool v = c.Or();
    c.Skip();
    if (!c.ok || c.p != expr.size())
    {
        LogLine("simworld: bot condition '%s' is not supported", expr.c_str());
        SimAbort();
    }
    return v;
}

void SimWorld::BotRecomputeEnabled(int player)
{
    BotPlayer& bp = botPlayerState_[size_t(player)];
    for (size_t m = 0; m < botMods_.size(); ++m)
        bp.enabled[m] = botMods_[m].off ? 0 : uint8_t(BotCondition(botMods_[m].condition, player) ? 1 : 0);
    for (size_t m = 0; m < botModules_.size(); ++m) // (BaseBuilder: BotState::enabled mirrors the registry)
        for (size_t k = 0; k < botMods_.size(); ++k)
            if (botMods_[k].kind == BK_BASEBUILDER && botMods_[k].idx == int(m))
                bots_[size_t(player) * botModules_.size() + m].enabled = bp.enabled[k] != 0;
}

// PlayerConditionProperties.GrantCondition -> ExternalCondition.GrantCondition: the modules requiring the condition get
// enabled (their TraitEnabled draws are redone at their next tick: BotTick's `was`).
int SimWorld::GrantPlayerCondition(int player, const char* condition)
{
    bool any = false;
    for (size_t m = 0; m < botMods_.size(); ++m)
        if (botMods_[m].condition.find(condition) != std::string::npos)
            any = true;
    if (!any)
        return -1;
    BotPlayer& bp = botPlayerState_[size_t(player)];
    bool found = false;
    for (size_t i = 0; i < bp.conditions.size(); ++i)
        if (bp.conditions[i].first == condition)
        {
            ++bp.conditions[i].second;
            found = true;
        }
    if (!found)
        bp.conditions.push_back(std::make_pair(std::string(condition), 1));
    BotRecomputeEnabled(player);
    return ++conditionTokens_;
}

// ------------------------------------------------------------------ ActorIndexes

bool SimWorld::BotNameIn(const std::vector<std::string>& v, const Actor& a) const { return Has(v, a.type); }

bool SimWorld::BotHasBuildingFlag(const Actor& a, int flag) const
{
    for (size_t i = 0; i < botBuildings_.size(); ++i)
        if (botBuildings_[i].first == a.type)
            return (botBuildings_[i].second.flags & flag) != 0;
    return false;
}

int SimWorld::BotPower(int tmpl) const
{
    for (size_t i = 0; i < botBuildings_.size(); ++i)
        if (botBuildings_[i].first == templateNames_[size_t(tmpl)])
        {
            if ((botBuildings_[i].second.flags & 128) != 0)
            {
                LogLine("simworld: the bot chose a plug / building variant (not ported)");
                SimAbort();
            }
            return botBuildings_[i].second.power;
        }
    return 0;
}

// The ActorIndex sets of every bot module (World.ActorAdded / ActorRemoved): owner and names (and the trait of the
// index's TTraitInfo: BuildingInfo, TransformsInfo, HarvesterInfo).
void SimWorld::BotIndexAdded(int index)
{
    const Actor& a = actors_[size_t(index)];
    if (a.ownerIndex < 0 || botMods_.empty())
        return;
    const bool building = a.eco >= 0 && EcoOf(a).isBuilding;
    const size_t p = size_t(a.ownerIndex);
    for (size_t k = 0; k < botModules_.size(); ++k)
    {
        const BotModuleInfo& m = botModules_[k];
        BotState& b = bots_[p * botModules_.size() + k];
        if (!building)
            continue;
        if (BotNameIn(m.refineries, a))
            b.refineries.Add(index);
        if (BotNameIn(m.powers, a))
            b.powers.Add(index);
        if (BotNameIn(m.conyards, a))
            b.conyards.Add(index);
        if (BotNameIn(m.productions, a))
            b.productions.Add(index);
    }
    for (size_t k = 0; k < botUnits_.size(); ++k)
        for (size_t q = 0; q < botUnits_[k].toBuild.size(); ++q)
            if (botUnits_[k].toBuild[q].first == a.type)
            {
                botUnitState_[p * botUnits_.size() + k].unitsToBuild.Add(index);
                break;
            }
    for (size_t k = 0; k < botMcvs_.size(); ++k)
    {
        BotMcvState& s = botMcvState_[p * botMcvs_.size() + k];
        if (a.eco >= 0 && EcoOf(a).hasTransform && Has(botMcvs_[k].mcvTypes, a.type))
            s.mcvs.Add(index);
        if (building && Has(botMcvs_[k].conyards, a.type))
            s.conyards.Add(index);
        if (building && Has(botMcvs_[k].factories, a.type))
            s.factories.Add(index);
    }
    for (size_t k = 0; k < botHarvs_.size(); ++k)
    {
        BotHarvState& s = botHarvState_[p * botHarvs_.size() + k];
        if (building && Has(botHarvs_[k].refineries, a.type))
            s.refineryIdx.Add(index);
        if (a.eco >= 0 && EcoOf(a).harvester && Has(botHarvs_[k].harvesters, a.type))
            s.harvesterIdx.Add(index);
    }
}

void SimWorld::BotIndexRemoved(int index)
{
    const Actor& a = actors_[size_t(index)];
    if (a.ownerIndex < 0 || botMods_.empty())
        return;
    const size_t p = size_t(a.ownerIndex);
    for (size_t k = 0; k < botModules_.size(); ++k)
    {
        BotState& b = bots_[p * botModules_.size() + k];
        b.refineries.Remove(index);
        b.powers.Remove(index);
        b.conyards.Remove(index);
        b.productions.Remove(index);
    }
    for (size_t k = 0; k < botUnits_.size(); ++k)
        botUnitState_[p * botUnits_.size() + k].unitsToBuild.Remove(index);
    for (size_t k = 0; k < botMcvs_.size(); ++k)
    {
        BotMcvState& s = botMcvState_[p * botMcvs_.size() + k];
        s.mcvs.Remove(index);
        s.conyards.Remove(index);
        s.factories.Remove(index);
    }
    for (size_t k = 0; k < botHarvs_.size(); ++k)
    {
        BotHarvState& s = botHarvState_[p * botHarvs_.size() + k];
        s.refineryIdx.Remove(index);
        s.harvesterIdx.Remove(index);
    }
}

int SimWorld::BotCountAlive(const BotSet& s) const
{
    int n = 0;
    for (size_t i = 0; i < s.entries.size(); ++i)
        n += s.entries[i] >= 0 && !actors_[size_t(s.entries[i])].isDead;
    return n;
}

// ProductionQueue.BuildableItems(): the Producible keys that are Buildable, in order (the pack's exported items through
// ItemBuildable / BulkBuildable, the others by their Buildable.Prerequisites and BuildLimit).
void SimWorld::BotBuildableItems(int owner, int queue, std::vector<std::string>* out) const
{
    out->clear();
    if (size_t(owner) >= botQueueLists_.size() || size_t(queue) >= botQueueLists_[size_t(owner)].size())
    {
        BuildableItemsAt(owner, queue, out);
        return;
    }
    const EcoQueue& q = players_[size_t(owner)].queues[size_t(queue)];
    if (!q.enabled)
        return;
    const BotQList& l = botQueueLists_[size_t(owner)][size_t(queue)];
    for (size_t i = 0; i < l.items.size(); ++i)
    {
        const BotQItem& it = l.items[i];
        const EcoQueueItemInfo* info = NULL;
        for (size_t k = 0; k < q.items.size() && info == NULL; ++k) // by name: a faction variant is a second template of the name
            if (templateNames_[size_t(q.items[k].tmpl)] == it.name)
                info = &q.items[k];
        if (info)
        {
            if (q.bulk ? BulkBuildable(owner, queue, *info) : ItemBuildable(owner, *info))
                out->push_back(it.name);
            continue;
        }
        EcoQueueItemInfo tmp;
        tmp.tmpl = -1;
        tmp.cost = it.cost;
        tmp.time = 0;
        tmp.buildLimit = it.buildLimit;
        tmp.prerequisites = it.prereqs;
        if (!ItemBuildable(owner, tmp))
            continue;
        if (q.bulk && it.cost > players_[size_t(owner)].cash + players_[size_t(owner)].resources) // PayUpFront
            continue;
        out->push_back(it.name);
    }
}

// AIUtils.FindQueuesByCategory: the enabled queues of the player actors this player owns, in ActorID (player) order.
void SimWorld::BotQueuesByCategory(int player, const std::string& category, std::vector<std::pair<int, int> >* out) const
{
    out->clear();
    for (size_t qo = 0; qo < players_.size(); ++qo)
    {
        if (players_[qo].actorOwner != player)
            continue;
        for (size_t q = 0; q < players_[qo].queues.size(); ++q)
            if (players_[qo].queues[q].type == category && players_[qo].queues[q].enabled)
                out->push_back(std::make_pair(int(qo), int(q)));
    }
}

// ------------------------------------------------------------------ ModularBot

SimWorld::BotOrder& SimWorld::BotQueueOrder(int player, int kind, int actor)
{
    BotOrder o;
    o.kind = kind;
    o.player = player;
    o.actor = actor;
    o.tmpl = -1;
    o.target = -1;
    o.cell = CPos::Make(0, 0, 0);
    o.issued = 0;
    o.queued = false;
    o.extra = 0;
    botPlayerState_[size_t(player)].queued.push_back(o);
    return botPlayerState_[size_t(player)].queued.back();
}

void SimWorld::BotQueue(int player, int kind, int actor, int tmpl, CPos cell)
{
    BotOrder& o = BotQueueOrder(player, kind, actor);
    o.tmpl = tmpl;
    o.cell = cell;
}

// ModularBot.Tick (the player actor's ITick, before its production queues).
void SimWorld::BotTick(int player)
{
    if (!IsActiveBot(player))
        return;
    BotPlayer& bp = botPlayerState_[size_t(player)];
    // IBotTick modules in trait order, each behind the harness' proxy: a disabled one resets `was`; one that became
    // enabled redoes its TraitEnabled draws first.
    for (size_t m = 0; m < botMods_.size(); ++m)
    {
        const BotMod& mod = botMods_[m];
        if ((mod.mask & BI_TICK) == 0 || mod.off)
            continue;
        if (!bp.enabled[m])
        {
            bp.was[m] = 0;
            continue;
        }
        botCurMod_ = int(m);
        if (!bp.was[m])
        {
            BotTraitEnabled(player, int(m));
            bp.was[m] = 1;
        }
        BotModuleTick(player, int(m));
        if (botLog_)
        {
            std::string q;
            for (size_t i = 0; i < bp.queued.size(); ++i)
            {
                const BotOrder& o = bp.queued[i];
                char buf[160];
                snprintf(buf, sizeof(buf), "%s%s %d %s %d,%d", i ? " | " : "", BotOrderName(o.kind), o.actor >= 0 ? int(actors_[size_t(o.actor)].id) : int(players_.size()),
                         o.tmpl >= 0 ? templateNames_[size_t(o.tmpl)].c_str() : o.text.c_str(), o.cell.X(), o.cell.Y());
                q += buf;
            }
            LogLine("bot: tick %ld draws %u queued %s", long(worldTick_), (unsigned)botRandom_.TotalCount, q.c_str());
        }
    }
    std::vector<BotOrder>& q = bp.queued;
    const size_t n = (q.size() + 4) / 5; // MinOrderQuotientPerTick 5
    for (size_t i = 0; i < n && !q.empty(); ++i)
    {
        q.front().issued = worldTick_; // World.IssueOrder: the next net frame after this tick
        botIssued_.push_back(q.front());
        q.erase(q.begin());
    }
}

// The redone TraitEnabled of a module (the first tick after it became enabled).
void SimWorld::BotTraitEnabled(int player, int mod)
{
    const BotMod& m = botMods_[size_t(mod)];
    switch (m.kind)
    {
    case BK_BASEBUILDER:
    {
        const BotModuleInfo& info = botModules_[size_t(m.idx)];
        BotState& b = bots_[size_t(player) * botModules_.size() + size_t(m.idx)];
        b.assignTicks = botRandom_.Next(0, info.rallyInterval);
        b.resourceTicks = botRandom_.Next(0, info.resourceInterval);
        if (info.sellInterval >= 0)
            botRandom_.Next(0, info.sellInterval); // sellRefineryTick (never: refused at load)
        break;
    }
    case BK_MCV:
    {
        const BotMcvInfo& info = botMcvs_[size_t(m.idx)];
        botMcvState_[size_t(player) * botMcvs_.size() + size_t(m.idx)].scanInterval = botRandom_.Next(info.scanInterval, info.scanInterval * 2);
        break;
    }
    case BK_HARVESTER:
    {
        const BotHarvInfo& info = botHarvs_[size_t(m.idx)];
        BotHarvState& s = botHarvState_[size_t(player) * botHarvs_.size() + size_t(m.idx)];
        s.scanIdleTicks = botRandom_.Next(info.scanIdle);
        s.scanLowTicks = botRandom_.Next(info.scanLowEffect);
        break;
    }
    case BK_UNITBUILDER: // no TraitEnabled override
    case BK_RESMAP:      // not a ConditionalTrait
        break;
    default:
        BotTraitEnabledExternal(player, mod);
        break;
    }
}

void SimWorld::BotModuleTick(int player, int mod)
{
    const BotMod& m = botMods_[size_t(mod)];
    switch (m.kind)
    {
    case BK_RESMAP: ResourceMapTick(player, mod); break;
    case BK_HARVESTER: HarvesterTick(player, mod); break;
    case BK_BASEBUILDER: botCur_ = m.idx; BaseBuilderTick(player); break;
    case BK_UNITBUILDER: UnitBuilderTick(player, mod); break;
    case BK_MCV: McvManagerTick(player, mod); break;
    default: BotModuleTickExternal(player, mod); break;
    }
}

// Package B (SquadManager, BuildingRepair) and C (SupportPower) replace these in botext.cpp.
void SimWorld::BotTraitEnabledExternal(int player, int mod)
{
    (void)player;
    LogLine("simworld: bot module %s is enabled but not ported", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

void SimWorld::BotModuleTickExternal(int player, int mod)
{
    (void)player;
    LogLine("simworld: bot module %s ticks but is not ported", botMods_[size_t(mod)].type.c_str());
    SimAbort();
}

bool SimWorld::BotRespondExternal(int player, int mod, Actor& victim, int attacker, int damage, int oldState, int newState)
{
    (void)player; (void)victim; (void)attacker; (void)damage; (void)oldState; (void)newState;
    LogLine("simworld: bot module %s responds to an attack but is not ported", botMods_[size_t(mod)].type.c_str());
    SimAbort();
    return false;
}

// Health.InflictDamage: the victim's own INotifyDamage first, then the owner's player actor's -- ModularBot.Damaged runs the
// IBotRespondToAttack modules (trait order, enabled ones). attacker: an actor index, < 0 none. damage: the applied amount.
void SimWorld::BotRespondToAttack(Actor& victim, int attacker, int damage, int oldState, int newState)
{
    if (victim.ownerIndex < 0 || !IsActiveBot(victim.ownerIndex) || botMods_.empty())
        return;
    const int player = victim.ownerIndex;
    BotPlayer& bp = botPlayerState_[size_t(player)];
    for (size_t m = 0; m < botMods_.size(); ++m)
    {
        const BotMod& mod = botMods_[m];
        if ((mod.mask & BI_RESPOND) == 0 || mod.off || !bp.enabled[m])
            continue;
        switch (mod.kind)
        {
        case BK_BASEBUILDER:
        {
            // BaseBuilderBotModule.RespondToAttack: an enemy targetable attacker hit a building: every IBotPositionsUpdated
            // learns the defense centre
            if (attacker < 0)
                break;
            const Actor& at = actors_[size_t(attacker)];
            if (at.disposing)
                break;
            if ((Relationship(at.ownerIndex, victim.ownerIndex) & 1) == 0)
                break;
            if (!BotHasBuildingFlag(at, 2))
                break;
            if (victim.eco >= 0 && EcoOf(victim).isBuilding)
                BotPositionsUpdated(player, at.cell, true);
            break;
        }
        case BK_HARVESTER:
            HarvesterRespond(player, int(m), victim, attacker);
            break;
        default:
            BotRespondExternal(player, int(m), victim, attacker, damage, oldState, newState);
            break;
        }
    }
}

// IBotPositionsUpdated.UpdatedBaseCenter / UpdatedDefenseCenter on every implementing module (enabled or not).
void SimWorld::BotPositionsUpdated(int player, CPos cell, bool defense)
{
    for (size_t m = 0; m < botMods_.size(); ++m)
    {
        const BotMod& mod = botMods_[m];
        if ((mod.mask & BI_POSITIONS) == 0)
            continue;
        if (mod.kind == BK_BASEBUILDER)
        {
            BotState& b = bots_[size_t(player) * botModules_.size() + size_t(mod.idx)];
            if (defense)
            {
                b.hasDefenseCenter = true;
                b.defenseCenter = cell;
            }
            else
                b.initialBaseCenter = cell;
        }
        else if (mod.kind == BK_MCV)
        {
            if (!defense)
                botMcvState_[size_t(player) * botMcvs_.size() + size_t(mod.idx)].initialBaseCenter = cell;
        }
        else
            BotPositionsExternal(player, int(m), cell, defense); // package B: SquadManagerBotModule
    }
}

void SimWorld::BotUpdatedIdleBaseUnits(int player, int idleCount)
{
    if (!IsActiveBot(player))
        return;
    for (size_t m = 0; m < botMods_.size(); ++m)
        if ((botMods_[m].mask & BI_IDLE_UNITS) != 0 && botMods_[m].kind == BK_UNITBUILDER)
            botUnitState_[size_t(player) * botUnits_.size() + size_t(botMods_[m].idx)].idleCount = idleCount;
}

void SimWorld::BotPositionsExternal(int player, int mod, CPos cell, bool defense)
{
    (void)player; (void)cell; (void)defense;
    (void)mod; // package B replaces this (botext.cpp)
}

// IBotRequestPauseUnitProduction: BaseBuilderBotModule.PauseUnitProduction = !IsTraitDisabled && !HasMinimalRefineryCount().
bool SimWorld::BotPauseUnitProduction(int player) const
{
    const BotPlayer& bp = botPlayerState_[size_t(player)];
    for (size_t m = 0; m < botMods_.size(); ++m)
    {
        const BotMod& mod = botMods_[m];
        if ((mod.mask & BI_PAUSE_UNIT) == 0 || mod.off || mod.kind != BK_BASEBUILDER)
            continue;
        if (!bp.enabled[m])
            continue;
        const BotState& b = bots_[size_t(player) * botModules_.size() + size_t(mod.idx)];
        if (BotCountAlive(b.refineries) < botModules_[size_t(mod.idx)].initialRefineries)
            return true;
    }
    return false;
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
        LogLine("bot: tick %ld order %s actor %d %s %d,%d (issued %ld)", tick, BotOrderName(o.kind), o.actor >= 0 ? int(actors_[size_t(o.actor)].id) : -1,
                o.tmpl >= 0 ? templateNames_[size_t(o.tmpl)].c_str() : o.text.c_str(), o.cell.X(), o.cell.Y(), o.issued);
        const char* type = o.tmpl >= 0 ? templateNames_[size_t(o.tmpl)].c_str() : "";
        // UnitOrders.ResolveOrder: an order whose subject is gone (IsDead) is dropped
        const bool subjectGone = o.actor >= 0 && (actors_[size_t(o.actor)].isDead);
        if (o.kind == BOT_START)
            StartProduction(o.player, type, 1);
        else if (o.kind == BOT_PLACE)
            PlaceBuilding(o.player, type, o.cell);
        else if (o.kind == BOT_CANCEL)
            CancelProduction(o.player, type, 1);
        else if (o.kind == BOT_RALLY && actors_[size_t(o.actor)].inWorld)
            SetRallyPoint(o.actor, o.cell);
        else if (o.kind == BOT_SUPPORT)
            SupportPowerOrder(o.player, o.text.c_str(), true, o.cell);
        else if (o.kind == BOT_REPAIR)
            RepairBuilding(o.target, o.player);
        else if (subjectGone && o.kind != BOT_ATTACKMOVE)
            continue;
        else if (o.kind == BOT_MOVE)
            IssueMoveAt(o.actor, o.cell, o.queued);
        else if (o.kind == BOT_DEPLOY)
            DeployTransform(o.actor, o.queued);
        else if (o.kind == BOT_STOP)
            IssueStop(o.actor);
        else if (o.kind == BOT_ATTACK)
            IssueAttackAt(o.actor, o.target, false);
        else if (o.kind == BOT_ATTACKMOVE)
        {
            for (size_t g = 0; g < o.group.size(); ++g) // Order.FromGroupedOrder per subject; a dead subject is skipped
                if (!actors_[size_t(o.group[g])].isDead)
                    IssueAttackMoveAt(o.group[g], o.cell);
        }
        else if (o.kind == BOT_HARVEST)
            IssueHarvest(o.actor, o.cell, o.queued);
        else if (o.kind == BOT_DOCK)
            IssueDock(o.actor, o.target);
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

// ------------------------------------------------------------------ BaseBuilderBotModule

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

// World.CanPlaceBuilding(cell, ai, bi, null): every tile IsCellBuildable.
bool SimWorld::BotCanPlaceBuilding(int tmpl, CPos topLeft) const
{
    const EcoInfo& e = TemplateEco(tmpl);
    if (e.allowInvalidPlacement)
        return true;
    for (size_t k = 0; k < e.tiles.size(); ++k)
        if (!BotCellBuildable(e, topLeft + e.tiles[k]))
            return false;
    return true;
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

// BaseBuilderBotModule.GetRandomBaseCenter: a random live construction yard's location, else initialBaseCenter.
int SimWorld::BotRandomBaseCenter(int player, CPos* out)
{
    std::vector<int> alive;
    const BotState& b = bots_[BotSlot(player)];
    for (size_t i = 0; i < b.conyards.entries.size(); ++i)
        if (b.conyards.entries[i] >= 0 && !actors_[size_t(b.conyards.entries[i])].isDead)
            alive.push_back(b.conyards.entries[i]);
    *out = alive.empty() ? b.initialBaseCenter : actors_[size_t(alive[size_t(botRandom_.Next(int(alive.size())))])].cell;
    return 0;
}

// BaseBuilderBotModule.GetDefenseBaseCenter: the live construction yard closest to DefenseCenter (stable OrderBy), else a
// random one.
CPos SimWorld::BotDefenseBaseCenter(int player)
{
    const BotState& b = bots_[BotSlot(player)];
    if (b.hasDefenseCenter)
    {
        std::vector<int> yards;
        std::vector<int64_t> keys;
        for (size_t i = 0; i < b.conyards.entries.size(); ++i)
            if (b.conyards.entries[i] >= 0)
            {
                yards.push_back(b.conyards.entries[i]);
                keys.push_back(CellDistSq(b.defenseCenter, actors_[size_t(b.conyards.entries[i])].cell));
            }
        std::vector<int> order;
        BotStableOrder(keys, false, &order);
        for (size_t k = 0; k < order.size(); ++k)
            if (!actors_[size_t(yards[size_t(order[k])])].isDead)
                return actors_[size_t(yards[size_t(order[k])])].cell;
    }
    CPos c;
    BotRandomBaseCenter(player, &c);
    return c;
}

// BaseBuilderBotModule.BotTick
void SimWorld::BaseBuilderTick(int player)
{
    BotState& b = bots_[BotSlot(player)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    if (b.firstTick)
    {
        // ResourceMapModule = the player's first enabled ResourceMapBotModule
        for (size_t k = 0; k < botMods_.size() && !b.resourceMapLooked; ++k)
            if (botMods_[k].kind == BK_RESMAP && botPlayerState_[size_t(player)].enabled[k])
            {
                b.resourceMapMod = int(k);
                b.resourceMapLooked = true;
            }
        b.firstTick = false;
    }
    // ResourceMapModule.Info.ValuableResourceTypes.Contains(type) (no module: any resource type)
    const bool valuable = b.resourceMapMod < 0 || resourcesValuable_;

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
        const int updates = BotDivAway(count, b.assignTicks);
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
            for (size_t i = 0; i < cells.size() && !any && valuable; ++i)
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
        // BaseExpansionModules is an empty array (not null): with a failing base centre, failCount resets (the stuck
        // construction yard nudge reaches no expansion module).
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
        // the placement logic: a defense towards the enemy (a draw), else a refinery near resources, else a building
        int type = 0; // 0 Building, 1 Defense, 2 Refinery
        if (Has(m.defenses, name) && botRandom_.Next(100) < m.placeDefenseChance)
            type = 1;
        else if (Has(m.refineries, name))
            type = 2;
        CPos location;
        const bool found = ChooseBuildLocation(player, builder, tmpl, type, &location);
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
            const bool refinery = Has(m.refineries, name);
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

    // HasAdequateRefineryCount (RequestedRefineries is always empty: no IBotSuggestRefineryProduction module in d2k)
    const int refineryCount = BotCountAlive(b.refineries), powerCount = BotCountAlive(b.powers);
    const int conyardCount = BotCountAlive(b.conyards), productionCount = BotCountAlive(b.productions);
    const int optimal = productionCount > 0 ? m.initialRefineries + m.additionalRefineries : m.initialRefineries;
    const bool adequate = m.refineries.empty() || refineryCount >= optimal || powerCount == 0 || conyardCount == 0;
    // HasSufficientPowerForActor (against Info.MinimumExcessPower)
#define BOT_SUFFICIENT(t) (!pl.hasPower || BotPower(t) + excess >= m.minExcessPower)
#define BOT_RANDOM_AVAILABLE() (avail.empty() ? -1 : avail[size_t(botRandom_.Next(int(avail.size())))])

    if (!adequate)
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
    BotShuffle<std::pair<std::string, int> > shuffle(&fr, &botRandom_);
    std::pair<std::string, int> frac;
    while (shuffle.Next(&frac))
    {
        const std::string& name = frac.first;
        // BuildingDelays: not before that tick
        if (m.hasDelays)
        {
            bool delayed;
            const int delay = Lookup(m.delays, name, &delayed);
            if (delayed && delay > int(worldTick_))
                continue;
        }
        if (!Has(buildable, name))
            continue;
        int count = CountNamed(actors_, buildings, name);
        const int t = TemplateIndex(name.c_str());
        for (size_t k = 0; k < b.beingProduced.size(); ++k)
            if (b.beingProduced[k].first == t)
                count += b.beingProduced[k].second; // BuildingsBeingProduced
        if (int64_t(count) * 100 > int64_t(frac.second) * int64_t(buildings.size()))
            continue;
        bool limited;
        const int limit = Lookup(m.limits, name, &limited);
        if (limited && limit <= count)
            continue;
        if (pl.hasPower && (excess < minExcessPower || !BOT_SUFFICIENT(t)))
            if (power >= 0 && powerAmount > 0)
                return power;
        return t;
    }
#undef BOT_AVAILABLE
#undef BOT_SUFFICIENT
#undef BOT_RANDOM_AVAILABLE
    return -1;
}

// BaseBuilderQueueManager.ChooseBuildLocation's FindPos: annulus cells ordered by the distance to target (center !=
// target; with tryMaintainRange the weighted metric), else lazily shuffled; the first placeable (and close enough to the
// base).
bool SimWorld::BotFindPos(int player, int tmpl, CPos center, CPos target, int minRange, int maxRange, bool closeToBase, int tryMaintainRange, CVec offset, CPos* out)
{
    std::vector<CPos> cells;
    FindTilesInAnnulus(center, minRange, maxRange, &cells);
    const bool shuffle = center.bits == target.bits;
    if (!shuffle)
    {
        std::vector<int64_t> keys(cells.size());
        if (tryMaintainRange < 0)
            for (size_t i = 0; i < cells.size(); ++i)
                keys[i] = CellDistSq(cells[i], target);
        else
        {
            const int64_t theta = tryMaintainRange;
            const int64_t dx = target.X() - center.X(), dy = target.Y() - center.Y();
            const int64_t deta = int64_t(ISqrt64(uint64_t(dx * dx + dy * dy))) - tryMaintainRange; // (target - center).Length
            for (size_t i = 0; i < cells.size(); ++i)
                keys[i] = deta * CellDistSq(cells[i], target) + theta * CellDistSq(cells[i], center);
        }
        std::vector<int> order;
        BotStableOrder(keys, false, &order);
        std::vector<CPos> sorted(cells.size());
        for (size_t i = 0; i < order.size(); ++i)
            sorted[i] = cells[size_t(order[i])];
        cells.swap(sorted);
    }
    BotShuffle<CPos> lazy(&cells, &botRandom_);
    for (size_t i = 0; i < cells.size(); ++i)
    {
        CPos cell = cells[i];
        if (shuffle)
        {
            if (!lazy.Next(&cell))
                break;
        }
        // World.CanPlaceBuilding(cell, ai, bi, null) at cell + offset
        if (!BotCanPlaceBuilding(tmpl, cell + offset))
            continue;
        if (closeToBase && !IsCloseEnoughToBase(player, tmpl, cell))
            continue;
        *out = cell;
        return true;
    }
    return false;
}

// BaseBuilderQueueManager.ChooseBuildLocation (type: 0 Building, 1 Defense, 2 Refinery; no variants, no plugs)
bool SimWorld::ChooseBuildLocation(int player, int builder, int tmpl, int type, CPos* out)
{
    BotState& b = bots_[BotSlot(player)];
    BotBuilder& u = b.builders[size_t(builder)];
    const BotModuleInfo& m = botModules_[size_t(botCur_)];
    // an actor without BuildingInfo (the upgrade.* items): (null, null, 0) -- baseCenterKeepsFailing becomes null
    if (!TemplateEco(tmpl).isBuilding)
    {
        u.hasKeepsFailing = false;
        return false;
    }
    u.hasKeepsFailing = true; // (location, baseCenterKeepsFailing, variant) = ...: always a centre otherwise
    const bool valuable = b.resourceMapMod < 0 || resourcesValuable_;
    CPos baseCenter = type == 1 ? BotDefenseBaseCenter(player) : CPos::Make(0, 0, 0);
    if (type != 1)
        BotRandomBaseCenter(player, &baseCenter);
    if (type == 1)
    {
        // Build near the closest enemy: ActorsHavingTrait<Targetable>, in the world, an enemy of the player, the first
        // closest to the base centre
        const WPos c = CenterOfCell(baseCenter);
        int best = -1;
        int64_t bestD = 0;
        for (size_t i = 0; i < actors_.size(); ++i)
        {
            const Actor& a = actors_[size_t(i)];
            if (a.ownerIndex < 0 || Disposed(a) || !a.inWorld || (Relationship(player, a.ownerIndex) & 1) == 0 || !BotHasBuildingFlag(a, 2))
                continue;
            const int64_t d = int64_t(a.pos.x - c.x) * (a.pos.x - c.x) + int64_t(a.pos.y - c.y) * (a.pos.y - c.y) +
                              int64_t(a.pos.z - c.z) * (a.pos.z - c.z);
            if (best < 0 || d < bestD)
            {
                best = int(i);
                bestD = d;
            }
        }
        const CPos targetCell = best >= 0 ? actors_[size_t(best)].cell : baseCenter;
        return BotFindPos(player, tmpl, baseCenter, targetCell, m.minBaseRadius, m.maxBaseRadius, true, m.tryMaintainDefenseRange, CVec::Make(0, 0), out);
    }
    if (type == 2)
    {
        // RequestedRefineries is always empty: no IBotSuggestRefineryProduction module in d2k
        const CPos resourceCenter = u.failCount > 0 ? baseCenter : (b.hasResourceCenter ? b.resourceCenter : baseCenter);
        std::vector<CPos> annulus, nearby;
        FindTilesInAnnulus(resourceCenter, m.minBaseRadius, m.maxBaseRadius, &annulus);
        for (size_t i = 0; i < annulus.size(); ++i)
            if (valuable && resources_[CellIndex(annulus[i])] > 0)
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
            BotShuffle<CPos> lazy(&nearby, &botRandom_);
            CPos r;
            for (int taken = 0; taken < m.maxResourceCells && lazy.Next(&r); ++taken)
                if (BotFindPos(player, tmpl, resourceCenter, r, m.minBaseRadius, m.maxBaseRadius, true, -1, CVec::Make(0, 0), out))
                    return true;
        }
        else
        {
            std::vector<int64_t> keys(nearby.size());
            for (size_t i = 0; i < nearby.size(); ++i)
                keys[i] = CellDistSq(nearby[i], actors_[size_t(closest)].cell);
            std::vector<int> order;
            BotStableOrder(keys, true, &order);
            for (size_t i = 0; i < order.size() && int(i) < m.maxResourceCells; ++i)
                if (BotFindPos(player, tmpl, resourceCenter, nearby[size_t(order[i])], m.minBaseRadius, m.maxBaseRadius, true, -1, CVec::Make(0, 0), out))
                    return true;
        }
    }
    // Building (and a refinery's fallback): a free spot somewhere in the base
    return BotFindPos(player, tmpl, baseCenter, baseCenter, m.minBaseRadius, m.maxBaseRadius, true, -1, CVec::Make(0, 0), out);
}

} // namespace openra_port
