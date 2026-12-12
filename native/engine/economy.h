// engine/economy.h -- plan P6 data: what PackBuilder's "economy" entry (ECO1, D2kEconomy.cs)
// describes per player, per actor and per creatable actor type ("template"), plus the runtime state
// of OpenRA's PlayerResources, PowerManager and ClassicProductionQueue. The behaviour lives in
// economy.cpp (SimWorld members), aircraft.cpp and harvest.cpp.
#ifndef OPENRA_NATIVE_ENGINE_ECONOMY_H
#define OPENRA_NATIVE_ENGINE_ECONOMY_H

#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

#include "wmath.h"

namespace openra_port {

// Exit (Buildings/Exit.cs) of a production building.
struct EcoExit
{
    CVec exitCell;
    WVec spawnOffset;
    int facing;                         // -1: none (faces from the spawn point to the exit cell)
    int exitDelay, priority;
    std::vector<std::string> types;     // ProductionTypes (empty: all)
};

// The ECO1 actor record (D2kEconomy.WriteActor), for a map actor or a template.
struct EcoInfo
{
    std::vector<std::string> provides;  // ITechTreePrerequisite.ProvidesPrerequisites
    std::vector<std::string> produces;  // Production.Produces (enabled traits)
    std::vector<int> bulkLocomotors;    // ECO8: locomotors of the BulkProductionQueue items (the starport; bot rally points)
    // ECO10: the support powers a player charges (NukePower, ProduceActorPower)
    struct SupportPowerDef
    {
        std::string orderName, type;     // OrderName; ProduceActorPower.Type
        int kind, chargeInterval;        // 0 NukePower, 1 ProduceActorPower
        bool startCharged, pausable;     // StartFullyCharged; PauseOnCondition "disabled" (low power)
        std::vector<std::string> prerequisites;
        std::vector<int> actors;         // ProduceActorPower.Actors (templates)
    };
    std::vector<SupportPowerDef> powers;
    bool airdrop;                       // ECO9: ProductionBulkAirdrop (the starport): its delivery transport, LandOffset
    int airdropTransport;
    WVec landOffset;
    int power;                          // Power.Amount (sum)
    bool scalePower;                    // ScalePowerWithHealth
    bool lowPowerDisables;              // gaps-sim: "disabled" includes low power (false: atreides-02b's outpostnopower, powerdown only)
    bool powerDownable;                 // ToggleConditionOnOrder "PowerDown" + its PowerMultiplier (simgaps)
    int storage;                        // StoresPlayerResources.Capacity

    // Building / D2kBuilding
    bool isBuilding;
    CPos topLeft;                       // templates: (0,0)
    WVec centerOffset;                  // BuildingInfo.CenterOffset
    CVec dimensions;                    // BuildingInfo.Dimensions
    std::vector<CVec> tiles;            // BuildingInfo.Tiles order
    std::vector<char> tileTypes;
    std::vector<CVec> occupied;         // OccupiedTiles order
    bool allowInvalidPlacement;
    uint64_t terrainTypes;              // bit = terrain index
    bool requiresArea;
    int adjacent;
    std::vector<std::string> areaRequires, areaGives;
    bool d2k;
    int damage, damageInterval;
    uint64_t damageTerrain;
    int damageThresholdPercent;
    bool startOnThreshold;
    bool concrete;                      // lays the concrete template on AddedToWorld (the record owner's answer)
    std::vector<std::string> concretePrerequisites; // D2kBuilding.ConcretePrerequisites (ECO4): asked for the owner
    bool concretePickAny;
    int concreteW, concreteH;
    std::vector<int> concreteTiles;     // terrain index per template tile
    int totalTiles, safeTiles, damageThreshold, damageTicks; // map actors: D2kBuilding state at tick 0

    // KillsSelf (+ SpawnActorOnDeath when it fires)
    bool killsSelf, ksEnabled, ksRemoveInstead;
    int ksLifetime;
    bool ksTerrainCondition;            // enabled by a GrantConditionOnTerrain
    uint64_t ksTerrain;
    bool spawnOnDeath;
    int spawnTemplate, spawnProbability;

    // Refinery + DockHost + FreeActorWithDelivery
    bool refinery;
    WVec dockOffset;
    int dockAngle, dockWait, dockMaxQueue;
    bool freeActor;
    int faActor, faCarrier;
    CVec deliveryOffset;
    int deliveryRange;
    CVec spawnLocation;

    // Harvester (+ StoresResources, DockClientManager, WithDockingAnimation, Carryable)
    bool harvester;
    int harvCapacity, baleLoadDelay, baleUnloadDelay, baleUnloadAmount, harvestFacings, fullyLoadedSpeed;
    int searchFromProcRadius, searchFromHarvesterRadius, waitDuration, directionPenalty;
    CVec unblockCell;
    int searchForDockDelay;
    int dockSeqLength, dockSeqTick;
    WVec carryableOffset;

    // Mobile (templates)
    int locomotor, speed, turnSpeed, initialFacing;

    // Aircraft + Carryall
    bool aircraft;
    int cruiseAltitude, airSpeed, airTurnSpeed, turnDeadzone, maximumPitch;
    int altitudeVelocity, landAltitude, landRange, minAirborneAltitude;
    bool vtol, canSlide;
    uint64_t landableTerrain;
    int beforeUnloadDelay;
    WVec carryallOffset;
    uint32_t airTargetTypes;            // combat name mask
    // ECO6: Aircraft.CanHover / IdleBehavior (0 None .. 4 LeaveMapAtClosestEdge) / TakeOffOnCreation; the carrier
    // (0 none: a Cargo transport, 1 Carryall, 2 AutoCarryall), Carryall.BeforeLoadDelay, DropRange
    bool canHover, takeOffOnCreation;
    int idleBehavior, carrierKind, beforeLoadDelay, dropRange;
    // ECO6: AutoCarryable (its CarriedCondition / LockedCondition "notmobile" pause Mobile), MinDistance
    bool autoCarryable;
    int autoCarryMinDistance;

    // SpiceBloom
    bool bloom;
    int bloomLifetimeMin, bloomLifetimeMax;
    int bloomGrowTicks0, bloomTicks0; // ECO5: a map bloom's state at tick 0

    // Production's exits, RallyPoint (Path offsets from the location), PrimaryBuilding (ECO2)
    std::vector<EcoExit> exits;
    bool rallyPoint;
    std::vector<CVec> rallyPath;
    bool primaryBuilding;
    std::vector<std::string> primaryQueues;

    // Cargo
    bool cargo;
    int beforeUnload, afterUnload, betweenUnload, passengerFacing;
    bool ejectOnDeath;
    bool noSpace;          // no IOccupySpace (upgrade.*): in the world, not in the ActorMap or the trace

    // Transforms (ECO4; the script's actor.Deploy) and a WithMakeAnimation whose condition pauses Mobile
    bool hasTransform;
    int transformTmpl, transformFacing; // template 255: not exported
    CVec transformOffset;
    bool makePause;
    bool makeBuilding;          // ECO7: a building's WithMakeAnimation (build-incomplete while it plays)
    bool sellable, skipMakeOnSell, sellUnsupported; // ECO7: Sellable (sellUnsupported: an INotifySold not modelled)
    int refundPercent, sellRefundValue;
    bool sellSpawns;            // ECO7: SpawnActorsOnSell (template 255: not exported)
    int sellSpawnValuePercent, sellSpawnMinHpPercent, sellSpawnCost;
    std::vector<std::pair<int, int> > sellGuaranteed, sellTypes; // (template, cost)
    bool repairsUnits;          // ECO7: RepairsUnits (the repair pad)
    int ruValuePercentage, ruHpPerStep, ruInterval;
    bool unitRepairable;           // ECO7: Repairable (Resupply at one of repairActors)
    std::vector<std::string> repairActors;
    int repairableHpPerStep, unitCost;
    int makeLength, makeTick;
    // ECO5: LineBuild (Range 0: none) and its NodeTypes; LineBuildNode Types; WithWallSpriteBody "wall"
    int lineBuildRange;
    std::vector<std::string> lineBuildNodeTypes, lineNodeTypes;
    bool wallConnector;

    // RepairableBuilding
    bool repairable;
    int repairPercent, repairInterval, repairStep, sellValue;
    std::vector<int> repairBonuses;
};

struct EcoQueueItemInfo
{
    int tmpl;
    int cost, time, buildLimit;
    std::vector<std::string> prerequisites;
};

// ProductionQueue.ProductionItem
struct ProductionItem
{
    int tmpl;
    int totalTime, remainingTime, totalCost, remainingCost, resourcesPaid;
    int slowdown;
    bool paused, done, started;
};

// One ClassicProductionQueue of a player (Player/ClassicProductionQueue.cs).
struct EcoQueue
{
    std::string type;
    bool enabled;
    int lowPowerModifier;
    bool speedUp;
    std::vector<int> speedReduction;
    int itemLimit, queueLimit;
    std::vector<EcoQueueItemInfo> items;
    std::vector<ProductionItem> queue;
    // ECO9: a BulkProductionQueue (the starport): its settings and the delivery state (ActorsReadyForDelivery:
    // template, resources paid, cash paid; DeliveryDelay; deliveryProcessStarted)
    bool bulk, payUpFront, refundUndelivered;
    int maxCapacity, deliveryDelay;
    struct Ready { int tmpl, resources, cash; };
    std::vector<Ready> ready;
    bool deliveryStarted;
    int deliveryLeft;
};

struct EcoPlayer
{
    // The player actor's owner (Actor.Owner of Player.PlayerActor): the player itself until a script hands the player
    // actor over (GetActors lists it; "unit.Owner = p"): its production queues then work for the new owner.
    int actorOwner;
    // PlayerResources
    int cash, resources, capacity;
    // DeveloperMode (devmode.cpp): the toggles of the player actor's DeveloperMode trait. Enabled is always true here (the
    // single-player host: NonBotPlayers.Count() == 1, the campaign rules' CheckboxEnabled).
    bool devFastCharge, devAllTech, devFastBuild, devDisableShroud, devUnlimitedPower, devBuildAnywhere, devEnableAll;
    bool devWasHack; // PowerManager.wasHackEnabled
    int experience;  // PlayerExperience.Experience (gaps-sim: GivesExperience kills, DevPlayerExperience; capture / repair / resupply
                     // experience is score only and not simulated)
    bool experienceTraced; // a DevPlayerExperience order was given: the trace has a "Y" line for the player (the harness does the same)
    // PowerManager
    bool hasPower;
    int powerProvided, powerDrained;
    bool wasLowPower;
    std::vector<std::string> prerequisites; // provided by the player actor itself
    std::vector<EcoQueue> queues;           // the ClassicProductionQueues and the BulkProductionQueue, in trait order
    // SupportPowerManager.Powers (keyed by OrderName, AllowMultiple is never set): SupportPowerInstance
    struct PowerInstance
    {
        std::string key;
        int eco, power;                      // the defining actor type (ecoInfo_) and its powers[] index
        int remainingSub;                    // remainingSubTicks (RemainingTicks = / 100)
        bool active, prereqsAvailable, watcherHas, instancesEnabled;
        std::vector<int> instances;          // the actors (SupportPower traits) of the key
    };
    std::vector<PowerInstance> powers;
};

} // namespace openra_port

#endif
