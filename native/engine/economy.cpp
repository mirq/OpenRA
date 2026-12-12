// engine/economy.cpp -- plan P6: players, production and base building (SimWorld members).
// Ported, each function citing its C# source:
//   OpenRA.Mods.Common/Traits/Player/PlayerResources.cs, Power/Player/PowerManager.cs, Power/Power.cs,
//   Power/ScalePowerWithHealth.cs, Player/ProductionQueue.cs (+ ProductionItem),
//   Player/ClassicProductionQueue.cs, Player/TechTree.cs (prerequisites), Player/PlaceBuilding.cs,
//   Buildings/Building.cs, Buildings/BuildingUtils.cs, OpenRA.Mods.D2k/Traits/Buildings/D2kBuilding.cs,
//   OpenRA.Mods.D2k/Traits/World/BuildableTerrainLayer.cs, StoresPlayerResources.cs, KillsSelf.cs,
//   SpawnActorOnDeath.cs, World/ResourceLayer.cs, World/Locomotor.cs (UpdateCellCost).
// The data comes from PackBuilder's "economy" entry (D2kEconomy.cs, layout documented there).
#include "../script/mission.h"
#include "simworld.h"
#include "ecoact.h"

#include <stdlib.h>
#include <string.h>

#include "log.h"

namespace openra_port {

namespace {

struct EcoReader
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
    int S16()
    {
        if (!Need(2))
            return 0;
        const int v = int16_t(PackFile::ReadU16(p));
        p += 2;
        return v;
    }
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
    WVec Vec()
    {
        const int32_t x = S32(), y = S32(), z = S32();
        return WVec::Make(x, y, z);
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
        const int n = U8();
        for (int i = 0; i < n; ++i)
            out->push_back(Str());
    }
    uint64_t Set()
    {
        uint64_t m = 0;
        const int n = U8();
        for (int i = 0; i < n; ++i)
        {
            const int b = U8();
            if (b >= 64)
                ok = false;
            else
                m |= uint64_t(1) << b;
        }
        return m;
    }
};

bool Has(const std::vector<std::string>& list, const std::string& s)
{
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i] == s)
            return true;
    return false;
}

// Util.ApplyPercentageModifiers for one modifier (decimal arithmetic: exact, truncated).
int ApplyPercent(int number, int percent) { return int(int64_t(number) * percent / 100); }

void ReadEcoInfo(EcoReader& r, EcoInfo& e)
{
    r.Strs(&e.provides);
    r.Strs(&e.produces);
    e.bulkLocomotors.resize(r.U8()); // ECO8: LocomotorsForProducibles of the BulkProductionQueue (the starport)
    for (size_t i = 0; i < e.bulkLocomotors.size(); ++i)
        e.bulkLocomotors[i] = r.U8();
    e.airdrop = r.U8() != 0; // ECO9: ProductionBulkAirdrop
    e.airdropTransport = -1;
    e.landOffset = WVec::Make(0, 0, 0);
    if (e.airdrop)
    {
        e.airdropTransport = r.U8();
        e.landOffset = r.Vec();
    }
    e.powers.resize(r.U8()); // ECO10: the support powers
    for (size_t i = 0; i < e.powers.size(); ++i)
    {
        EcoInfo::SupportPowerDef& d = e.powers[i];
        d.orderName = r.Str();
        d.kind = r.U8();
        d.chargeInterval = r.S32();
        d.startCharged = r.U8() != 0;
        d.pausable = r.U8() != 0;
        r.Strs(&d.prerequisites);
        d.type.clear();
        d.actors.clear();
        if (d.kind == 1)
        {
            d.type = r.Str();
            d.actors.resize(r.U8());
            for (size_t k = 0; k < d.actors.size(); ++k)
                d.actors[k] = r.U8();
        }
        else if (d.kind != 0)
            r.ok = false;
    }
    e.power = r.S32();
    {
        const int sp = r.U8(); // bit 0 ScalePowerWithHealth, bit 1 powerdown-able (simgaps; old packs: 0 / 1)
        e.scalePower = (sp & 1) != 0;
        e.powerDownable = (sp & 2) != 0;
        e.lowPowerDisables = (sp & 4) == 0; // gaps-sim: bit 2 = outpostnopower (no lowpower grant)
    }
    e.storage = r.S32();

    e.isBuilding = r.U8() != 0;
    e.topLeft = CPos::Make(0, 0, 0);
    e.centerOffset = WVec::Make(0, 0, 0);
    e.dimensions = CVec::Make(1, 1);
    e.allowInvalidPlacement = false;
    e.terrainTypes = 0;
    e.requiresArea = false;
    e.adjacent = 0;
    e.d2k = false;
    e.damage = e.damageInterval = e.damageThresholdPercent = 0;
    e.damageTerrain = 0;
    e.startOnThreshold = e.concrete = e.concretePickAny = false;
    e.concreteW = e.concreteH = 0;
    e.totalTiles = e.safeTiles = e.damageThreshold = e.damageTicks = 0;
    if (e.isBuilding)
    {
        const int tx = r.S16(), ty = r.S16();
        e.topLeft = CPos::Make(tx, ty, 0);
        e.centerOffset = r.Vec();
        const int dx = r.S16(), dy = r.S16();
        e.dimensions = CVec::Make(dx, dy);
        const int nt = r.U8();
        for (int i = 0; i < nt; ++i)
        {
            const int x = r.S16(), y = r.S16();
            e.tiles.push_back(CVec::Make(x, y));
            e.tileTypes.push_back(char(r.U8()));
        }
        const int no = r.U8();
        for (int i = 0; i < no; ++i)
        {
            const int x = r.S16(), y = r.S16();
            e.occupied.push_back(CVec::Make(x, y));
        }
        e.allowInvalidPlacement = r.U8() != 0;
        e.terrainTypes = r.Set();
        e.requiresArea = r.U8() != 0;
        if (e.requiresArea)
        {
            e.adjacent = r.U8();
            r.Strs(&e.areaRequires);
        }
        r.Strs(&e.areaGives);
        e.d2k = r.U8() != 0;
        if (e.d2k)
        {
            e.damage = r.S32();
            e.damageInterval = r.S32();
            e.damageTerrain = r.Set();
            e.damageThresholdPercent = r.S32();
            e.startOnThreshold = r.U8() != 0;
            e.concrete = r.U8() != 0;
            r.Strs(&e.concretePrerequisites); // ECO4
            e.concretePickAny = r.U8() != 0;
            e.concreteW = r.U8();
            e.concreteH = r.U8();
            const int n = r.U8();
            for (int i = 0; i < n; ++i)
                e.concreteTiles.push_back(r.U8());
            e.totalTiles = r.S32();
            e.safeTiles = r.S32();
            e.damageThreshold = r.S32();
            e.damageTicks = r.S32();
        }
    }

    e.killsSelf = r.U8() != 0;
    e.ksEnabled = e.ksRemoveInstead = e.spawnOnDeath = false;
    e.ksLifetime = e.spawnTemplate = e.spawnProbability = 0;
    e.ksTerrainCondition = false;
    e.ksTerrain = 0;
    if (e.killsSelf)
    {
        e.ksEnabled = r.U8() != 0;
        e.ksRemoveInstead = r.U8() != 0;
        e.ksLifetime = r.S32();
        e.ksTerrainCondition = r.U8() != 0;
        if (e.ksTerrainCondition)
            e.ksTerrain = r.Set();
        e.spawnOnDeath = r.U8() != 0;
        if (e.spawnOnDeath)
        {
            e.spawnTemplate = r.U8();
            e.spawnProbability = r.S32();
        }
    }

    e.refinery = r.U8() != 0;
    e.freeActor = false;
    e.dockAngle = e.dockWait = e.dockMaxQueue = e.faActor = e.faCarrier = e.deliveryRange = 0;
    e.dockOffset = WVec::Make(0, 0, 0);
    e.deliveryOffset = e.spawnLocation = CVec::Make(0, 0);
    if (e.refinery)
    {
        e.dockOffset = r.Vec();
        e.dockAngle = r.S16();
        e.dockWait = r.S32();
        e.dockMaxQueue = r.S32();
        e.freeActor = r.U8() != 0;
        if (e.freeActor)
        {
            e.faActor = r.U8();
            e.faCarrier = r.U8();
            const int dx = r.S16(), dy = r.S16();
            e.deliveryOffset = CVec::Make(dx, dy);
            e.deliveryRange = r.S32();
            const int sx = r.S16(), sy = r.S16();
            e.spawnLocation = CVec::Make(sx, sy);
        }
    }

    e.harvester = r.U8() != 0;
    if (e.harvester)
    {
        e.harvCapacity = r.S32();
        e.baleLoadDelay = r.S32();
        e.baleUnloadDelay = r.S32();
        e.baleUnloadAmount = r.S32();
        e.harvestFacings = r.S32();
        e.fullyLoadedSpeed = r.S32();
        e.searchFromProcRadius = r.S32();
        e.searchFromHarvesterRadius = r.S32();
        e.waitDuration = r.S32();
        e.directionPenalty = r.S32();
        const int ux = r.S16(), uy = r.S16();
        e.unblockCell = CVec::Make(ux, uy);
        e.searchForDockDelay = r.S32();
        e.dockSeqLength = r.S32();
        e.dockSeqTick = r.S32();
        e.carryableOffset = r.Vec();
    }

    e.locomotor = r.S16();
    e.speed = r.S32();
    e.turnSpeed = r.S16();
    e.initialFacing = r.S16();

    e.aircraft = r.U8() != 0;
    e.canHover = e.takeOffOnCreation = false;
    e.idleBehavior = e.carrierKind = e.beforeLoadDelay = e.dropRange = 0;
    if (e.aircraft)
    {
        e.cruiseAltitude = r.S32();
        e.airSpeed = r.S32();
        e.airTurnSpeed = r.S16();
        e.turnDeadzone = r.S16();
        e.maximumPitch = r.S16();
        e.altitudeVelocity = r.S32();
        e.landAltitude = r.S32();
        e.landRange = r.S32();
        e.minAirborneAltitude = r.S32();
        e.vtol = r.U8() != 0;
        e.canSlide = r.U8() != 0;
        e.landableTerrain = r.Set();
        e.beforeUnloadDelay = r.S32();
        e.carryallOffset = r.Vec();
        std::vector<std::string> air;
        r.Strs(&air);
        e.airTargetTypes = 0;
        // the names are resolved against the combat name table by LoadEconomy
        for (size_t i = 0; i < air.size() && i < 32; ++i)
            e.provides.push_back("\x01" + air[i]);
        e.canHover = r.U8() != 0; // ECO6
        e.idleBehavior = r.U8();
        e.takeOffOnCreation = r.U8() != 0;
        e.carrierKind = r.U8();
        e.beforeLoadDelay = r.S32();
        e.dropRange = r.S32();
    }
    e.autoCarryable = r.U8() != 0; // ECO6
    e.autoCarryMinDistance = e.autoCarryable ? r.S32() : 0;

    e.bloom = r.U8() != 0;
    e.bloomLifetimeMin = e.bloomLifetimeMax = e.bloomGrowTicks0 = e.bloomTicks0 = 0;
    if (e.bloom)
    {
        e.bloomLifetimeMin = r.S32();
        e.bloomLifetimeMax = r.S32();
        e.bloomGrowTicks0 = r.S32(); // ECO5
        e.bloomTicks0 = r.S32();
    }

    const int exits = r.U8(); // ECO2
    for (int i = 0; i < exits && r.ok; ++i)
    {
        EcoExit x;
        const int cx = r.S16(), cy = r.S16();
        x.exitCell = CVec::Make(cx, cy);
        x.spawnOffset = r.Vec();
        x.facing = r.S16();
        x.exitDelay = r.S32();
        x.priority = r.S32();
        r.Strs(&x.types);
        e.exits.push_back(x);
    }
    e.rallyPoint = r.U8() != 0;
    if (e.rallyPoint)
    {
        const int n = r.U8();
        for (int i = 0; i < n; ++i)
        {
            const int dx = r.S16(), dy = r.S16();
            e.rallyPath.push_back(CVec::Make(dx, dy));
        }
    }
    e.primaryBuilding = r.U8() != 0;
    if (e.primaryBuilding)
        r.Strs(&e.primaryQueues);
    e.repairable = r.U8() != 0;
    e.repairPercent = e.repairInterval = e.repairStep = e.sellValue = 0;
    if (e.repairable)
    {
        e.repairPercent = r.S32();
        e.repairInterval = r.S32();
        e.repairStep = r.S32();
        e.sellValue = r.S32();
        const int n = r.U8();
        for (int i = 0; i < n; ++i)
            e.repairBonuses.push_back(r.S32());
    }
    e.cargo = r.U8() != 0;
    e.beforeUnload = e.afterUnload = e.betweenUnload = e.passengerFacing = 0;
    e.ejectOnDeath = false;
    if (e.cargo)
    {
        e.beforeUnload = r.S32();
        e.afterUnload = r.S32();
        e.betweenUnload = r.S32();
        e.passengerFacing = r.S16();
        e.ejectOnDeath = r.U8() != 0;
    }
    e.noSpace = r.U8() != 0; // ECO3
    e.hasTransform = r.U8() != 0; // ECO4: Transforms
    e.transformTmpl = e.transformFacing = -1;
    e.transformOffset = CVec::Make(0, 0);
    if (e.hasTransform)
    {
        e.transformTmpl = r.U8();
        e.transformFacing = r.S16();
        const int ox = r.S16();
        e.transformOffset = CVec::Make(ox, r.S16());
    }
    const int makeKind = r.U8(); // ECO4: WithMakeAnimation pausing Mobile; ECO7: 2 a building's (build-incomplete)
    e.makePause = makeKind == 1;
    e.makeBuilding = makeKind == 2;
    e.makeLength = e.makeTick = 0;
    if (makeKind != 0)
    {
        e.makeLength = r.S32();
        e.makeTick = r.S32();
    }
    e.sellable = r.U8() != 0; // ECO7: Sellable
    e.refundPercent = e.sellRefundValue = 0;
    e.skipMakeOnSell = e.sellUnsupported = e.sellSpawns = false;
    e.sellSpawnValuePercent = e.sellSpawnMinHpPercent = e.sellSpawnCost = 0;
    e.sellGuaranteed.clear();
    e.sellTypes.clear();
    if (e.sellable)
    {
        e.refundPercent = r.S32();
        e.skipMakeOnSell = r.U8() != 0;
        e.sellRefundValue = r.S32();
        e.sellUnsupported = r.U8() != 0;
        e.sellSpawns = r.U8() != 0; // SpawnActorsOnSell
        if (e.sellSpawns)
        {
            e.sellSpawnValuePercent = r.S32();
            e.sellSpawnMinHpPercent = r.S32();
            e.sellSpawnCost = r.S32();
            for (int list = 0; list < 2 && r.ok; ++list)
            {
                const int n = r.U8();
                for (int i = 0; i < n && r.ok; ++i)
                {
                    const int t = r.U8();
                    const int c = r.S32();
                    (list == 0 ? e.sellGuaranteed : e.sellTypes).push_back(std::make_pair(t, c));
                }
            }
        }
    }
    e.repairsUnits = r.U8() != 0; // ECO7: RepairsUnits
    e.ruValuePercentage = e.ruHpPerStep = e.ruInterval = 0;
    if (e.repairsUnits)
    {
        e.ruValuePercentage = r.S32();
        e.ruHpPerStep = r.S32();
        e.ruInterval = r.S32();
    }
    e.unitRepairable = r.U8() != 0; // ECO7: Repairable
    e.repairActors.clear();
    e.repairableHpPerStep = e.unitCost = 0;
    if (e.unitRepairable)
    {
        const int n = r.U8();
        for (int i = 0; i < n && r.ok; ++i)
            e.repairActors.push_back(r.Str());
        e.repairableHpPerStep = r.S32();
        e.unitCost = r.S32();
    }
    e.lineBuildRange = 0; // ECO5: LineBuild, LineBuildNode, WithWallSpriteBody
    e.lineBuildNodeTypes.clear();
    e.lineNodeTypes.clear();
    if (r.U8() != 0)
    {
        e.lineBuildRange = r.S32();
        r.Strs(&e.lineBuildNodeTypes);
    }
    if (r.U8() != 0)
        r.Strs(&e.lineNodeTypes);
    e.wallConnector = r.U8() != 0;
}

} // namespace

// ------------------------------------------------------------------ loading

void SimWorld::InitEcoFields(Actor& a)
{
    a.eco = -1;
    a.mobilePaused = false;
    a.buildIncomplete = false;
    a.tmpl = -1;
    a.buildingTiles.clear();
    a.powerTracked = false;
    a.powerAmount = 0;
    a.powerDown = false;
    a.d2kTotal = a.d2kSafe = a.d2kThreshold = a.d2kTicks = 0;
    a.ksEnabled = false;
    a.ksLifetime = 0;
    a.airborne = a.cruising = false;
    a.cargo = -1;
    a.carrying = false;
    a.landingCells.clear();
    a.carrier = -1;
    a.carryState = 0;
    a.carryAttached = a.autoReserved = a.hasCarryDest = false;
    a.carryDest = CPos::Make(0, 0, 0);
    a.notMobile = 0;
    a.harvContents = 0;
    a.unloadTicks = 0;
    a.reservedHost = a.lastReservedHost = -1;
    memset(&a.body, 0, sizeof(a.body));
    a.bodyAfter = NULL;
    a.bodyAfterKind = 0;
    a.dockReservations.clear();
    a.dockedClient = -1;
    a.bloomTicks = a.bloomGrowTicks = 0;
    a.rallyPath.clear();
    a.isPrimary = false;
    a.preventDock = false;
    a.repairers.clear();
    a.repairTicks = 0;
    a.repairActive = false;
    a.passengers.clear();
    a.transport = -1;
    a.cargoInitialised = false;
    a.crateCollected = false;
    a.crateTicks = 0;
    InitCreepFields(a, false);
}

bool SimWorld::LoadEconomy(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("economy");
    std::vector<uint8_t> buf;
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_ECO10)
    {
        snprintf(err, errLen, "economy entry missing (rebuild the mission pack)");
        return false;
    }
    buf.resize(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "economy entry unreadable");
        return false;
    }
    EcoReader r = { &buf[0], &buf[0] + buf.size(), true };
    const size_t cells = size_t(mapW_) * mapH_;

    nextActorId_ = uint32_t(r.S32());
    const int terrainCount = r.U8();
    for (int i = 0; i < terrainCount; ++i)
        terrainNames_.push_back(r.Str());
    if (!r.Need(cells))
    {
        snprintf(err, errLen, "economy: terrain truncated");
        return false;
    }
    baseTerrain_.assign(r.p, r.p + cells);
    r.p += cells;
    if (r.U8() != int(locomotors_.size()))
        r.ok = false;
    locoTerrain_.resize(locomotors_.size());
    for (size_t l = 0; l < locomotors_.size() && r.ok; ++l)
        for (int t = 0; t < terrainCount; ++t)
        {
            LocoTerrain lt;
            lt.cost = int16_t(r.S16());
            lt.speed = r.S32();
            locoTerrain_[l].push_back(lt);
        }
    const int edges = r.U16();
    for (int i = 0; i < edges; ++i)
    {
        const int x = r.S16(), y = r.S16();
        edgeCells_.push_back(CPos::Make(x, y, 0));
    }

    resourceName_ = r.Str();
    resourceValue_ = r.S32();
    resourceMaxDensity_ = r.U8();
    resourceTerrain_ = r.U8();
    resourceAllowed_ = r.Set();
    if (!r.Need(cells))
    {
        snprintf(err, errLen, "economy: resources truncated");
        return false;
    }
    resources_.assign(r.p, r.p + cells);
    r.p += cells;
    // Map.CustomTerrain at tick 0: ResourceLayer.CreateResourceCell under every resource, the map
    // buildings' concrete (D2kBuilding) elsewhere -- wherever the terrain differs from the tile's.
    customTerrain_.assign(cells, 255);
    for (size_t c = 0; c < cells; ++c)
    {
        if (resources_[c] != 0)
            customTerrain_[c] = uint8_t(resourceTerrain_);
        else if (terrain_[c] != baseTerrain_[c])
            customTerrain_[c] = terrain_[c];
        const int effective = customTerrain_[c] != 255 ? customTerrain_[c] : baseTerrain_[c];
        if (effective != terrain_[c])
        {
            snprintf(err, errLen, "economy: custom terrain at cell %lu not modelled", (unsigned long)c);
            return false;
        }
    }

    const int playerCount = r.U8();
    if (playerCount != int(playerNames_.size()))
        r.ok = false;
    players_.resize(size_t(playerCount));
    for (int p = 0; p < playerCount && r.ok; ++p)
    {
        EcoPlayer& pl = players_[size_t(p)];
        pl.actorOwner = p;
        pl.cash = r.S32();
        pl.resources = r.S32();
        pl.capacity = r.S32();
        pl.hasPower = r.U8() != 0;
        pl.powerProvided = r.S32();
        pl.powerDrained = r.S32();
        pl.wasLowPower = pl.powerProvided - pl.powerDrained < 0;
        r.Strs(&pl.prerequisites);
        pl.queues.resize(size_t(r.U8()));
        for (size_t q = 0; q < pl.queues.size() && r.ok; ++q)
        {
            EcoQueue& eq = pl.queues[q];
            eq.type = r.Str();
            eq.enabled = true; // ProductionQueue's constructor: Enabled = IsValidFaction
            eq.lowPowerModifier = r.S32();
            eq.speedUp = r.U8() != 0;
            const int n = r.U8();
            for (int i = 0; i < n; ++i)
                eq.speedReduction.push_back(r.S32());
            eq.itemLimit = r.S32();
            eq.queueLimit = r.S32();
            if (r.S32() >= 0)
            {
                snprintf(err, errLen, "economy: InfiniteBuildLimit not modelled");
                return false;
            }
            eq.bulk = r.U8() != 0; // ECO9: the BulkProductionQueue
            eq.payUpFront = eq.refundUndelivered = eq.deliveryStarted = false;
            eq.maxCapacity = eq.deliveryDelay = eq.deliveryLeft = 0;
            if (eq.bulk)
            {
                eq.maxCapacity = r.S32();
                eq.deliveryDelay = r.S32();
                eq.payUpFront = r.U8() != 0;
                eq.refundUndelivered = r.U8() != 0;
            }
            const int items = r.U8();
            for (int i = 0; i < items; ++i)
            {
                EcoQueueItemInfo it;
                it.tmpl = r.U8();
                it.cost = r.S32();
                it.time = r.S32();
                it.buildLimit = r.S32();
                r.Strs(&it.prerequisites);
                eq.items.push_back(it);
            }
        }
    }

    const int templates = r.U8();
    std::vector<EcoInfo> tinfo((size_t(templates)));
    for (int t = 0; t < templates && r.ok; ++t)
    {
        templateNames_.push_back(r.Str());
        ReadEcoInfo(r, tinfo[size_t(t)]);
    }
    if (r.U16() != int(actors_.size()))
        r.ok = false;
    ecoInfo_.resize(actors_.size());
    for (size_t i = 0; i < actors_.size() && r.ok; ++i)
        ReadEcoInfo(r, ecoInfo_[i]);
    loadDeliveries_.resize(size_t(r.U8())); // ECO3
    for (size_t i = 0; i < loadDeliveries_.size() && r.ok; ++i)
    {
        LoadDelivery& d = loadDeliveries_[i];
        d.refinery = r.U16();
        d.carrierId = uint32_t(r.S32());
        d.cargoId = uint32_t(r.S32());
        const int x = r.S16(), y = r.S16();
        d.edge = CPos::Make(x, y, 0);
        if (d.refinery >= int(actors_.size()) || d.cargoId != d.carrierId + 1)
            r.ok = false;
    }
    r.Strs(&unexported_); // ECO5: producible types the pack does not model (ordering one aborts)
    if (!r.ok || r.p != r.end || templateCombatBase_ + templates != int(combat_.size()) ||
        templates != int(templateReveal_.size()))
    {
        snprintf(err, errLen, "economy entry inconsistent");
        return false;
    }
    templateEcoBase_ = int(ecoInfo_.size());
    for (size_t t = 0; t < tinfo.size(); ++t)
        ecoInfo_.push_back(tinfo[t]);

    // The airborne target types (Aircraft records): names -> the combat name mask.
    for (size_t i = 0; i < ecoInfo_.size(); ++i)
    {
        EcoInfo& e = ecoInfo_[i];
        std::vector<std::string> keep;
        for (size_t k = 0; k < e.provides.size(); ++k)
        {
            if (e.provides[k].empty() || e.provides[k][0] != '\x01')
            {
                keep.push_back(e.provides[k]);
                continue;
            }
            const std::string name = e.provides[k].substr(1);
            bool found = false;
            for (size_t n = 0; n < combatNames_.size() && n < 32; ++n)
                if (combatNames_[n] == name)
                {
                    e.airTargetTypes |= uint32_t(1) << n;
                    found = true;
                }
            // A name outside the combat table (no weapon, warhead or priority mentions it) can never
            // match a mask: it contributes no bit.
            (void)found;
        }
        e.provides = keep;
    }

    // Mobile templates get their own mobile type.
    for (int t = 0; t < templates; ++t)
    {
        const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + t)];
        templateMobileType_.push_back(-1);
        if (e.locomotor < 0)
            continue;
        if (e.locomotor >= int(locomotors_.size()))
        {
            snprintf(err, errLen, "economy: template %s has an unknown locomotor", templateNames_[size_t(t)].c_str());
            return false;
        }
        MobileType mt;
        mt.name = templateNames_[size_t(t)];
        mt.locomotor = e.locomotor;
        mt.speed = e.speed;
        mt.turnSpeed = e.turnSpeed;
        templateMobileType_[size_t(t)] = int(mobileTypes_.size());
        mobileTypes_.push_back(mt);
    }

    // The map actors' state: building influence, power, D2kBuilding, KillsSelf.
    buildingInfluence_.assign(cells, std::vector<int>());
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        const EcoInfo& e = ecoInfo_[i];
        if (e.isBuilding)
            for (size_t k = 0; k < e.tiles.size(); ++k)
            {
                const CPos c = e.topLeft + e.tiles[k];
                a.buildingTiles.push_back(c);
                if (e.tileTypes[k] == '+') // Building.TransitOnlyCells (the repair pad)
                    map_.AddTransit(a.mapSlot, c);
                if (InMap(c))
                    buildingInfluence_[CellIndex(c)].push_back(int(i));
            }
        if (e.aircraft && a.inWorld) // Aircraft.GetCreationActivity of a map aircraft (Atreides 05's carryall)
            QueueActivity(a, true, Own(a, new AircraftCreationActivity()));
        if (e.power != 0)
        {
            a.powerTracked = true;
            a.powerAmount = e.scalePower ? ApplyPercent(e.power, int(int64_t(100) * a.hp / CombatOf(a).maxHp)) : e.power;
        }
        a.d2kTotal = e.totalTiles;
        a.d2kSafe = e.safeTiles;
        a.d2kThreshold = e.damageThreshold;
        a.d2kTicks = e.damageTicks;
        a.ksEnabled = e.killsSelf && e.ksEnabled;
        a.ksLifetime = e.ksLifetime;
        a.bloomGrowTicks = e.bloomGrowTicks0; // a map bloom (Atreides 04): SpiceBloom's constructor ran at the load
        a.bloomTicks = e.bloomTicks0;
        for (size_t k = 0; k < e.rallyPath.size(); ++k) // RallyPoint.ResetPath
            a.rallyPath.push_back(a.cell + e.rallyPath[k]);
        if (e.harvester && a.inWorld) // not in the world: a load delivery (Load, Carryall.cs)
        {
            // A map harvester (Atreides 06a): CreateActor's body animation, Harvester.Created (SearchOnCreation)
            PlayBodyRepeating(a);
            QueueActivity(a, true, Own(a, new FindAndDeliverResourcesActivity()));
        }
    }
    // GrantConditionOnPowerState.Created of a map actor reads the power of the actors added before it (UpdateActor
    // skips actors not in the world yet): the "disabled" RevealsShroud of an early outpost starts enabled and the
    // full range only replaces it in its first Tick, after Shroud.Tick resolved the cells (Atreides 06b).
    std::vector<int> provided(players_.size(), 0), drained(players_.size(), 0);
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        if (!a.inWorld || a.ownerIndex < 0)
            continue;
        const size_t o = size_t(a.ownerIndex);
        Reveal& v = reveal_[i];
        if (v.reveals && !v.airPair && !v.extGated && v.altRange >= 0)
            v.altActive = provided[o] < drained[o];
        if (a.powerTracked)
            (a.powerAmount > 0 ? provided[o] : drained[o]) += a.powerAmount > 0 ? a.powerAmount : -a.powerAmount;
    }
    ShroudAddMapActors();
    tracedResourcesValid_ = false;
    return true;
}

// ------------------------------------------------------------------ players

int SimWorld::PlayerCash(int player) const { return players_[size_t(player)].cash; }
int SimWorld::PlayerResources(int player) const { return players_[size_t(player)].resources; }
int SimWorld::PlayerResourceCapacity(int player) const { return players_[size_t(player)].capacity; }
int SimWorld::PowerProvided(int player) const { return players_[size_t(player)].powerProvided; }
int SimWorld::PowerDrained(int player) const { return players_[size_t(player)].powerDrained; }

// PlayerResources.TakeCash (spend resources before cash)
bool SimWorld::TakeCash(int player, int amount)
{
    EcoPlayer& p = players_[size_t(player)];
    if (p.cash + p.resources < amount)
        return false; // shortcut: the low funds notification is UI only
    p.resources -= amount;
    if (p.resources < 0)
    {
        p.cash += p.resources;
        p.resources = 0;
    }
    return true;
}

// PlayerResources.GiveResources (Earned/Spent are statistics only)
void SimWorld::GiveResources(int player, int amount)
{
    EcoPlayer& p = players_[size_t(player)];
    p.resources += amount;
    if (p.resources > p.capacity)
        p.resources = p.capacity;
}

// PowerManager.PowerState
int SimWorld::PowerState(int player) const
{
    const EcoPlayer& p = players_[size_t(player)];
    if (p.powerProvided >= p.powerDrained)
        return 0;
    if (p.powerProvided > p.powerDrained / 2)
        return 1;
    return 2;
}

// PowerManager.UpdateActor with Power.GetEnabledPower (ScalePowerWithHealth the only modifier).
void SimWorld::PowerUpdateActor(Actor& a)
{
    if (!a.inWorld || a.ownerIndex < 0)
        return;
    EcoPlayer& p = players_[size_t(a.ownerIndex)];
    if (!p.hasPower)
        return;
    const EcoInfo& e = EcoOf(a);
    const int old = a.powerTracked ? a.powerAmount : 0;
    // PowerMultiplier@POWERDOWN (Modifier 0 while "powerdown"): the actor's power is 0 (Util.ApplyPercentageModifiers)
    const int amount = a.powerDown ? 0 : e.scalePower ? ApplyPercent(e.power, int(int64_t(100) * a.hp / CombatOf(a).maxHp)) : e.power;
    a.powerTracked = true;
    a.powerAmount = amount;
    if (amount == old || p.devUnlimitedPower)
        return;
    if (old > 0)
        p.powerProvided -= old;
    else if (old < 0)
        p.powerDrained += old;
    if (amount > 0)
        p.powerProvided += amount;
    else if (amount < 0)
        p.powerDrained -= amount;
    // UpdatePowerState: INotifyPowerLevelChanged has no listener among the supported actors.
    p.wasLowPower = p.powerProvided - p.powerDrained < 0;
}

// PowerManager.RemoveActor
void SimWorld::PowerRemoveActor(Actor& a)
{
    if (!a.powerTracked || a.ownerIndex < 0)
        return;
    EcoPlayer& p = players_[size_t(a.ownerIndex)];
    a.powerTracked = false;
    if (!p.devUnlimitedPower)
    {
        if (a.powerAmount > 0)
            p.powerProvided -= a.powerAmount;
        else if (a.powerAmount < 0)
            p.powerDrained += a.powerAmount;
    }
    a.powerAmount = 0;
    if (p.devUnlimitedPower)
        return; // PowerManager.RemoveActor: the totals are not touched
    p.wasLowPower = p.powerProvided - p.powerDrained < 0;
}

// ------------------------------------------------------------------ tech tree and production

int SimWorld::TemplateIndex(const char* type) const
{
    for (size_t i = 0; i < templateNames_.size(); ++i)
        if (templateNames_[i] == type)
            return int(i);
    return -1;
}

const EcoQueueItemInfo* SimWorld::QueueItemInfo(int player, int queue, int tmpl) const
{
    const EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    for (size_t i = 0; i < q.items.size(); ++i)
        if (q.items[i].tmpl == tmpl)
            return &q.items[i];
    return NULL;
}

int SimWorld::QueueIndex(int player, const char* type) const
{
    if (player < 0 || player >= int(players_.size()))
        return -1;
    const EcoPlayer& p = players_[size_t(player)];
    for (size_t q = 0; q < p.queues.size(); ++q)
        if (p.queues[q].type == type)
            return int(q);
    return -1;
}

// TechTree.GatherOwnedPrerequisites contains `token`: the player actor's own, or an owned actor's.
bool SimWorld::HasPrerequisite(int player, const std::string& token) const
{
    // the player actor's ProvidesPrerequisites go with it when it is handed over (to an owner of the same faction here:
    // they duplicate the new owner's own; shortcut: a hand-over between factions would add the new owner's set again)
    if (players_[size_t(player)].actorOwner == player && Has(players_[size_t(player)].prerequisites, token))
        return true;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (a.ownerIndex == player && a.inWorld && Has(EcoOf(a).provides, token))
            return true;
    }
    return false;
}

// TechTree.HasPrerequisites ('!' inverts, '~' only hides)
bool SimWorld::PlayerHasPrerequisites(int player, const std::vector<std::string>& prereqs) const
{
    for (size_t i = 0; i < prereqs.size(); ++i)
    {
        std::string name;
        bool negated = false;
        for (size_t k = 0; k < prereqs[i].size(); ++k)
        {
            if (prereqs[i][k] == '!')
                negated = true;
            else if (prereqs[i][k] != '~')
                name += prereqs[i][k];
        }
        if (negated == HasPrerequisite(player, name))
            return false;
    }
    return true;
}

// TechTree.Watcher: HasPrerequisites ('!' inverts, '~' only hides) and the build limit.
// shortcut: evaluated on demand; OpenRA caches it per watcher and updates when actors are added or
// removed -- the same answer at every point the queue asks.
bool SimWorld::ItemBuildable(int player, const EcoQueueItemInfo& item) const
{
    if (players_[size_t(player)].devAllTech)
        return true; // DeveloperMode.AllTech: Producible.Keys
    for (size_t i = 0; i < item.prerequisites.size(); ++i)
    {
        std::string t = item.prerequisites[i];
        std::string s;
        for (size_t k = 0; k < t.size(); ++k)
            if (t[k] != '~')
                s += t[k];
        const bool negated = !s.empty() && s[0] == '!';
        std::string name;
        for (size_t k = 0; k < s.size(); ++k)
            if (s[k] != '!')
                name += s[k];
        if (negated == HasPrerequisite(player, name))
            return false;
    }
    if (item.buildLimit > 0)
    {
        int owned = 0;
        for (size_t i = 0; i < actors_.size(); ++i)
            if (actors_[i].ownerIndex == player && actors_[i].inWorld && actors_[i].tmpl == item.tmpl)
                ++owned;
        if (owned >= item.buildLimit)
            return false;
    }
    return true;
}

// Production traits (enabled, not paused) of `player` producing `type`.
// World.ActorsWithTrait<Production> keeps a killed actor until its Dispose frame-end task has run, so an actor killed by an
// order or a script before the player actor ticks (DevKill, Lua Kill) still counts in that tick (OpenRA.Mods.Common/Traits/
// Player/ClassicProductionQueue.cs Tick): the queue is cleared (refunded) one tick later. harkonnen-09a: 4 credits.
int SimWorld::ProducerCount(int player, const char* type) const
{
    int n = 0;
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].ownerIndex == player && actors_[i].inWorld && Has(EcoOf(actors_[i]).produces, type))
            ++n;
    return n;
}

// ClassicProductionQueue.GetBuildTime (ProductionQueue.GetBuildTime is exported as item.time).
int SimWorld::BuildTime(int player, int queue, const EcoQueueItemInfo& item) const
{
    const EcoQueue& p = players_[size_t(player)].queues[size_t(queue)];
    if (players_[size_t(player)].devFastBuild)
        return 0; // GetBuildTime: DeveloperMode.FastBuild
    int time = item.time;
    if (p.speedUp && !p.speedReduction.empty())
    {
        int count = ProducerCount(player, p.type.c_str());
        const int len = int(p.speedReduction.size());
        if (count < 1)
            count = 1;
        if (count > len)
            count = len;
        time = time * p.speedReduction[size_t(count - 1)] / 100;
    }
    return time;
}

void SimWorld::RefundItem(int player, ProductionItem& item)
{
    EcoPlayer& p = players_[size_t(player)];
    if (item.resourcesPaid > 0)
    {
        GiveResources(player, item.resourcesPaid); // RefundResources
        item.remainingCost += item.resourcesPaid;
    }
    p.cash += item.totalCost - item.remainingCost; // RefundCash
}

// ProductionQueue.ProductionItem.Tick
void SimWorld::ItemTick(int player, int queue, ProductionItem& item)
{
    EcoPlayer& p = players_[size_t(player)];
    const EcoQueue& q = p.queues[size_t(queue)];
    if (!item.started)
    {
        const EcoQueueItemInfo* info = QueueItemInfo(player, queue, item.tmpl);
        const int time = info ? BuildTime(player, queue, *info) : 0;
        if (time > 0)
            item.remainingTime = item.totalTime = time;
        item.started = true;
    }
    if (item.done)
    {
        // OnComplete (every tick while done): buildings only notify (UI) and wait for PlaceBuilding;
        // units are built at the frame end (production.cpp).
        if (!ecoInfo_[size_t(templateEcoBase_ + item.tmpl)].isBuilding)
        {
            FrameTask t;
            t.kind = FT_BUILD_UNIT;
            t.actor = player;
            t.arg = item.tmpl;
            t.cell = CPos::Make(0, 0, 0);
            t.pos = WPos::Make(0, 0, 0);
            t.owner = queue;
            t.facing = -1;
            t.speed = 0;
            frameTasks_.push_back(t);
        }
        return;
    }
    if (item.paused)
        return;
    if (p.hasPower && PowerState(player) != 0)
    {
        item.slowdown -= 100;
        if (item.slowdown < 0)
            item.slowdown = q.lowPowerModifier + item.slowdown;
        else
            return;
    }

    // !PayUpFront
    const int totalTime = item.totalTime > 1 ? item.totalTime : 1;
    const int expectedRemainingCost = item.remainingTime == 1 ? 0 : item.totalCost * item.remainingTime / totalTime;
    const int costThisFrame = item.remainingCost - expectedRemainingCost;
    if (p.resources > 0 && p.resources <= costThisFrame)
        item.resourcesPaid += p.resources;
    else if (p.resources > costThisFrame)
        item.resourcesPaid += costThisFrame;
    if (costThisFrame != 0 && !TakeCash(player, costThisFrame))
    {
        item.resourcesPaid -= p.resources;
        return;
    }
    item.remainingCost -= costThisFrame;
    item.remainingTime--;
    if (item.remainingTime > 0)
        return;
    item.done = true;
}

// ClassicProductionQueue.Tick -> ProductionQueue.TickInner (CancelUnbuildableItems, Queue[0].Tick)
void SimWorld::QueueTick(int player, int queue)
{
    EcoQueue& p = players_[size_t(player)].queues[size_t(queue)];
    if (p.bulk)
    {
        BulkQueueTick(player, queue); // the starport (starport.cpp)
        return;
    }
    // ClassicProductionQueue.Tick: Production traits of self.Owner (the player actor's owner); no Production trait is
    // ever paused here
    const int owner = players_[size_t(player)].actorOwner;
    const bool enabled = ProducerCount(owner, p.type.c_str()) > 0;
    if (owner != player && !p.queue.empty())
    {
        LogLine("simworld: a handed-over player actor's queue %s produces (not modelled)", p.type.c_str());
        SimAbort();
    }
    p.enabled = enabled;
    if (!enabled)
    {
        for (size_t i = 0; i < p.queue.size(); ++i) // ClearQueue
            RefundItem(player, p.queue[i]);
        p.queue.clear();
    }

    // CancelUnbuildableItems (by index in reverse)
    for (int i = int(p.queue.size()) - 1; i >= 0; --i)
    {
        const EcoQueueItemInfo* info = QueueItemInfo(player, queue, p.queue[size_t(i)].tmpl);
        if (p.enabled && info && ItemBuildable(player, *info))
            continue;
        RefundItem(player, p.queue[size_t(i)]);
        p.queue.erase(p.queue.begin() + i); // EndProduction
    }

    if (!p.queue.empty() && enabled)
        ItemTick(player, queue, p.queue[0]);
}

void SimWorld::PlayerTicks()
{
    for (size_t p = 0; p < players_.size(); ++p)
    {
        BotTick(int(p)); // ModularBot comes before the ClassicProductionQueues (bot.cpp)
        for (size_t q = 0; q < players_[p].queues.size(); ++q)
            QueueTick(int(p), int(q));
        SupportPowersTick(int(p)); // SupportPowerManager (after the production queues in the player's trait order)
        DevPowerTick(int(p));      // PowerManager (after the SupportPowerManager): DeveloperMode.UnlimitedPower
        if (skActive_)
            SkirmishVictoryTick(int(p)); // ConquestVictoryConditions (skirmishworld.cpp)
    }
}

// ProductionQueue.ResolveOrder "StartProduction" of every queue that builds `type` (BeginProduction
// with hasPriority = !queued = false).
bool SimWorld::StartProduction(int player, const char* type, int count)
{
    if (player < 0 || player >= int(players_.size()))
        return false;
    for (size_t i = 0; i < unexported_.size(); ++i)
        if (unexported_[i] == type)
        {
            LogLine("simworld: StartProduction %s (a producible type the pack does not model)", type);
            SimAbort();
        }
    const int tmpl = TemplateIndex(type);
    bool any = false;
    for (size_t q = 0; q < players_[size_t(player)].queues.size() && tmpl >= 0; ++q)
        if (QueueItemInfo(player, int(q), tmpl))
        {
            StartProductionIn(player, int(q), tmpl, count);
            any = true;
        }
    return any;
}

void SimWorld::StartProductionIn(int player, int queue, int tmpl, int count)
{
    EcoQueue& p = players_[size_t(player)].queues[size_t(queue)];
    const EcoQueueItemInfo* info = QueueItemInfo(player, queue, tmpl);
    if (!p.enabled || !info || !ItemBuildable(player, *info))
        return; // ignored, as OpenRA ignores it
    if (p.bulk && !BulkBuildable(player, queue, *info))
        return; // BulkProductionQueue: BuildableItems

    int fromLimit = 0x7FFFFFFF;
    int inQueue = 0;
    for (size_t i = 0; i < p.queue.size(); ++i)
        if (p.queue[i].tmpl == tmpl)
            ++inQueue;
    const bool allTech = players_[size_t(player)].devAllTech; // no limits with AllTech
    if (!allTech && p.queueLimit > 0)
        fromLimit = p.queueLimit - int(p.queue.size());
    if (!allTech && p.itemLimit > 0 && p.itemLimit - inQueue < fromLimit)
        fromLimit = p.itemLimit - inQueue;
    if (!allTech && info->buildLimit > 0)
    {
        int owned = 0;
        for (size_t i = 0; i < actors_.size(); ++i)
            if (actors_[i].ownerIndex == player && actors_[i].tmpl == tmpl)
                ++owned;
        if (info->buildLimit - (inQueue + owned) < fromLimit)
            fromLimit = info->buildLimit - (inQueue + owned);
    }
    if (fromLimit <= 0)
        return;

    const int amount = count < fromLimit ? count : fromLimit;
    for (int n = 0; n < amount; ++n)
    {
        EcoPlayer& pl = players_[size_t(player)];
        if (p.payUpFront && info->cost > pl.cash + pl.resources)
            return;
        ProductionItem item;
        memset(&item, 0, sizeof(item));
        item.tmpl = tmpl;
        item.totalTime = item.remainingTime = 1;
        item.totalCost = item.remainingCost = info->cost;
        if (p.payUpFront)
        {
            // BeginProduction with PayUpFront: what resources cover, TakeCash(TotalCost), nothing left to pay
            if (pl.resources > 0 && pl.resources <= item.totalCost)
                item.resourcesPaid = pl.resources;
            else if (pl.resources > item.totalCost)
                item.resourcesPaid = item.totalCost;
            TakeCash(player, item.totalCost);
            item.remainingCost = 0;
        }
        p.queue.push_back(item);
    }
}

bool SimWorld::PlaceBuilding(int player, const char* type, CPos topLeft)
{
    const int tmpl = TemplateIndex(type);
    if (player < 0 || player >= int(players_.size()) || tmpl < 0 || !ecoInfo_[size_t(templateEcoBase_ + tmpl)].isBuilding)
        return false;
    FrameTask t;
    t.kind = FT_PLACE_BUILDING;
    t.actor = player;
    t.arg = tmpl;
    t.cell = topLeft;
    t.pos = WPos::Make(0, 0, 0);
    frameTasks_.push_back(t);
    return true;
}

int SimWorld::QueueCount(int player) const
{
    return player >= 0 && player < int(players_.size()) ? int(players_[size_t(player)].queues.size()) : 0;
}

const char* SimWorld::QueueType(int player, int queue) const
{
    return players_[size_t(player)].queues[size_t(queue)].type.c_str();
}

bool SimWorld::QueueEnabled(int player, int queue) const
{
    return players_[size_t(player)].queues[size_t(queue)].enabled;
}

int SimWorld::QueueItemCountAt(int player, int queue) const
{
    return queue >= 0 && queue < QueueCount(player) ? int(players_[size_t(player)].queues[size_t(queue)].queue.size()) : 0;
}

bool SimWorld::QueueItemAt(int player, int queue, int index, SimQueueItem* out) const
{
    if (index < 0 || index >= QueueItemCountAt(player, queue))
        return false;
    const ProductionItem& it = players_[size_t(player)].queues[size_t(queue)].queue[size_t(index)];
    out->type = templateNames_[size_t(it.tmpl)].c_str();
    out->totalTime = it.totalTime;
    out->remainingTime = it.remainingTime;
    out->totalCost = it.totalCost;
    out->remainingCost = it.remainingCost;
    out->done = it.done;
    out->paused = it.paused;
    return true;
}

void SimWorld::BuildableItemsAt(int player, int queue, std::vector<std::string>* out) const
{
    out->clear();
    if (queue < 0 || queue >= QueueCount(player))
        return;
    const EcoQueue& q = players_[size_t(player)].queues[size_t(queue)];
    if (!q.enabled)
        return;
    for (size_t i = 0; i < q.items.size(); ++i)
        if (q.bulk ? BulkBuildable(player, queue, q.items[i]) : ItemBuildable(player, q.items[i]))
            out->push_back(templateNames_[size_t(q.items[i].tmpl)]);
}

int SimWorld::QueueItemCount(int player) const { return QueueItemCountAt(player, QueueIndex(player, "Building")); }

bool SimWorld::QueueItem(int player, int index, SimQueueItem* out) const
{
    return QueueItemAt(player, QueueIndex(player, "Building"), index, out);
}

void SimWorld::BuildableItems(int player, std::vector<std::string>* out) const
{
    BuildableItemsAt(player, QueueIndex(player, "Building"), out);
}

int SimWorld::ItemCost(int player, const char* type) const
{
    const int tmpl = TemplateIndex(type);
    for (int q = 0; q < QueueCount(player) && tmpl >= 0; ++q)
    {
        const EcoQueueItemInfo* info = QueueItemInfo(player, q, tmpl);
        if (info)
            return info->cost;
    }
    return -1;
}

// ------------------------------------------------------------------ placement

bool SimWorld::AnyBuildingAt(CPos cell, int except) const
{
    if (!InMap(cell))
        return false;
    const std::vector<int>& b = buildingInfluence_[CellIndex(cell)];
    for (size_t i = 0; i < b.size(); ++i)
        if (b[i] != except)
            return true;
    return false;
}

// BuildingUtils.CanPlaceBuilding / IsCellBuildable (no Replaceable actors, flat map: no ramps).
bool SimWorld::CanPlaceBuildingAt(int tmpl, CPos topLeft, int toIgnore) const
{
    const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    if (e.allowInvalidPlacement)
        return true;
    for (size_t k = 0; k < e.tiles.size(); ++k)
        if (!IsCellBuildable(tmpl, topLeft + e.tiles[k], toIgnore))
            return false;
    return true;
}

// BuildingUtils.IsCellBuildable (no Replacement: PackBuilder; AllowInvalidPlacement is handled by the caller);
// toIgnore: an actor index (-1: none) skipped among the cell's actors (Transforms.CanDeploy: the mcv itself)
bool SimWorld::IsCellBuildable(int tmpl, CPos c, int toIgnore) const
{
    const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    if (!CanStayInCell(c)) // Map.Contains
        return false;
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(c, &ids, &subs);
    for (size_t k = 0; k < ids.size(); ++k)
        if (toIgnore < 0 || ids[k] != actors_[size_t(toIgnore)].mapSlot)
            return false;
    // BuildingInfluence.AnyBuildingAt: building bibs and pathable footprint cells (not in the ActorMap) block too
    if (AnyBuildingAt(c, -1))
        return false;
    return (e.terrainTypes & (uint64_t(1) << terrain_[CellIndex(c)])) != 0;
}

// BuildingInfo.IsCloseEnoughToBase (no RequiresBaseProvider, no ally build radius: PackBuilder).
bool SimWorld::IsCloseEnoughToBase(int player, int tmpl, CPos topLeft) const
{
    const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    if (!e.requiresArea || players_[size_t(player)].devBuildAnywhere)
        return true; // RequiresBuildableArea absent, or DeveloperMode.BuildAnywhere
    const int adj = e.adjacent;
    // Map.Clamp: into [Bounds.Left, Bounds.Right - 1] x [Bounds.Top, Bounds.Bottom - 1]
    const int minX = bounds_[0], maxX = bounds_[0] + bounds_[2] - 1, minY = bounds_[1], maxY = bounds_[1] + bounds_[3] - 1;
    int sx = topLeft.X() - adj, sy = topLeft.Y() - adj;
    int ex = topLeft.X() + e.dimensions.x + adj, ey = topLeft.Y() + e.dimensions.y + adj;
    sx = sx < minX ? minX : sx > maxX ? maxX : sx;
    sy = sy < minY ? minY : sy > maxY ? maxY : sy;
    ex = ex < minX ? minX : ex > maxX ? maxX : ex;
    ey = ey < minY ? minY : ey > maxY ? maxY : ey;
    for (int y = sy; y < ey; ++y)
        for (int x = sx; x < ex; ++x)
        {
            const CPos c = CPos::Make(x, y, 0);
            // ActorMap.GetActorsAt + BuildingInfluence.GetBuildingsAt: only buildings give area here.
            const std::vector<int>& b = buildingInfluence_[CellIndex(c)];
            bool candidate = false;
            for (size_t i = 0; i < b.size() && !candidate; ++i)
            {
                const Actor& a = actors_[size_t(b[i])];
                if (!a.inWorld || a.ownerIndex != player)
                    continue;
                const EcoInfo& g = EcoOf(a);
                for (size_t k = 0; k < g.areaGives.size() && !candidate; ++k)
                    candidate = Has(e.areaRequires, g.areaGives[k]);
            }
            if (!candidate)
                continue;
            for (size_t k = 0; k < e.tiles.size(); ++k)
            {
                const CPos t = topLeft + e.tiles[k];
                const int dx = x - t.X(), dy = y - t.Y();
                if ((dx < 0 ? -dx : dx) <= adj && (dy < 0 ? -dy : dy) <= adj)
                    return true;
            }
        }
    return false;
}

bool SimWorld::CanPlaceBuilding(int player, const char* type, CPos topLeft) const
{
    const int tmpl = TemplateIndex(type);
    if (player < 0 || player >= int(players_.size()) || tmpl < 0 || !ecoInfo_[size_t(templateEcoBase_ + tmpl)].isBuilding)
        return false;
    return CanPlaceBuildingAt(tmpl, topLeft) && IsCloseEnoughToBase(player, tmpl, topLeft);
}

bool SimWorld::HasConcrete(CPos cell) const
{
    if (!InMap(cell))
        return false;
    const int t = customTerrain_[CellIndex(cell)];
    if (t == 255)
        return false;
    for (size_t k = 0; k < ecoInfo_.size(); ++k)
        if (ecoInfo_[k].concrete && !ecoInfo_[k].concreteTiles.empty() && ecoInfo_[k].concreteTiles[0] == t)
            return true;
    return false;
}

bool SimWorld::BuildingTiles(const char* type, std::vector<CVec>* tiles) const
{
    const int tmpl = TemplateIndex(type);
    if (tmpl < 0 || !ecoInfo_[size_t(templateEcoBase_ + tmpl)].isBuilding)
        return false;
    *tiles = ecoInfo_[size_t(templateEcoBase_ + tmpl)].tiles;
    return true;
}

// PlaceBuilding.ResolveOrder's frame end task ("PlaceBuilding", no variants, no replacements).
void SimWorld::DoPlaceBuilding(int player, int tmpl, CPos topLeft)
{
    // The first queue that CanBuild the type and has it done.
    int queue = -1;
    for (int q = 0; q < QueueCount(player) && queue < 0; ++q)
    {
        const EcoQueueItemInfo* qi = QueueItemInfo(player, q, tmpl);
        if (!qi || !ItemBuildable(player, *qi))
            continue;
        const std::vector<ProductionItem>& items = players_[size_t(player)].queues[size_t(q)].queue;
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].done && items[i].tmpl == tmpl)
                queue = q;
    }
    if (queue < 0)
        return;
    EcoQueue& p = players_[size_t(player)].queues[size_t(queue)];
    size_t item = p.queue.size();
    for (size_t i = 0; i < p.queue.size() && item == p.queue.size(); ++i)
        if (p.queue[i].done && p.queue[i].tmpl == tmpl)
            item = i;
    if (item == p.queue.size())
        return;
    const EcoInfo& lb = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    if (lb.lineBuildRange > 0)
    {
        LineBuildPlace(player, tmpl, topLeft); // the "LineBuild" order (walls): no placement check
        p.queue.erase(p.queue.begin() + long(item)); // EndProduction
        return;
    }
    if (!CanPlaceBuildingAt(tmpl, topLeft) || !IsCloseEnoughToBase(player, tmpl, topLeft))
        return;

    // World.CreateActor: the constructor and INotifyCreated (FreeActorWithDelivery delivers), then
    // World.Add. INotifyBuildingPlaced has no simulation listener here.
    const int idx = CreateActor(tmpl, player, topLeft, false, WPos::Make(0, 0, 0), -1);
    const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    if (e.freeActor)
        DoDelivery(idx);
    AddToWorld(idx);
    if (script_)
        script_->OnBuildingPlaced(player, idx);
    p.queue.erase(p.queue.begin() + long(item)); // EndProduction
}

// ------------------------------------------------------------------ walls (Atreides 04)

// PlaceBuilding.ResolveOrder's "LineBuild" branch: the parent first, then the segments of
// BuildingUtils.GetLineBuildCells (per direction: the first cell that is explored and not buildable
// decides; a LineBuildNode of the NodeTypes there gets the cells between). World.CreateActor adds
// each at once; INotifyBuildingPlaced: the script's OnBuildingPlaced. No Replacement (PackBuilder).
void SimWorld::LineBuildPlace(int player, int tmpl, CPos topLeft)
{
    const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    const int placed = CreateActor(tmpl, player, topLeft, false, WPos::Make(0, 0, 0), -1);
    AddToWorld(placed);
    if (script_)
        script_->OnBuildingPlaced(player, placed);

    // (topLeft itself is occupied by the parent now: GetLineBuildCells' first yield never comes)
    static const int dx[4] = { 1, 0, -1, 0 }, dy[4] = { 0, 1, 0, -1 };
    for (int d = 0; d < 4; ++d)
    {
        int dir = 0;
        for (int i = 1; i < e.lineBuildRange && dir == 0; ++i)
        {
            const CPos c = CPos::Make(topLeft.X() + i * dx[d], topLeft.Y() + i * dy[d], 0);
            if (IsCellBuildable(tmpl, c) || !IsExplored(player, c))
                continue;
            // Cell contains an actor. Is it the type we want? (ActorMap.GetActorsAt order)
            std::vector<uint32_t> ids;
            std::vector<int> subs;
            if (InMap(c))
                map_.GetInfluenceAt(c, &ids, &subs);
            bool connector = false;
            for (size_t k = 0; k < ids.size() && !connector; ++k)
            {
                const Actor& n = actors_[size_t(ids[k]) - 1]; // ActorMap slots follow the actor list
                if (n.eco < 0)
                    continue;
                const std::vector<std::string>& types = EcoOf(n).lineNodeTypes;
                for (size_t t = 0; t < types.size() && !connector; ++t)
                    for (size_t u = 0; u < e.lineBuildNodeTypes.size(); ++u)
                        connector = connector || types[t] == e.lineBuildNodeTypes[u];
            }
            dir = connector ? i : -1;
        }
        for (int i = 1; i < dir; ++i)
        {
            const CPos c = CPos::Make(topLeft.X() + i * dx[d], topLeft.Y() + i * dy[d], 0);
            const int segment = CreateActor(tmpl, player, c, false, WPos::Make(0, 0, 0), -1);
            AddToWorld(segment);
            if (script_)
                script_->OnBuildingPlaced(player, segment);
        }
    }
}

// WithWallSpriteBody's connection mask (its Tick: the orthogonal neighbours with a "wall" connector):
// bit 1 the wall above, 2 right, 4 below, 8 left; -1 if the actor is not a wall connector.
int SimWorld::WallConnections(const Actor& a) const
{
    if (a.eco < 0 || !EcoOf(a).wallConnector)
        return -1;
    static const int dx[4] = { 0, 1, 0, -1 }, dy[4] = { -1, 0, 1, 0 };
    int mask = 0;
    for (int d = 0; d < 4; ++d)
    {
        const CPos c = CPos::Make(a.cell.X() + dx[d], a.cell.Y() + dy[d], 0);
        if (!InMap(c))
            continue;
        const std::vector<int>& b = buildingInfluence_[CellIndex(c)];
        for (size_t k = 0; k < b.size(); ++k)
        {
            const Actor& n = actors_[size_t(b[k])];
            if (n.inWorld && n.eco >= 0 && EcoOf(n).wallConnector && n.cell.bits == c.bits)
                mask |= 1 << d;
        }
    }
    return mask;
}

// ------------------------------------------------------------------ actor life cycle

// World.CreateActor(addToWorld: false): the next ActorID, traits constructed from the template.
int SimWorld::CreateActor(int tmpl, int owner, CPos location, bool hasCenter, WPos center, int facing,
                          bool mobileLocation)
{
    tmpl = ResolveVariant(tmpl, owner); // skirmish: the faction's variant of a faction-dependent type
    const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    Actor a;
    a.id = nextActorId_++;
    a.type = templateNames_[size_t(tmpl)];
    a.owner = playerNames_[size_t(owner)];
    a.ownerIndex = owner;
    a.index = int(actors_.size());
    a.ctx = NULL;
    a.inWorld = false;
    a.current = NULL;
    InitEcoFields(a);
    a.tmpl = tmpl;
    a.eco = templateEcoBase_ + tmpl;

    // The combat record is copied per actor: building positions move with the location, an
    // aircraft's target types follow its airborne condition.
    CombatInfo c = combat_[size_t(templateCombatBase_ + tmpl)];
    const WVec shift = WVec::Make(location.X() * 1024, location.Y() * 1024, 0);
    if (!e.aircraft && e.locomotor < 0)
        for (size_t k = 0; k < c.targetablePositions.size(); ++k)
            c.targetablePositions[k] = WPos::Add(c.targetablePositions[k], shift);
    combat_.push_back(c);
    a.info = int(combat_.size()) - 1;
    a.hp = c.initHp;
    a.stance = c.initStance;
    a.cloakRemaining = c.cloakInitialDelay; // Cloak's constructor
    a.demolishPausesMobile = (c.demolishFlags & 2) != 0;

    a.mobileType = templateMobileType_[size_t(tmpl)];
    a.facing = -1;
    a.cell = location;
    a.subCell = 0;
    if (e.isBuilding)
    {
        a.pos = WPos::Add(CenterOfCell(location), e.centerOffset);
        for (size_t k = 0; k < e.occupied.size(); ++k)
        {
            a.occupied.push_back(location + e.occupied[k]);
            a.occupiedSubCell.push_back(0);
        }
        for (size_t k = 0; k < e.tiles.size(); ++k)
        {
            a.buildingTiles.push_back(location + e.tiles[k]);
        }
    }
    else if (e.aircraft)
    {
        a.pos = hasCenter ? center : CenterOfCell(location);
        a.cell = CellContaining(a.pos);
        a.facing = facing;
    }
    else if (a.mobileType >= 0)
    {
        // Mobile's constructor without LocationInit / CenterPositionInit: cell 0,0, position zero.
        const bool shares = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)].sharesCell;
        a.cell = CPos::Make(0, 0, 0);
        a.subCell = shares ? defaultSubCell_ : 0;
        a.pos = WPos::Make(0, 0, 0);
        a.facing = e.initialFacing;
        if (mobileLocation)
        {
            // LocationInit: FromCell = ToCell = location, SetCenterPosition(CenterOfSubCell(...));
            // FacingInit, else InitialFacing.
            a.cell = location;
            a.pos = WPos::Add(CenterOfCell(location), OffsetOfSubCell(a.subCell));
            if (facing >= 0)
                a.facing = facing;
            a.occupied.push_back(location); // Mobile.OccupiedCells (RevealsShroud's footprint before AddedToWorld)
            a.occupiedSubCell.push_back(a.subCell);
        }
    }
    else if (unitInfo_[size_t(a.eco)].husk)
    {
        // Husk: TopLeft = LocationInit, CenterPosition = CenterPositionInit, Facing = FacingInit (else
        // 512); OccupiedCells = TopLeft (FullCell) once in the world.
        a.pos = hasCenter ? center : CenterOfCell(location);
        a.facing = facing >= 0 ? facing : 512;
        a.occupied.push_back(location);
        a.occupiedSubCell.push_back(0);
    }
    else
    {
        // Immobile: OccupiedCells = its location
        a.pos = hasCenter ? center : CenterOfCell(location);
        a.facing = -1;
        if (unitInfo_[size_t(a.eco)].immobileOccupies || c.crate)
        {
            a.occupied.push_back(location); // Immobile.OccupiedCells (the spice bloom); Crate.OccupiedCells (FullCell)
            a.occupiedSubCell.push_back(0);
        }
    }

    for (size_t k = 0; k < e.rallyPath.size(); ++k) // RallyPoint's constructor: ResetPath
        a.rallyPath.push_back(location + e.rallyPath[k]);
    a.fromCell = a.toCell = a.cell;
    a.fromSub = a.toSub = a.subCell;
    a.oldPos = WPos::Make(0, 0, 0);
    a.oldFacing = a.facing;
    a.movementTypes = 0;
    a.turnToMove = false;
    a.moveResult = MOVE_INPROGRESS;
    a.isBlocking = false;
    a.tempOriginal = a.tempChanging = a.tempRemaining = -1;
    a.capturedExpiries.clear();
    a.capturedPermanent = 0;
    a.isDead = false;
    a.inWorldHist = 0;
    a.deathTypes = 0;
    a.disposing = false;
    a.nextScanTime = 0;
    InitArms(a);
    a.isAiming = a.wasAiming = false;
    a.remainingDuration = 0;
    a.isProne = false;
    a.wibState = 3;
    a.idleDelay = a.idleSequence = 0;
    a.wibDirty = a.wasModifying = false;
    memset(&a.anim, 0, sizeof(a.anim));
    a.anim.hasTickFunc = true;

    a.ksEnabled = e.killsSelf && e.ksEnabled;
    a.ksLifetime = e.ksLifetime;
    if (e.bloom)
        a.bloomGrowTicks = sharedRandom_.Next(e.bloomLifetimeMin, e.bloomLifetimeMax); // SpiceBloom's constructor
    if (c.hasInfantryBody)
        a.idleDelay = sharedRandom_.Next(c.minIdleDelay, c.maxIdleDelay); // WithInfantryBody.Created
    if (e.harvester)
        PlayBodyRepeating(a);
    InitCreepFields(a, true); // KillsSelf's lifetime, Wanders' countdown (plan P9)
    InitUnitFields(a, true);  // GrantRandomCondition's draw (husks), ChangesHealth state

    ::openra_port::Actor blocker;
    memset(&blocker, 0, sizeof(blocker));
    blocker.owner = owner;
    blocker.kind = a.mobileType >= 0 ? MOBILE_STATIONARY : NOT_MOBILE;
    a.mapSlot = map_.Add(blocker);
    for (size_t k = 0; k < a.buildingTiles.size() && k < e.tileTypes.size(); ++k)
        if (e.tileTypes[k] == '+') // Building.TransitOnlyCells (the repair pad)
            map_.AddTransit(a.mapSlot, a.buildingTiles[k]);

    actors_.push_back(a);
    Actor& added = actors_.back();
    if (c.falls) // FallsToEarth.Created: QueueActivity(false, new FallToEarth(self, info)) (its draw)
        QueueActivity(added, false, Own(added, new FallToEarthActivity(*this, added)));
    SetCrushableFlags(added);
    ShroudActorCreated(added, tmpl, location);
    if (added.mobileType >= 0)
    {
        InitCtx(added);
        const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(added.mobileType)].locomotor)];
        added.ctx->hpfNone = l.hpfNone;
        added.ctx->hpfImmovable = l.hpfImmovable;
    }
    if (EcoOf(added).makeBuilding)
    {
        added.buildIncomplete = true; // WithMakeAnimation.Created -> Forward (runtime actors: no SkipMakeAnimsInit)
        StartBodyMake(added, BODY_MAKE);
    }
    if (CombatOf(added).pausedByMake && !EcoOf(added).makeBuilding)
    {
        // AttackTurreted.PauseOnCondition build-incomplete without a WithMakeAnimation granting it (not exported)
        LogLine("simworld: %s: a paused AttackTurreted without a make animation (not ported)", added.type.c_str());
        SimAbort();
    }
    if (script_)
        script_->ApplyOwnerAutoTarget(added.index); // the owner's AutoTarget (stance, priorities)
    return added.index;
}

// World.Add -> INotifyAddedToWorld, in the supported actors' trait order: Building/D2kBuilding,
// Mobile / Aircraft (ActorMap), StoresPlayerResources, Power, KillsSelf.
void SimWorld::AddToWorld(int index)
{
    Actor& a = actors_[size_t(index)];
    if (a.inWorld)
        return;
    const EcoInfo& e = EcoOf(a);
    a.inWorld = true;
    BotIndexAdded(index); // World.Add: ActorAdded (the bot modules' ActorIndexes)
    SupportPowersActorAdded(index); // ... and SupportPowerManager.ActorAdded
    if (!e.noSpace)
        MapsAddPosition(index); // World.AddToMaps (Mobile / Building / Aircraft / Immobile / Husk AddedToWorld)
    if (script_)
        script_->OnAddedToWorld(index); // ScriptTriggers: the first INotifyAddedToWorld (plan P7)
    ShroudAddedToWorld(a); // RevealsShroud.AddedToWorld
    if (e.isBuilding)
    {
        for (size_t c = 0; c < a.occupied.size(); ++c)
        {
            map_.AddInfluence(a.mapSlot, a.occupied[c], 0);
            PathCellUpdated(a.occupied[c]);
        }
        for (size_t k = 0; k < a.buildingTiles.size(); ++k)
            if (InMap(a.buildingTiles[k]))
                buildingInfluence_[CellIndex(a.buildingTiles[k])].push_back(index);
        BuildingAddedToWorld(a);
    }
    else if (a.mobileType >= 0)
        AddInfluence(a);
    else if (UnitOf(a).husk || UnitOf(a).immobileOccupies || CombatOf(a).crate)
    {
        // Husk.AddedToWorld: World.AddToMaps (ActorMap influence); an immovable blocker for the path finders
        map_.AddInfluence(a.mapSlot, a.occupied[0], 0);
        PathCellUpdated(a.occupied[0]);
    }
    else if (e.aircraft)
    {
        const int altitude = a.pos.z;
        if (altitude >= e.minAirborneAltitude)
            a.airborne = true;
        if (altitude == e.cruiseAltitude)
            a.cruising = true;
        combat_[size_t(a.info)].targetTypes = a.airborne ? e.airTargetTypes : combat_[size_t(a.info)].landedTargetTypes; // (map aircraft: their own record)
    }
    if (skActive_ && a.info >= 0 && CombatOf(a).crate)
        ++skCrates_; // Crate.AddedToWorld: CrateSpawner.IncrementCrates
    if (e.storage != 0)
        players_[size_t(a.ownerIndex)].capacity += e.storage; // StoresPlayerResources.AddedToWorld
    if (e.power != 0)
        PowerUpdateActor(a);
    if (a.ksEnabled && a.ksLifetime == 0)
        QueueFrameTask(FT_KILL_SELF, index, 0); // KillsSelf.TraitEnabled
}

// World.Remove -> INotifyRemovedFromWorld (and Actor.Dispose's INotifyActorDisposing). ownerChange: the World.Remove
// of Actor.ChangeOwnerSync (capture.cpp): no disposing (the frozen actor stays valid, activities and cells are kept).
void SimWorld::RemoveFromWorld(int index, bool ownerChange)
{
    Actor& a = actors_[size_t(index)];
    const EcoInfo& e = EcoOf(a);
    BotIndexRemoved(index); // World.Remove: ActorRemoved
    SupportPowersActorRemoved(index); // ... and SupportPowerManager.ActorRemoved
    if (script_)
    {
        // World.Remove: IsInWorld = false, then INotifyRemovedFromWorld with ScriptTriggers first
        // (plan P7); the native steps below still see the actor as in the world.
        a.inWorld = false;
        script_->OnRemovedFromWorld(index);
        a.inWorld = true;
    }
    RemoveInfluence(a); // World.Remove
    if (skActive_ && a.info >= 0 && CombatOf(a).crate && !ownerChange)
        --skCrates_; // Crate.RemovedFromWorld: CrateSpawner.DecrementCrates
    if (a.mobileType < 0)
        for (size_t c = 0; c < a.occupied.size(); ++c)
            PathCellUpdated(a.occupied[c]);
    if (!e.noSpace)
        MapsRemovePosition(index); // World.RemoveFromMaps
    if (ownerChange)
        RemoveShroudSources(a); // RevealsShroud.RemovedFromWorld
    else
        ShroudRemovedFromWorld(a);
    for (size_t k = 0; k < a.buildingTiles.size(); ++k)
        if (InMap(a.buildingTiles[k]))
        {
            std::vector<int>& b = buildingInfluence_[CellIndex(a.buildingTiles[k])];
            for (size_t i = 0; i < b.size(); ++i)
                if (b[i] == index)
                {
                    b.erase(b.begin() + long(i));
                    break;
                }
        }
    for (size_t c = 0; c < a.landingCells.size(); ++c)
    {
        map_.RemoveInfluence(a.mapSlot, a.landingCells[c]);
        PathCellUpdated(a.landingCells[c]);
    }
    a.landingCells.clear();
    PowerRemoveActor(a);
    if (e.storage != 0)
    {
        EcoPlayer& p = players_[size_t(a.ownerIndex)];
        p.capacity -= e.storage; // StoresPlayerResources.RemovedFromWorld
        if (p.resources > p.capacity)
            p.resources = p.capacity;
    }
    while (!a.dockReservations.empty()) // DockHost.UnreserveAll
    {
        const int client = a.dockReservations[0];
        a.dockReservations.erase(a.dockReservations.begin());
        if (actors_[size_t(client)].reservedHost == index)
            UnreserveHost(actors_[size_t(client)]);
    }
    if (e.harvester)
        UnreserveHost(a);
    if (!ownerChange)
    {
        a.occupied.clear();
        a.occupiedSubCell.clear();
    }
    a.inWorld = false;
    if (a.strike >= 0)
        AirstrikeRemoved(a); // AttackBomber.RemovedFromWorld -> the airstrike's OnRemovedFromWorld
    if (!ownerChange)
    {
        a.current = NULL;
        SweepActivities(a);
    }
}

void SimWorld::DisposeActor(Actor& a)
{
    if (a.disposing)
        return;
    a.disposing = true;
    QueueFrameTask(FT_REMOVE, a.index, 0);
}

// D2kBuilding.AddedToWorld: concrete under the footprint, then the damage for building on rock.
void SimWorld::BuildingAddedToWorld(Actor& a)
{
    const EcoInfo& e = EcoOf(a);
    if (!e.d2k)
        return;
    // D2kBuilding.AddedToWorld: ConcretePrerequisites asked of the owner's tech tree (campaign bots: global-auto-concrete)
    if (e.concretePrerequisites.empty() ? e.concrete : PlayerHasPrerequisites(a.techOwner >= 0 ? a.techOwner : a.ownerIndex, e.concretePrerequisites))
    {
        if (!e.concretePickAny)
        {
            LogLine("simworld: D2kBuilding with a non-PickAny concrete template (not ported)");
            SimAbort();
        }
        // PickAny: every footprint tile gets a (cosmetic) variant of the same terrain type.
        for (size_t k = 0; k < a.buildingTiles.size(); ++k)
        {
            const CPos c = a.buildingTiles[k];
            if (!CanStayInCell(c) || customTerrain_[CellIndex(c)] != 255 ||
                (e.terrainTypes & (uint64_t(1) << terrain_[CellIndex(c)])) == 0)
                continue;
            if (AnyBuildingAt(c, a.index))
                continue;
            SetCustomTerrain(c, e.concreteTiles[0]); // BuildableTerrainLayer.AddTile
            ConcreteAdded(c);
        }
    }

    const CombatInfo& c = CombatOf(a);
    if (c.maxHp < 0)
        return;
    a.d2kTotal = a.d2kSafe = 0;
    for (size_t k = 0; k < a.occupied.size(); ++k)
    {
        a.d2kTotal++;
        if ((e.damageTerrain & (uint64_t(1) << terrain_[CellIndex(a.occupied[k])])) == 0)
            a.d2kSafe++;
    }
    if (a.d2kTotal == 0 || a.d2kTotal == a.d2kSafe)
        return;
    a.d2kThreshold = int((int64_t(e.damageThresholdPercent) * c.maxHp +
                          int64_t(100 - e.damageThresholdPercent) * a.d2kSafe * c.maxHp / a.d2kTotal) / 100);
    if (!e.startOnThreshold)
        return;
    const int delta = a.hp - a.d2kThreshold;
    if (delta > 0)
    {
        // Health.InflictDamage(ignoreModifiers): INotifyDamage -> ScalePowerWithHealth
        a.hp -= delta;
        PowerUpdateActor(a);
        OverlaysDamaged(a, delta);
    }
}

// D2kBuilding.Tick
void SimWorld::BuildingTick(Actor& a)
{
    const EcoInfo& e = EcoOf(a);
    if (a.d2kTotal == a.d2kSafe || a.hp <= a.d2kThreshold || --a.d2kTicks > 0)
        return;
    // health.InflictDamage(self, self, Damage, ignoreModifiers: true): INotifyDamage (ScalePowerWithHealth,
    // WithDamageOverlay) and the kill when the damage takes the last hit points (only a building whose
    // MaxHP is below twice the Damage gets there: the threshold is at least half of MaxHP)
    InflictDamage(a, a.index, e.damage, 0, true);
    a.d2kTicks = e.damageInterval;
}

// GrantConditionOnTerrain.Tick enabling KillsSelf, then KillsSelf.Tick (their trait order).
void SimWorld::KillsSelfTick(Actor& a)
{
    const EcoInfo& e = EcoOf(a);
    if (e.ksTerrainCondition && CanStayInCell(a.cell))
    {
        const bool wanted = (e.ksTerrain & (uint64_t(1) << terrain_[CellIndex(a.cell)])) != 0;
        if (wanted && !a.ksEnabled && a.ksLifetime == 0 && a.inWorld)
            QueueFrameTask(FT_KILL_SELF, a.index, 0); // KillsSelf.TraitEnabled
        a.ksEnabled = wanted;
    }
    if (!a.ksEnabled)
        return;
    if (!a.inWorld || a.isDead || !CanStayInCell(a.cell))
        return;
    if (a.ksLifetime-- <= 0)
        QueueFrameTask(FT_KILL_SELF, a.index, 0);
}

// SpiceBloom.Tick (GrowthTerrainTypes is empty in d2k).
void SimWorld::BloomTick(Actor& a)
{
    if (!CanStayInCell(a.cell))
        return;
    a.bloomTicks++;
    if (a.bloomTicks >= a.bloomGrowTicks)
    {
        BloomKill(a); // self.Kill(self) (creeps.cpp)
    }
}

// ------------------------------------------------------------------ terrain and resources

// Map.CustomTerrain[cell] = index, and Locomotor.UpdateCellCost for every locomotor.
void SimWorld::SetCustomTerrain(CPos cell, int index)
{
    const size_t c = CellIndex(cell);
    customTerrain_[c] = uint8_t(index);
    terrain_[c] = uint8_t(index != 255 ? index : baseTerrain_[c]);
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        Locomotor& loco = locomotors_[l];
        const LocoTerrain& lt = locoTerrain_[l][terrain_[c]];
        const int16_t oldCost = loco.cost[c];
        loco.cost[c] = lt.cost;
        loco.speed[c] = uint16_t(lt.speed);
        if (oldCost != lt.cost) // Locomotor.UpdateCellCost -> CellCostChanged
        {
            if (loco.hpfNone)
                loco.hpfNone->RequireCostRefreshInCell(cell, oldCost, lt.cost);
            if (loco.hpfImmovable)
                loco.hpfImmovable->RequireCostRefreshInCell(cell, oldCost, lt.cost);
        }
    }
}

bool SimWorld::CanHarvestCell(CPos cell) const
{
    return InMap(cell) && resources_[CellIndex(cell)] != 0;
}

// ResourceLayer.RemoveResource(type, cell, 1): the amount removed.
int SimWorld::RemoveResource(CPos cell)
{
    if (!InMap(cell))
        return 0;
    const size_t c = CellIndex(cell);
    if (resources_[c] == 0)
        return 0;
    resources_[c]--;
    if (resources_[c] == 0)
    {
        SetCustomTerrain(cell, 255);
        HarvesterCellChanged(int(c), false); // ResourceLayer.CellChanged (type null)
    }
    return 1;
}

// ------------------------------------------------------------------ trace

void SimWorld::WriteEconomyTrace(FILE* f) const
{
    for (size_t p = 0; p < players_.size(); ++p)
    {
        const EcoPlayer& pl = players_[p];
        fprintf(f, "P %s %d %d %d %d %d\n", playerNames_[p].c_str(), pl.cash, pl.resources, pl.capacity,
                pl.hasPower ? pl.powerProvided : -1, pl.hasPower ? pl.powerDrained : -1);
        for (size_t q = 0; q < pl.queues.size(); ++q)
            for (size_t i = 0; i < pl.queues[q].queue.size(); ++i)
            {
                const ProductionItem& it = pl.queues[q].queue[i];
                fprintf(f, "Q %s %s %s %d %d %d %d %d\n", playerNames_[p].c_str(), pl.queues[q].type.c_str(),
                        templateNames_[size_t(it.tmpl)].c_str(), it.totalTime, it.remainingTime, it.totalCost,
                        it.remainingCost, it.done ? 1 : 0);
            }
    }
    if (!tracedResourcesValid_)
    {
        tracedResources_.assign(resources_.size(), 0);
        tracedResourcesValid_ = true;
    }
    for (int y = 0; y < mapH_; ++y)
        for (int x = 0; x < mapW_; ++x)
        {
            const size_t c = size_t(y) * mapW_ + x;
            if (tracedResources_[c] == resources_[c])
                continue;
            tracedResources_[c] = resources_[c];
            if (resources_[c] != 0)
                fprintf(f, "R %d %d %s %d\n", x, y, resourceName_.c_str(), resources_[c]);
            else
                fprintf(f, "R %d %d - 0\n", x, y);
        }
}

} // namespace openra_port
