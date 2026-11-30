// engine/economy.h -- plan P6 data: what PackBuilder's "economy" entry (ECO1, D2kEconomy.cs)
// describes per player, per actor and per creatable actor type ("template"), plus the runtime state
// of OpenRA's PlayerResources, PowerManager and ClassicProductionQueue. The behaviour lives in
// economy.cpp (SimWorld members), aircraft.cpp and harvest.cpp.
#ifndef OPENRA_NATIVE_ENGINE_ECONOMY_H
#define OPENRA_NATIVE_ENGINE_ECONOMY_H

#include <stdint.h>
#include <string>
#include <vector>

#include "wmath.h"

namespace openra_port {

// The ECO1 actor record (D2kEconomy.WriteActor), for a map actor or a template.
struct EcoInfo
{
    std::vector<std::string> provides;  // ITechTreePrerequisite.ProvidesPrerequisites
    std::vector<std::string> produces;  // Production.Produces (enabled traits)
    int power;                          // Power.Amount (sum)
    bool scalePower;                    // ScalePowerWithHealth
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
    bool concrete;                      // lays the concrete template on AddedToWorld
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

    // SpiceBloom
    bool bloom;
    int bloomLifetimeMin, bloomLifetimeMax;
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

struct EcoPlayer
{
    // PlayerResources
    int cash, resources, capacity;
    // PowerManager
    bool hasPower;
    int powerProvided, powerDrained;
    bool wasLowPower;
    std::vector<std::string> prerequisites; // provided by the player actor itself
    // ClassicProductionQueue@Building
    bool hasQueue;
    bool queueEnabled;
    int lowPowerModifier;
    bool speedUp;
    std::vector<int> speedReduction;
    int itemLimit, queueLimit, infiniteBuildLimit;
    std::vector<EcoQueueItemInfo> items;
    std::vector<ProductionItem> queue;
};

} // namespace openra_port

#endif
