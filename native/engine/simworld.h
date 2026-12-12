// engine/simworld.h -- the mission's simulation: OpenRA's world at tick 0 (PackBuilder "world",
// "pathing" and "combat" entries, exported from the real OpenRA world) plus the ported traits and
// activities, ticked as OpenRA's World.Tick does (actors in ActorID order: activities and idle
// notifications; then every ITick trait, actor by actor; then effects; then frame-end tasks).
//
// Ported traits (only the parts the 01a parity run exercises; each function cites its C# file):
//   Mobile (sub-cells, influence, movement types, speed), Health, AutoTarget, AttackFrontal /
//   AttackBase, Armament, InstantHit, SpreadDamage, TakeCover, TerrainModifiesDamage,
//   WithInfantryBody + its Animation (both draw from World.SharedRandom); Shroud (fog),
//   RevealsShroud, HiddenUnderFog, FrozenUnderFog + FrozenActorLayer (engine/shroud.cpp, "shroud"
//   entry). Plan P9 (engine/creeps.cpp, "creeps" entry): the spice bloom's burst, Bullet,
//   CreateResource, ActorSpawnManager, Sandworm (Wanders, AttractsWorms, AttackSwallow, SwallowActor),
//   HarvesterInsurance, RevealOnFire, WithDamageOverlay, FireProjectilesOnDeath, FireWarheadsOnDeath.
//
// Atreides 02a / 02b (engine/production.cpp, engine/spatial.cpp, "economy" ECO2, "script" SCR3, "shroud"
// v4): every ClassicProductionQueue of every player, Production / Exit / RallyPoint / PrimaryBuilding,
// LeaveProductionActivity, RepairableBuilding, Cargo + UnloadCargo (the script's carryall waves), the
// ActorMap / FrozenActorLayer bin order of every spatial query, the outpost's low-power reveal.
// For the UI (all read-only between Tick() calls; orders are resolved before Tick() like OpenRA's):
//   * queues: QueueCount / QueueType / QueueEnabled / QueueItemCountAt / QueueItemAt / BuildableItemsAt
//     per player (Building, Infantry, Vehicle, ...); StartProduction(player, type, n) starts an item in
//     the queue that builds it; the Building-queue calls below are kept for the sidebar.
//   * production buildings: IsPrimaryBuilding / SetPrimaryBuilding ("PrimaryProducer"), RallyPath /
//     SetRallyPoint ("SetRallyPoint"), RepairBuilding / RepairActive (the repair order); units ordered
//     with IssueMoveAt / IssueAttackAt / IssueAttackMoveAt ("AttackMove").
//   * crates are ordinary actors (type "crate", owner Neutral, HiddenUnderFog); transports: an actor's
//     `passengers` (Cargo, loading order) and a passenger's `transport` (-1 when none; out of the world
//     while carried).
//   * the mission script's camera requests: Script()->CameraRequests() (a counter, 0: none yet) and
//     Script()->CameraPosition() (Camera.Position = ..., a WPos): centre the view when the counter changes.
//
// Atreides 03a / 03b ("world" WLD2, "economy" ECO3): a map refinery's FreeActorWithDelivery (the carrier
// and cargo are pack records, not in the world at load), the Upgrade queue's actors, actor.Produce,
// player.HasPrerequisites, Trigger.OnBuildingPlaced, armaments firing Bullets (troopers, quads),
// StoresPlayerResources.Killed, AffectsShroud's first-tick update. For the UI:
//   * upgrades (type "upgrade.barracks", "upgrade.light", ...) are actors in the world WITHOUT a position:
//     HasPosition(a) is false for them -- never draw, select or target them (OpenRA keeps them out of the
//     ActorMap; the trace omits them). Their queue is the player's "Upgrade" queue (QueueType); an upgrade
//     is a prerequisite of its units (quad, trooper) once built.
//
// Atreides 03a / 03b above easy ("economy" ECO4, "bot" BOT2; engine/bot.cpp): the campaign bot (ModularBot,
// the always-ticking ResourceMapBotModule, the BaseBuilderBotModule the script enables with
// player.GrantCondition), 03b's HarvesterDebris.Deploy (Transforms -> sandworm.script, whose WithMakeAnimation
// pauses its Mobile while the mouth plays), the effect pass in World.Add order. For the UI:
//   * difficulty: SetLobbyOption("difficulty", "easy" | "normal" | "hard") after Load, before StartScript (the
//     pack holds the map's default); Script()->... reads it through Map.LobbyOption as OpenRA does.
//   * the bot's orders run inside Tick() (StartProduction / PlaceBuilding / CancelProduction / SetRallyPoint on
//     the bot player's actors): nothing to do for the UI; bot-placed d2k buildings get concrete (HasConcrete).
//   * a sandworm.script is an ordinary sandworm actor (type "sandworm.script"; BloomStage / WormAttacking as
//     for "sandworm"); while `mobilePaused` it shows its make animation ("mouth", body frame Actor::body.frame).
//
// Atreides 04 ("combat" CMB6, "economy" ECO5, "units" UNT2; engine/turret.cpp): AttackTurreted / AttackFollow +
// Turreted (combat tanks, gun turrets), several armaments per actor (the fremen), Armament recoil, walls
// (BlocksProjectiles stops blockable Bullets; LineBuild placement), map spice blooms (also killed by damage),
// SpawnActorOnDeath offsets (frigate debris), actor.Guard (AttackMove + Follow), ActorMap proximity triggers,
// Actor.Create. Actors created during the trait phase (proximity triggers, LuaScript) tick from the next tick.
// For the UI:
//   * TurretFacing(a): the turret's world yaw as OpenRA draws it (quantized to the turret sprite's facings),
//     -1 without a turret; the turret sprite sits at the body (WithSpriteTurret offset as in the render pack).
//   * WallConnections(a): the wall sprite frame (bit 1 a wall/turret above, 2 right, 4 below, 8 left), -1 if the
//     actor is not a wall connector. PlaceBuilding of a wall is the LineBuild order: it places without a check
//     (as OpenRA's ResolveOrder does) -- call CanPlaceBuilding first, as PlaceBuildingOrderGenerator does.
//   * StartProduction of a type the pack left out (repair_pad, mcv: "unexported") aborts the run (SimAbort).
//
// Atreides 05 ("economy" ECO6, "shroud" v5; engine/carryall.cpp): the player carryall ferrying its owner's harvesters
// (AutoCarryall, PickupUnit, Land on the cargo, AttachUnit, DeliverUnit; the cargo's "notmobile" pause), a map
// aircraft's creation (AssociateWithAirfieldActivity), the carryall's airborne / cruising RevealsShroud pair, transit-only
// building cells (the repair pad: passable, nobody can stop there), footprint triggers (Trigger.OnEnteredFootprint),
// the frigate (a non-sliding, hovering Cargo transport). For the UI:
//   * CargoOf(carrier): the actor a carryall carries (out of the world; draw it under the carryall), -1 none;
//     CarrierOf(a): the carryall carrying `a`, -1 none. Carryalls are ordinary aircraft actors (type "carryall").
//   * not ported (no order exists for them; the game must not offer them): starport purchases (BulkProductionQueue /
//     ProductionStarport: the Smugglers' starport is exported without production), player-built carryalls
//     (high_tech_factory is not exported).
//
// Atreides 05 win and the rest of 05 ("units" UNT3, "economy" ECO7; engine/capture.cpp): capturing, selling, the repair
// pad, actor.Patrol, a runtime building's make animation. For the UI (orders resolved before Tick(), like the others):
//   * "CaptureActor": IssueCaptureAt(engineer, target); CanCapture(engineer, target) is the order targeter's test (enemy /
//     neutral buildings; the target must have been seen: an engineer ordered onto a never-seen building gives up at once).
//     A capture changes Actor::owner / ownerIndex in place (same index); Actor::generation counts the owner changes.
//   * "Sell": Sell(index) / CanSell(a) (Sellable, not build-incomplete). The building plays its make animation backwards
//     (Actor::buildIncomplete is true meanwhile -- also while a newly placed building plays its make animation: draw the
//     body's "make" frame then), refunds and leaves infantry (SpawnActorsOnSell).
//   * "Repair": IssueRepairAt(unit, repairPad) / CanRepairAt(unit, pad) (Repairable: a damaged vehicle; Resupply).
//
// Atreides 06a / 06b ("combat" CMB7; engine/missile.cpp): the siege tank (AttackFrontal with TargetFrozenActors -- it
// auto-targets frozen actors without moving -- and a Turreted that never turns), the Missile projectile (missile tank,
// the rocket turret's TowerMissile, DebrisMissile), the RevealMap crate, the rocket turret paused at low power, runtime
// gun turrets (paused while their make animation plays), the mcv's deploy, several carryalls of one player. For the UI:
//   * "DeployTransform": DeployTransform(mcv, false) / CanDeployTransform(mcv) (the deploy / deploy-blocked cursor). A
//     blocked non-queued deploy would issue ClearBlockersOrders in OpenRA: not ported (SimAbort) -- only send the order
//     when CanDeployTransform is true. The construction yard replaces the mcv at the frame end (a new actor).
//   * ForceFireIgnoresActors(a) (siege tank): OpenRA's AttackOrderTargeter refuses a force-fire on an actor (the
//     order becomes a ground attack): the UI sends IssueAttackGround on the actor's cell for such an actor.
//   * AttackPaused(a): the turret's attack is paused (low power or its make animation): draw it idle.
//   * the PowerDown order, SetUnitStance and force-fire on terrain are ported (engine/simgaps.cpp); not ported: aircraft
//     production (ProductionFromMapEdge: carryalls are unexported, StartProduction of one aborts).
//
// Parity reference: native/tests/world/csharp (OpenRA.WorldHarness) -- same order file, same trace
// format; native/tests/world/compare_world.py reports the first divergence.
#ifndef OPENRA_NATIVE_ENGINE_SIMWORLD_H
#define OPENRA_NATIVE_ENGINE_SIMWORLD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <utility>
#include <vector>

#include "activity.h"
#include "actormap.h"
#include "economy.h"
#include "hpf.h"
#include "moveact.h"
#include "pack.h"
#include "random.h"
#include "skirmish.h"
#include "wmath.h"

namespace openra_port {

class MissionScript;

// Util.ApplyPercentageModifiers (exact: 64-bit intermediate, truncation toward zero; simworld.cpp).
int ApplyPercentageModifiers(int number, const int* percentages, int count);

// OpenRA.Game/Graphics/Animation.cs, reduced to what decides when PlayThen callbacks run.
struct SimAnimation
{
    bool hasTickFunc;
    bool then;          // PlayThen (else PlayRepeating)
    int callback;       // what `after` does (SimWorld::ANIM_*)
    int frame, length, tick;
    int timeUntilNextFrame;
};

struct SimActor
{
    // --- read by the game UI (keep) ---
    uint32_t id;
    std::string type, owner, name;
    int ownerIndex;
    WPos pos;          // CenterPosition
    int facing;        // -1: no IFacing
    CPos cell;         // Location (Mobile: ToCell)
    int subCell;
    int mobileType;    // -1: not mobile
    uint32_t mapSlot;  // ActorMap id
    std::vector<CPos> occupied;
    std::vector<int> occupiedSubCell;
    MoveWorldCtx* ctx;
    bool inWorld;      // false once killed and removed (the slot stays: UI indices are stable)

    int index;         // position in SimWorld::Actors()
    int info;          // index into the per-actor combat info

    // Mobile
    CPos fromCell, toCell;
    int fromSub, toSub;
    WPos oldPos;
    int oldFacing;
    int movementTypes; // MovementType bits (1 horizontal, 2 vertical, 4 turn)
    bool turnToMove;
    int moveResult;
    bool isBlocking;

    // Health
    int hp;
    bool isDead;
    uint8_t inWorldHist; // bit j: IsInWorld at the start of the tick before j ticks ago (order targets resolve at issue time)
    uint32_t deathTypes;   // damage types of the killing blow (presentation: WithDeathAnimation)
    bool disposing;

    // AutoTarget
    int stance;
    int nextScanTime;

    // Armament, one per armament of the combat record in trait order (Armament@PRIMARY, @SECONDARY)
    // Armament.delayedActions (Info.FireDelay > 0): the projectile of a shot is created `ticks` Armament.Ticks later from the state of the shot
    struct DelayedFire { int ticks; SimTarget t; WPos source, passive; };
    struct ArmState { int fireDelay, burst, ticksSinceLastShot, currentBarrel, recoil; std::vector<DelayedFire> delayed; };
    std::vector<ArmState> arms;

    // Turreted (Atreides 04): LocalOrientation yaw (-1: no turret), desiredDirection, realign state
    int turretLocal;
    WVec turretDesired;
    int realignTick;
    bool realignDesired;
    // AttackFollow (AttackTurreted): RequestedTarget / OpportunityTarget and their flags
    SimTarget requestedTarget, opportunityTarget;
    bool requestedForce, opportunityForce, opportunityPersistent;
    Activity* requestedPreset; // requestedTargetPresetForActivity (kept alive by SweepActivities)

    // AttackBase
    bool isAiming, wasAiming;

    // TakeCover
    int remainingDuration;
    bool isProne;

    // WithInfantryBody
    int wibState;
    int idleDelay;
    int idleSequence;
    bool wibDirty, wasModifying;
    SimAnimation anim;

    // Activities
    Activity* current;
    std::vector<Activity*> activities;

    // ---- plan P6 (economy.cpp, aircraft.cpp, harvest.cpp) ----
    int eco;                  // index into the economy infos (map actors, then templates)
    int tmpl;                 // template index (-1: a map actor)
    std::vector<CPos> buildingTiles; // BuildingInfluence cells (BuildingInfo.Tiles)
    bool powerTracked;        // in PowerManager.powerDrain
    int powerAmount;
    bool powerDown;           // ToggleConditionOnOrder "PowerDown": the "powerdown" condition (simgaps)
    int d2kTotal, d2kSafe, d2kThreshold, d2kTicks; // D2kBuilding
    bool ksEnabled;           // KillsSelf
    int ksLifetime;
    // Aircraft / Carryall
    bool airborne, cruising;
    int cargo;                // Carryall.Carryable (actor index, -1)
    bool carrying;            // CarryallState.Carrying
    std::vector<CPos> landingCells;
    int carrier;              // Carryable.Carrier (actor index, -1)
    // Atreides 05 (engine/carryall.cpp): AutoCarryable / Carryable state and the "notmobile" condition
    int carryState;           // Carryable.state: 0 Free, 1 Reserved, 2 Locked
    bool carryAttached;       // Carryable.attached
    bool autoReserved;        // AutoCarryable.autoReserved
    bool hasCarryDest;        // AutoCarryable.Destination != null
    CPos carryDest;
    int notMobile;            // "notmobile" tokens (CarriedCondition + LockedCondition): Mobile is paused
    // the deviator (TemporaryOwnerManager; ExternalCondition "unit-captured"): -1 = none / the current owner
    int tempOriginal = -1, tempChanging = -1, tempRemaining = -1; // (map actors too: not set by InitEcoFields)
    std::vector<int> capturedExpiries; // its timed tokens' Expires (ascending)
    int capturedPermanent = 0;
    int cloakRemaining = 0;   // Cloak.remainingTime (InitialDelay at creation)
    int strike = -1;          // the airstrike (airstrikes_) an AttackBomber flies for
    int bulkPlayer = -1, bulkQueue = -1; // a starport transport's order (DeliverBulkOrder still queued: OnActorDispose)
    // Demolishable: the pending demolitions (DemolishAction: saboteur, Delay, DamageTypes); each holds a
    // "being-demolished" token (the death traits' truth tables, Sellable, the devastator's Mobile pause)
    struct Demolition { int saboteur, delay; uint32_t damageTypes; };
    std::vector<Demolition> demolitions;
    bool demolishPausesMobile = false;
    WPos bomberTarget;        // AttackBomber.target (SetTarget)
    bool inAttackRange = false; // AttackBomber.inAttackRange
    // Harvester / DockClientManager / the body animation (WithSpriteBody.DefaultAnimation)
    int harvContents;
    int unloadTicks;
    int reservedHost, lastReservedHost; // actor indices (-1)
    SimAnimation body;
    Activity* bodyAfter;      // the GenericDockSequence waiting on the body animation
    int bodyAfterKind;
    // DockHost
    std::vector<int> dockReservations;
    int dockedClient;
    // SpiceBloom
    int bloomTicks, bloomGrowTicks;

    // ---- plan P9 (creeps.cpp): Wanders + Sandworm
    int wanderCountdown, ticksIdle, effectiveMoveRadius;
    int wormCountdown;          // Sandworm.targetCountdown
    bool wormAttacking;         // Sandworm.IsAttacking (also: the "attacking" condition's body overlay)
    bool wormMovingToTarget;    // Sandworm.IsMovingTowardTarget
    bool wormDisposed;          // Sandworm.disposed (ActorSpawnManager count released)
    // WithDamageOverlay state, one per overlay of the combat record
    struct OverlayState
    {
        int delay, loopCount, animState;
        bool playing;
        bool hasFunc;            // the overlay Animation's tickFunc (PlayThen pending)
        int callback;            // 0 none, 1 PlayAnimation(animState), 2 stop playing
        int seq, frame, timeUntilNextFrame;
    };
    std::vector<OverlayState> overlays;

    // ---- the rest of a mission (units.cpp): GainsExperience, ChangesHealth (one per trait)
    int experience, level;
    int attackMoveTokens;   // AttackMoveActivity's AttackMoveCondition (ignore-creeps for bot owners)
    std::vector<int> healTicks, healDamageTicks;

    // ---- production (production.cpp): RallyPoint.Path (cells), PrimaryBuilding.IsPrimary
    std::vector<CPos> rallyPath;
    bool isPrimary;
    bool preventDock;  // DockHost.preventDock (INotifySold.Selling): no new dock reservations while the sale plays
    // RepairableBuilding: Repairers (player indices), remainingTicks, RepairActive
    std::vector<int> repairers;
    int repairTicks;
    bool repairActive;
    // Cargo (transports: passenger actor indices, loading order) / Passenger.Transport (-1: none)
    std::vector<int> passengers;
    int transport;
    bool cargoInitialised;
    bool crateCollected; // Crate.collected
    int crateTicks;      // Crate.ticks (Duration)
    bool mobilePaused;   // Mobile.IsTraitPaused (PauseOnCondition granted by WithMakeAnimation: sandworm.script)
    // ---- capturing (engine/capture.cpp)
    int generation;      // Actor.Generation: ChangeOwnerSync increments it (targets taken before become invalid)
    int techOwner;       // D2kBuilding's techTree: the owner when created (-1: still the owner)
    int captureTarget;   // CaptureManager.currentTarget (actor index, -1)
    int captureDelay;    // CaptureManager.currentTargetDelay
    std::vector<int> captors; // CaptureManager.currentCaptors (HashSet: insertion order)
    bool beingCaptured;  // CaptureManager.BeingCaptured (until the frame end of a capture)
    bool buildIncomplete; // WithMakeAnimation's build-incomplete (a runtime building's make animation, a sale's reverse)
    int randomCondition = -1; // package B: GrantRandomCondition.Created's pick for a husk (write only; decoration1..3)
};

// One production queue item as the UI shows it (ProductionQueue.ProductionItem).
struct SimQueueItem
{
    const char* type;
    int totalTime, remainingTime, totalCost, remainingCost;
    bool done, paused;
};

class SimWorld
{
public:
    typedef SimActor Actor;

    SimWorld();
    ~SimWorld();

    bool Load(const PackFile& pack, char* err, size_t errLen);

    // The tick an order given at `issued` takes effect: OpenRA's EchoConnection projects orders one
    // net frame forward and frames come every NetFrameInterval (3) ticks (Session.cs, OrderManager.cs;
    // measured with OpenRA.WorldHarness for 0..13: 0 -> 3, 1..3 -> 6, 4..6 -> 9, ..., 13 -> 18).
    static long OrderTick(long issued) { return (issued + 2) / 3 * 3 + 3; }

    // A "Move" order for the map actor `mapName` to `cell` (OpenRA's Mobile.ResolveOrder).
    bool IssueMove(const char* mapName, CPos cell);

    // ---- plan P6: players, production and base building (economy.cpp) ----
    // Orders are resolved like OpenRA resolves them before World.Tick: call them before Tick().
    int PlayerCash(int player) const;                           // PlayerResources.Cash
    int PlayerResources(int player) const;                      // PlayerResources.Resources
    int PlayerResourceCapacity(int player) const;               // PlayerResources.ResourceCapacity
    int PowerProvided(int player) const;                        // PowerManager
    int PowerDrained(int player) const;
    // "StartProduction" (Order.StartProduction on the player actor, queued): ClassicProductionQueue
    // @Building.ResolveOrder. False if the player has no Building queue or `type` is not its item.
    bool StartProduction(int player, const char* type, int count);
    // "PlaceBuilding" as PlaceBuildingOrderGenerator issues it: resolved at the frame end of the next
    // Tick (PlaceBuilding.ResolveOrder); refused there unless an item of `type` is done and the
    // building fits (CanPlaceBuilding below). False only for an unknown type.
    bool PlaceBuilding(int player, const char* type, CPos topLeft);
    // The Building queue: items in queue order (the first one is in production).
    int QueueItemCount(int player) const;
    bool QueueItem(int player, int index, SimQueueItem* out) const;
    // ProductionQueue.BuildableItems() of the Building queue (empty while no construction yard).
    void BuildableItems(int player, std::vector<std::string>* out) const;
    // Every ClassicProductionQueue of a player (trait order: Building, Infantry, Vehicle, Armor,
    // Aircraft, Upgrade): its Type, Enabled (a Production building of that type exists), items in
    // queue order and BuildableItems(). StartProduction above starts `type` in every queue that builds it.
    int QueueCount(int player) const;
    const char* QueueType(int player, int queue) const;
    int QueueIndex(int player, const char* type) const;          // -1 if none
    bool QueueEnabled(int player, int queue) const;
    int QueueItemCountAt(int player, int queue) const;
    bool QueueItemAt(int player, int queue, int index, SimQueueItem* out) const;
    void BuildableItemsAt(int player, int queue, std::vector<std::string>* out) const;
    // Production buildings: PrimaryBuilding.IsPrimary (the UI's "PrimaryProducer" order toggles it with
    // SetPrimaryBuilding) and RallyPoint.Path (SetRallyPoint: the "SetRallyPoint" order, not queued).
    // Resolve them before Tick(), as OpenRA resolves orders. Units leave by Production.Produce's exit.
    bool IsPrimaryBuilding(const Actor& a) const;
    void SetPrimaryBuilding(int index, bool primary);
    bool SetRallyPoint(int index, CPos cell);
    // RepairableBuilding.RepairBuilding(self, player): starts (or, when already repairing, stops) the
    // player's repairs; RepairActive while they pay (the UI's "RepairBuilding" order; the script's
    // StartBuildingRepairs). Health.InflictDamage(self, self, MaxHP, ignoreModifiers) for the script's Kill().
    void RepairBuilding(int index, int player);
    void StartBuildingRepairs(int index, int player);
    bool RepairActive(const Actor& a) const { return a.repairActive; }
    void ScriptKill(int index);
    const std::vector<CPos>& RallyPath(const Actor& a) const { return a.rallyPath; }
    int ItemCost(int player, const char* type) const;           // GetProductionCost, -1: not an item
    // World.CanPlaceBuilding + BuildingInfo.IsCloseEnoughToBase for `type` at `topLeft`.
    bool CanPlaceBuilding(int player, const char* type, CPos topLeft) const;
    // BuildingInfo.Tiles of a building type (offsets from the top-left cell); false if not a building.
    bool BuildingTiles(const char* type, std::vector<CVec>* tiles) const;
    // ResourceLayer contents for the renderer: density at a cell (0 = none, outside the map too)
    // and the resource type's MaxDensity.
    int ResourceDensity(CPos cell) const { return InMap(cell) ? resources_[CellIndex(cell)] : 0; }
    int ResourceMaxDensity() const { return resourceMaxDensity_; }
    // BuildableTerrainLayer: the cell has concrete (a D2kBuilding laid its concrete terrain there).
    bool HasConcrete(CPos cell) const;
    // Target/damage/armor type names: bit i of a mask (e.g. Actor::deathTypes) is name i.
    int CombatNameCount() const { return int(combatNames_.size()); }
    const char* CombatName(int i) const { return combatNames_[size_t(i)].c_str(); }
    // Cosmetic sound events of the last Tick (cleared at the start of the next one; the simulation never
    // reads them back, draws no random number for them): a weapon fired (Armament.FireBarrel: Report, at the
    // shooter's CenterPosition) or impacted (WeaponInfo.Impact: the warheads' ImpactSounds). The game plays them.
    enum { SOUND_FIRED = 0, SOUND_IMPACT = 1 };
    struct SoundEvent
    {
        int kind;
        int weapon; // index of WeaponName
        WPos pos;
        uint32_t effectMask; // gaps-sim: SOUND_IMPACT: bit k = CreateEffectWarhead effects[k] is valid at this impact (ImpactFilterOf)
    };
    const std::vector<SoundEvent>& SoundEvents() const { return soundEvents_; }
    int WeaponCount() const { return int(weapons_.size()); }
    // gaps-sim: CreateEffectWarhead.IsValidImpact for the game's cosmetic impact sounds / explosions. The ordinal-th CreateEffect
    // warhead of the weapon that has ImpactSounds (sounds = true; "wsnd.<weapon>"'s ordinal-th impact set) or an explosion
    // (sounds = false; "fxw.<weapon>"'s ordinal-th explosion): its bit in an event's effectMask, -1 (unknown: counts) without a filter.
    int ImpactFilterOf(int weapon, bool sounds, int ordinal) const;
    const char* WeaponName(int i) const { return weapons_[size_t(i)].name.c_str(); }
    // ---- package B (combat effects; cosmetic: write-only for the simulation, no random draw, no state read back) ----
    // Impacts of the last Tick (WeaponInfo.Impact: the CreateEffect warheads' explosions) with the shooter's owner,
    // and a read-only view of the projectiles in flight (Bullet kind 1, Missile 2, GravityBomb 5).
    struct ImpactFx { int weapon, owner; WPos pos; uint32_t effectMask; }; // effectMask: as SoundEvent's
    const std::vector<ImpactFx>& ImpactEvents() const { return impactFx_; }
    struct ProjectileView
    {
        uint32_t id;           // CreepEffect.seq: stable while the projectile flies
        int kind, weapon, owner;
        int angle, ticks, length; // Bullet: LaunchAngle, flight ticks so far / total
        WPos pos, lastPos, source, target;
    };
    int ProjectileViews(ProjectileView* out, int max) const
    {
        int n = 0;
        for (size_t i = 0; i < creepEffects_.size() && n < max; ++i)
        {
            const CreepEffect& c = creepEffects_[i];
            if (c.removed || (c.kind != 1 && c.kind != 2 && c.kind != 5))
                continue;
            ProjectileView& v = out[n++];
            v.id = c.seq; v.kind = c.kind; v.weapon = c.weapon; v.owner = SourceOwner(c.firedBy);
            v.angle = c.angle; v.ticks = c.ticks; v.length = c.length;
            v.pos = c.pos; v.lastPos = c.lastPos; v.source = c.source; v.target = c.target;
        }
        return n;
    }
    int FxDamageState(const Actor& a) const { return DamageStateOf(a); } // DamageState bit (1 undamaged .. 16 critical, 32 dead)
    // ---- end package B ----
    // An "Attack" (or "ForceAttack") order for the map actor `mapName` on the actor at index
    // `target` (AttackBase.ResolveOrder). False if there is no such map actor.
    bool IssueAttack(const char* mapName, int target, bool forceAttack);
    // The same orders for the actor at `index` (the UI's handle; actors without a map name too).
    bool IssueMoveAt(int index, CPos cell);
    bool IssueAttackAt(int index, int target, bool forceAttack);
    // An "AttackMove" order (AttackMove.ResolveOrder: NearestMoveableCell, then AttackMoveActivity with
    // MoveTo(cell, 8)). False without the AttackMove trait (the mission script's flags: Lua runs only).
    bool IssueAttackMoveAt(int index, CPos cell);
    // Atreides 05 (engine/capture.cpp): the "CaptureActor" order (Captures.ResolveOrder: the engineer enters the target
    // and, consumed, gives it to its owner at that frame's end; Trigger.OnCapture runs then). CanCapture(captor, t) is
    // the order targeter's test (CaptureManager.CanTarget: an engineer can capture enemy / neutral buildings, not
    // husks -- capturing a husk, a refinery, a silo or a runtime-built building aborts: not ported). After a capture
    // the actor keeps its index with Actor::owner / ownerIndex changed; Actor::generation counts the owner changes.
    bool IssueCaptureAt(int index, int target);
    // Sellable.Sell (the "Sell" order, the script's actor.Sell): a building plays its make animation backwards (owner's
    // cash refunded and the building gone a tick after it ends). CanSell: Sellable and not build-incomplete (a building
    // still playing its make animation or already being sold). Selling a refinery / repair pad / starport aborts.
    bool Demolishable(const Actor& a) const { return a.eco >= 0 && (CombatOf(a).demolishFlags & 1) != 0; } // [IDemolishable]
    bool HasDemolition(const Actor& a) const { return CombatOf(a).demolition; }   // [Demolition]
    bool IssueDemolish(int index, int target, bool queued);    // [DemolitionProperties.Demolish] false: no Demolition
    void QueueDemolish(int saboteur, int target) { QueueFrameTask(FT_DEMOLISH, saboteur, target); }
    bool CanSell(const Actor& a) const
    {
        return a.inWorld && !a.isDead && !a.disposing && a.eco >= 0 && EcoOf(a).sellable && !a.buildIncomplete &&
            !((CombatOf(a).demolishFlags & 4) && !a.demolitions.empty()); // Sellable: !being-demolished
    }
    void Sell(int index);
    // Repairable.ResolveOrder "Repair" (Resupply at a repair pad: the unit drives onto the pad, is repaired step by step
    // for its owner's cash, then leaves by the pad's rally point). CanRepairAt: a damaged unit that lists the host type.
    bool CanRepairAt(const Actor& a, const Actor& host) const;
    bool IssueRepairAt(int index, int host);
    // ---- package D (game/controls.cpp): orders of the UI's hotkeys and production palette, and the placement
    // preview's per-cell state. All resolved before Tick(), like the others.
    //  IssueStop: the "Stop" order (Mobile / AttackBase: self.CancelActivity()); IssueGuard: Guard.GuardTarget on a
    //  Guardable actor (AttackMoveActivity following it; not queued); PauseProduction: ProductionQueue.PauseProduction
    //  (the first queued item of that type); PlacementCellType: PlaceBuildingOrderGenerator's footprint cell: 0 valid,
    //  1 invalid (not buildable or too far from the base), 2 valid but "unsafe" (D2kActorPreviewPlaceBuildingPreview:
    //  Rock without concrete while the player lacks global-auto-concrete); PlacementPos: the placed centre.
    bool IssueStop(int index);
    bool IssueScatter(int index);  // Mobile "Scatter": QueueActivity(false, new Nudge(self)) -- a step to an adjacent cell
    bool IssueGuard(int index, int target);
    // ---- simgaps (engine/simgaps.cpp): the PowerDown order, unit stances, force-fire on the ground
    //  IssuePowerDown: ToggleConditionOnOrder "PowerDown" (the pack marks the buildings: CanPowerDown); the "powerdown"
    //  condition zeroes the actor's power (PowerMultiplier) and, with low power, is "disabled" (ActorDisabled: the
    //  outpost's radar / vision, the turret's attack, the palace's support powers, the tint).
    //  IssueSetStance / SetStance: AutoTarget's "SetUnitStance" (0 HoldFire, 1 ReturnFire, 2 Defend, 3 AttackAnything);
    //  a more restrictive stance drops targets no longer valid for auto-targeting (INotifyStanceChanged,
    //  IActivityNotifyStanceChanged). PriorityActive: AutoTargetPriority k of the actor's combat record is enabled
    //  (the stance-attackanything condition and the attack-move condition).
    //  IssueAttackGround: AttackBase "ForceAttack" with Target.FromCell (Ctrl-click on terrain, not queued).
    bool CanPowerDown(const Actor& a) const;
    bool IssuePowerDown(int index);
    bool ActorDisabled(const Actor& a) const;
    bool PoweredDown(const Actor& a) const { return a.powerDown; }
    bool IssueSetStance(int index, int stance);
    bool SetStance(Actor& a, int stance);
    bool HasValidTargetPriority(const Actor& a, int owner, uint32_t targetTypes) const;
    bool PriorityActive(const Actor& a, size_t k) const;
    bool IssueAttackGround(int index, CPos cell);
    bool CanAttackGround(const Actor& a, CPos cell) const; // the targeter: a force-fire cursor on this cell
    // ---- gaps-sim: FrozenActors as order targets (Target.FromFrozenActor; the viewer is the subject's owner, like the UI's local player)
    //  FrozenTargetable: the frozen actor exists, was seen (IsValid) and is shown now (Visible: its cells are fogged; Target.IsValidFor);
    //  FrozenActorAtCell: the actor whose valid, shown frozen actor of `viewer` covers the cell (FrozenUnderFog footprint), -1 none;
    //  CanAttackFrozen / CanCaptureFrozen: the order targeters' tests (AttackOrderTargeter.CanTargetActor, Captures' CanTargetFrozenActor);
    //  IssueAttackFrozen / IssueCaptureFrozen: "Attack" / "ForceAttack" / "CaptureActor" with Target.FromFrozenActor(owner's frozen actor).
    bool FrozenTargetable(int viewer, int actor) const;
    int FrozenActorAtCell(int viewer, CPos cell) const;
    bool CanAttackFrozen(int subject, int actor, bool forceAttack) const;
    bool CanCaptureFrozen(int subject, int actor) const;
    bool IssueAttackFrozen(int subject, int actor, bool forceAttack);
    bool IssueCaptureFrozen(int subject, int actor);
    // ---- end gaps-sim
    void TargetOwnerTypes(const SimTarget& t, int* owner, uint32_t* types) const; // Attack's lastVisibleOwner / TargetTypes
    bool PauseProduction(int player, const char* type, bool paused);
    int PlacementCellType(int player, const char* type, CPos topLeft, CPos cell, bool checkUnsafe) const;
    bool PlacementChecksUnsafe(int player) const; // the player lacks global-auto-concrete (evaluate once per frame)
    bool PlacementPos(const char* type, CPos topLeft, WPos* pos) const;
    // CanSell and selling does not reach an unported path (INotifySold not modelled; a SpawnActorsOnSell type the pack does
    // not have): the UI offers only those, a refused sale would stop the game.
    bool SellSafe(const Actor& a) const;
    void HealActor(Actor& a, int healer, int hp);
    bool TakeCashPublic(int player, int amount) { return TakeCash(player, amount); }
    bool CanCapture(const Actor& captor, const Actor& t) const;
    // Health.MaxHP of an actor (0: no health).
    int MaxHp(const Actor& a) const;
    // Index of the map actor `name` (map.yaml key), -1 if none.
    int FindMapActor(const char* name) const;
    // Index of the actor with ActorID `id` (also actors created during the run), -1 if none.
    int FindActorById(uint32_t id) const;
    // PathFinder.FindPathToTargetCell(actor, [Mobile.ToCell], target, check) as Move calls it
    // (lane bias on). False if `actorId` is not a mobile actor.
    bool FindPath(uint32_t actorId, CPos target, BlockedByActor check, CPos* source, std::vector<CPos>* path);
    void Tick();
    // OpenRA.WorldHarness trace lines for the tick just run ("T <tick> - <SharedRandom draws>": no
    // sync hash yet).
    void WriteTrace(FILE* f, int tick) const;
    // The trace's "S" (per player) and "F" (per frozen actor) lines (engine/shroud.cpp).
    void WriteShroudTrace(FILE* f) const;

    // ---- plan P7: the mission script (script/mission.*). Off unless started: Load() alone gives the
    // world without Lua (the parity runs of plan P4..P6). StartScript, right after Load, runs the
    // pack's "script" entry as OpenRA's LuaScript does at WorldLoaded (scripts, then WorldLoaded());
    // from then on Tick() calls the script's Tick, triggers and delayed actions in OpenRA's order.
    bool StartScript(const PackFile& pack, char* err, size_t errLen);
    // A lobby option's value (ScriptLobbyDropdown, e.g. "difficulty" = "easy" / "normal" / "hard"; the pack holds
    // the map's default): call before StartScript. Map.LobbyOption / LobbyOptionOrDefault return it.
    void SetLobbyOption(const char* id, const char* value) { lobbyOverrides_.push_back(std::make_pair(std::string(id), std::string(value))); }
    std::vector<std::pair<std::string, std::string> > lobbyOverrides_;
    // ---- skirmish (engine/skirmishworld.cpp; PORTING-WARPOS.md §1, engine/skirmish.h): a pack from PackBuilder d2kskirmish holds
    // the simulation entries per lobby player count ("@2", "@3", ...): set pack.SetEntrySuffix("@<setup.slots.size()>") before
    // Load(), then SkirmishStart(pack, setup) right after it. It does what OpenRA's lobby start does: the players' factions and
    // spawn points (the player random), teams, the lobby options, SpawnStartingUnits, MapStartingLocations' exploration, and from
    // then on Tick() runs ConquestVictoryConditions. Phase 1: every slot is driven by orders (a bot slot is a human one).
    bool SkirmishStart(const PackFile& pack, const SkirmishSetup& setup, char* err, size_t errLen);
    bool SkirmishActive() const { return skActive_; }
    // Player.WinState (0 undefined, 1 won, 2 lost) and the end of the game (MissionObjectives.CheckIfGameIsOver).
    int SkirmishWinState(int player) const { return skActive_ ? skWin_[size_t(player)] : 0; }
    // Player.WinState of the mission script (Lua objectives) or the skirmish's conquest: 0 undefined, 1 won, 2 lost
    int WinStateOf(int player) const;
    bool SkirmishGameOver() const { return skGameOver_; }
    int SkirmishFaction(int player) const { return skActive_ ? skFaction_[size_t(player)] : -1; } // index into SkirmishFactionName
    const char* SkirmishFactionName(int faction) const { return faction >= 0 ? sk_.factions[size_t(faction)].name.c_str() : ""; }
    int SkirmishSpawn(int player) const { return skActive_ ? skSpawn_[size_t(player)] : 0; }    // 1-based spawn point, 0: none
    // NULL while no script runs. The UI reads messages, mission text, objectives, win states and
    // speech notifications there (script/mission.h).
    const MissionScript* Script() const { return script_; }

    // ---- plan P9: Arrakis (engine/creeps.cpp). For the UI: a spice bloom's growth stage
    // (SpiceBloom: GrowthSequences index 0..2, -1 if not a bloom) and whether a sandworm is in its
    // attack (Sandworm.IsAttacking: WithAttackOverlay mouth/sand, no idle lightning). Sandworms are
    // ordinary actors (type "sandworm", owner Creeps, HiddenUnderFog: CanBeViewedByPlayer).
    int BloomStage(const Actor& a) const;
    // The actor has a position (IOccupySpace): false for upgrades (03a / 03b; see the header).
    bool HasPosition(const Actor& a) const { return a.eco < 0 || !EcoOf(a).noSpace; }
    int CargoOf(const Actor& carrier) const { return carrier.carrying ? carrier.cargo : -1; }  // Carryall.Carryable
    int CarrierOf(const Actor& a) const { return a.carryAttached ? a.carrier : -1; }          // Carryable.Carrier (attached)
    bool WormAttacking(const Actor& a) const { return a.wormAttacking; }
    bool IsSwallowAttack(const Actor& a) const { return CombatOf(a).swallow; }
    bool TargetsFrozenActors(const Actor& a) const { return CombatOf(a).targetFrozenActors; } // [AttackBase.Info.TargetFrozenActors]
    // AttackBase.Info.ForceFireIgnoresActors (siege_tank): a force-fire (Ctrl) order on an actor targets its cell
    // instead (AttackOrderTargeter.CanTargetActor refuses it) -- the UI decides the order, the world never asks.
    bool ForceFireIgnoresActors(const Actor& a) const { return CombatOf(a).hasAttack && CombatOf(a).forceFireIgnoresActors; }
    bool AttackPaused(const Actor& a) const;            // [AttackBase.IsTraitPaused]: PauseOnCondition (turret.cpp)
    // Hooks for the sandworm's activities (SwallowActor, AttackSwallow's SwallowTarget).
    bool SwallowCanEnter(const Actor& self, int target);          // [positionable.CanEnterCell(target.Location, None)]
    void SwallowDoAttack(Actor& self, const SimTarget& t);        // [AttackSwallow.DoAttack]
    bool SwallowTick(Actor& self, Activity* act, int target, int* stance, int* countdown, CPos* burrow);
    // Hooks for the script's activities (CallFunc, Hunt, AttackMoveActivity).
    void ScriptCallFunc(int ref, Actor& a);
    void ScriptCallLuaFunc(int ref);
    void ScriptReleaseRef(int ref);
    bool HasAttackMove(const Actor& a) const;          // AttackMove + AutoTarget traits
    int HuntTarget(Actor& self);                        // Hunt: targets.ClosestToWithPathFrom(self), -1: none
    bool AllowMove(const Actor& a) const;              // [AutoTarget.AllowMove]
    // [AutoTarget.ScanForTarget(self, allowMove, allowTurn, ignoreScanInterval)]
    SimTarget ScanForTarget(Actor& a, bool allowMove, bool allowTurn, bool ignoreScanInterval = false);

    // ---- spatial queries in OpenRA's order (engine/spatial.cpp): ActorMap position bins and the
    // per-player FrozenActorLayer partitions. Results are actor indices.
    void ActorsInBox(WPos a, WPos b, std::vector<int>* out) const;                 // [ActorMap.ActorsInBox]
    void FindActorsInCircle(WPos origin, int r, std::vector<int>* out) const;      // [WorldUtils.FindActorsInCircle]
    void FrozenActorsInCircle(int player, WPos origin, int r, std::vector<int>* out) const; // [FrozenActorLayer]
    // ActorMap proximity triggers (the script's Trigger.OnEnteredProximityTrigger / OnExitedProximityTrigger, Atreides 04):
    // the callbacks are Lua registry refs (-2: none); ids number from 0 in creation order.
    int AddProximityTrigger(WPos pos, int range, int entryRef, int exitRef);   // [ActorMap.AddProximityTrigger]
    void RemoveProximityTrigger(int id);                                       // [ActorMap.RemoveProximityTrigger]
    int AddCellTrigger(const std::vector<CPos>& cells, int entryRef, int exitRef = -2); // [ActorMap.AddCellTrigger] (-2: none)
    void RemoveCellTrigger(int id);                                            // [ActorMap.RemoveCellTrigger]
    void MapsUpdatePosition(const Actor& a);                                       // [World.UpdateMaps]

    int MapWidth() const { return mapW_; }
    // The map's Bounds origin in cells: world px (x,y) - origin * TileSize is the pack's view space.
    int BoundsX() const { return bounds_[0]; }
    int BoundsY() const { return bounds_[1]; }
    int BoundsW() const { return bounds_[2]; }
    int BoundsH() const { return bounds_[3]; }
    int MapHeight() const { return mapH_; }

    const std::vector<Actor>& Actors() const { return actors_; }

    // ---- visibility (OpenRA's Shroud with fog, RevealsShroud, HiddenUnderFog, FrozenUnderFog +
    // FrozenActorLayer; engine/shroud.cpp). Players are World.Players (Actor::ownerIndex). The
    // state is the one OpenRA's activities see: cells resolve once per tick (Shroud.Tick, between the
    // activity pass and the trait pass), so a unit's move shows on the next query after that.
    int PlayerCount() const { return int(shroud_.size()); }
    const char* PlayerName(int player) const { return shroud_[size_t(player)].name.c_str(); }
    int PlayerIndex(const char* name) const;           // -1 if none
    bool FogVisible(int player, CPos cell) const;      // the resolved fog state ([Shroud.GetVisibility] Visible: frozen actors, trace), also while Disabled
    bool IsVisible(int player, CPos cell) const;       // [Shroud.IsVisible]: inside the map bounds and seen now
    bool IsExplored(int player, CPos cell) const;      // [Shroud.IsExplored]: seen at some time
    void ExploreAll(int player);                       // [Shroud.ExploreAll] (RevealMapCrateAction)
    void ResetExploration(int player);                 // [Shroud.ResetExploration] (DevResetExploration)
    // DeveloperMode.ResolveOrder (engine/devmode.cpp): `order` is DeveloperMode.Orders.* (DevAll, DevGiveCash, ...), `extra`
    // Order.ExtraData (0: the trait's default Cash), `target` the actor index for DevHeal / DevKill / DevDispose (-1: none).
    // Issued by the player actor of `player`. False for an unknown order or a missing target.
    bool DevOrder(int player, const char* order, long extra, int target);
    // ---- gaps-sim: GainsExperience's "DevLevelUp" order (devmode.cpp), PlayerExperience.Experience (the trace's "Y" lines)
    bool DevLevelUp(int actor, long levels);
    int PlayerExperience(int player) const { return players_[size_t(player)].experience; }
    // ---- end gaps-sim
    // [Actor.CanBeViewedByPlayer]: the actor itself is shown to `player` (own / allied units always;
    // enemies under fog are hidden; a building under fog is shown as its frozen image instead).
    bool CanBeViewedByPlayer(const Actor& a, int player) const;
    // The frozen image of actor `a` for `player` (FrozenActorLayer.FromID): false if it has none.
    // *visible: FrozenActor.Visible (the image is what the player sees: the actor is under fog);
    // *valid: seen at least once (IsValid); *hp: health when last seen.
    bool FrozenState(int player, const Actor& a, bool* visible, bool* valid, int* hp, int* owner = NULL) const; // owner: the player index when last seen
    // Cells whose resolved state (shroud / fog / visible) changed for `player` in the last Tick() --
    // what a renderer redraws (Shroud.OnShroudChanged). Before the first Tick: empty (all shroud).
    const std::vector<CPos>& ShroudChanges(int player) const { return shroud_[size_t(player)].changes; }

    // ---- the rest of a mission (engine/units.cpp, "units" entry). For the UI: a unit's rank
    // (GainsExperience.Level, 0..4: the rank pips) and the concrete left on a cell (concrete damaged
    // to 0 is removed: HasConcrete turns false, the map tile shows again). Husks are ordinary actors
    // (e.g. type "harvester.husk", owner Neutral, HiddenUnderFog), created where the unit died.
    int Rank(const Actor& a) const { return a.level; }
    int ConcreteStrength(CPos cell) const { return InMap(cell) ? concreteStrength_[CellIndex(cell)] : 0; }

    enum { MOD_DAMAGE = 0, MOD_FIREPOWER = 1, MOD_SPEED = 2, MOD_RELOAD = 3, MOD_INACCURACY = 4, MOD_KINDS = 5 };
    struct UnitInfo // the "units" UNT1 record (map actors, then templates: indexed like ecoInfo_)
    {
        int givesExp, givesRelationships, actorExpModifier;
        std::vector<int> required;      // GainsExperience: experience per level
        int initialExperience;
        int heavyStates;                // GrantConditionOnDamageState.ValidDamageStates
        std::vector<std::vector<int> > mods; // [(level * states + heavy) * MOD_KINDS + kind]
        struct Heal { int step, percentageStep, delay, startIfBelow, damageCooldown; uint32_t levels; int ticks, damageTicks; };
        std::vector<Heal> heals;        // ChangesHealth
        struct Spawn { int tmpl, probability, ownerType, internalOwner; bool afterDefeat; int table, fpodBefore; CVec offset; };
        std::vector<Spawn> spawns;      // SpawnActorOnDeath (killed)
        bool husk;
        int huskLocomotor, randomConditions;
        bool crushable;
        uint32_t crushClasses;
        bool crushedByFriendlies;
        int warnProbability;
        bool requiresForceFire;
        bool immobileOccupies;          // Immobile.OccupiesSpace
        int occupancyCostModifier;      // DockClientManager.OccupancyCostModifier
        int idleSpeed, idleTurnSpeed;   // Aircraft.IdleSpeed (-1: Speed), IdleTurnSpeed (-1: TurnSpeed)
        // UNT3: capturing (engine/capture.cpp)
        bool captureManager, preventsAutoTarget;
        struct Captures { uint32_t types; int relationships, delay; bool consumed; };
        std::vector<Captures> captures;
        struct Capturable { uint32_t types; bool buildIncomplete, cancelActivity; };
        std::vector<Capturable> capturables;
        bool captureUnsupported;        // TransformOnCapture, StoresPlayerResources, DockHost, Cargo, Carryall
    };

    const UnitInfo& UnitOf(const Actor& a) const { return unitInfo_[size_t(a.eco)]; }

    // ---- the simulation API the activities use (C# member they port in brackets) ----
    const World& LocoWorld(const Actor& a) const { return locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)].world; }
    enum { SUBCELL_INVALID = 255, SUBCELL_ANY = 254, SUBCELL_FULL = 0 };
    enum { MOVE_INPROGRESS = 0, MOVE_REACHED = 1, MOVE_BLOCKED = 2, MOVE_CANCELED = 3 };
    enum { MT_HORIZONTAL = 1, MT_VERTICAL = 2, MT_TURN = 4 };
    enum { ANIM_NONE = 0, ANIM_STAND = 1 };

    int WorldTick() const { return worldTick_; }
    // World.GetActorById at the time an order was issued (before the tick `issued`, at most 7 ticks ago): only actors in the
    // world are found (World.Add / Remove keep the ActorID dictionary), else Target.FromActor gives Target.Invalid.
    bool InWorldAtIssue(int index, long issued) const;

    // package A (building rendering): read-only queries for the render traits (engine/renderq.cpp, capture.cpp); they
    // change nothing.
    //   BuildingMakeFrame: the frame of the "make" sequence the body shows while buildIncomplete (WithMakeAnimation
    //     Forward / Reverse; a reversed sale plays the frames backwards: *reverse), -1 when the body is not in make.
    //   IsProducingAt: WithProductionOverlay's IsProducing (a started, unpaused item in an enabled queue of `queueType`
    //     whose MostLikelyProducer is `a`); MostLikelyProducer: ClassicProductionQueue's producer order, -1 none.
    //   IsDelivering: INotifyDelivery (a starport's airdrop transport of the owner is under way).
    //   IsRepairingUnit: WithRepairOverlay (a unit is being repaired at the pad now).
    int BuildingMakeFrame(const Actor& a, bool* reverse) const;
    bool IsProducingAt(const Actor& a, const char* queueType) const;
    int MostLikelyProducer(int player, const char* queueType) const;
    bool IsDelivering(const Actor& a) const;
    bool IsRepairingUnit(const Actor& pad) const;
    int DamageBitOf(const Actor& a) const { return DamageStateOf(a); } // 1 undamaged, 2 light, 4 medium, 8 heavy, 16 critical
    MersenneTwister& SharedRandom() { return sharedRandom_; }
    Actor& ActorAt(int index) { return actors_[size_t(index)]; }

    WVec OffsetOfSubCell(int sub) const;                    // [MapGrid.OffsetOfSubCell]
    int DefaultSubCell() const { return defaultSubCell_; }
    WAngle TurnSpeed(const Actor& a) const;                 // [Mobile.TurnSpeed]
    bool AlwaysTurnInPlace(const Actor& a) const;
    int WaitAverage(const Actor& a) const;
    void SetLocation(Actor& a, CPos from, int fromSub, CPos to, int toSub); // [Mobile.SetLocation]
    void SetCenterPosition(Actor& a, WPos pos);                             // [Mobile.SetCenterPosition]
    void SetPosition(Actor& a, CPos cell, int sub);                         // [Mobile.SetPosition(cell, sub)]
    int GetAvailableSubCell(const Actor& a, CPos cell, int preferred, BlockedByActor check); // [Mobile]
    bool CanEnterCell(const Actor& a, CPos cell, BlockedByActor check);     // [Mobile.CanEnterCell], ignoreActor null
    bool CanStayInCell(CPos cell) const;                                    // Map.Contains (the map bounds)
    bool MobileCanStayInCell(CPos cell) const;                              // [Mobile.CanStayInCell]: + transit-only cells
    int MovementSpeedForCell(const Actor& a, CPos cell) const;              // [Mobile.MovementSpeedForCell]
    CPos NearestMoveableCell(Actor& a, CPos target);                        // [Mobile.NearestMoveableCell]
    bool GetAdjacentEnterableCell(Actor& a, CPos* out);                     // [Mobile.GetAdjacentEnterableCell]
    bool GetAdjacentCell(Actor& a, CPos nextCell, CPos* out);               // [Mobile.GetAdjacentCell]
    void NotifyBlocker(Actor& self, CPos cell);                             // [ActorExts.NotifyBlocker(self, cell)]
    bool CellIsEvacuating(CPos cell) const;                                 // [Move.CellIsEvacuating]
    void RemoveMobileInfluence(Actor& a) { RemoveInfluence(a); }            // [Mobile.RemoveInfluence]
    void AddMobileInfluence(Actor& a) { AddInfluence(a); }                  // [Mobile.AddInfluence]
    std::vector<CPos> FindPathToTargetCell(Actor& a, CPos source, CPos target, BlockedByActor check, bool laneBias);
    std::vector<CPos> FindPathToTargetCells(Actor& a, CPos source, const std::vector<CPos>& targets, BlockedByActor check,
                                            class PathCellCallback* custom = NULL);
    void FindTilesInAnnulus(CPos center, int minRange, int maxRange, std::vector<CPos>* out) const;

    // Targets
    bool TargetValid(const SimTarget& t) const;              // [Target.Type != Invalid]
    SimTarget ActorTarget(int i) const { SimTarget t = SimTarget::FromActor(i); t.gen = actors_[size_t(i)].generation; return t; } // [Target.FromActor]
    bool TargetValidFor(const SimTarget& t, int viewer) const; // [Target.IsValidFor(targeter)] viewer: actor index
    WPos TargetCenter(const SimTarget& t) const;             // [Target.CenterPosition]
    // [TargetExtensions.Recalculate(viewer, out targetIsHiddenActor)] (engine/shroud.cpp)
    SimTarget RecalculateTarget(const SimTarget& t, int viewer, bool* targetIsHiddenActor) const;
    // The largest RevealsShroud range, 2 cells without one (Attack.TickAttack on frozen targets).
    int SightRange(const Actor& a) const;
    bool TargetInRange(const SimTarget& t, WPos origin, int range) const; // [Target.IsInRange]

    // ---- plan P6 helpers the activities use (economy.cpp, aircraft.cpp, harvest.cpp) ----
    const EcoInfo& EcoOf(const Actor& a) const { return ecoInfo_[size_t(a.eco)]; }
    bool IsAircraft(const Actor& a) const { return a.eco >= 0 && EcoOf(a).aircraft; }
    void QueueFrameTask(int kind, int actor, int arg);
    // Aircraft
    WVec FlyStep(const Actor& a, WAngle facing) const;          // [Aircraft.FlyStep]
    WAngle AircraftTurnSpeed(const Actor& a) const { return WAngle::Make(EcoOf(a).airTurnSpeed); } // [GetTurnSpeed(false)]
    int LandAltitude(const Actor& a) const;                     // [Aircraft.LandAltitude]
    // a player's support powers (supportpower.cpp)
    bool SupportPowerOrder(int player, const char* key, bool hasTarget, CPos cell); // [SupportPowerManager.ResolveOrder]
    int SupportPowerCount(int player) const;
    bool SupportPowerAt(int player, int i, std::string* key, int* ticksLeft, int* total, bool* ready, bool* targeted) const;
    // the starport (starport.cpp), for its activities and the orders
    int SelectExit(int factory, int tmpl, const char* type);    // [Production.SelectExit] exit index, -1: none
    bool PurchaseOrder(int player, const char* type);           // [BulkProductionQueue "PurchaseOrder"]
    void BulkDeliverFinished(int player, int queue);            // [BulkProductionQueue.DeliverFinished]
    int BulkReadyCount(int player, int queue) const;
    bool QueueIsBulk(int player, int queue) const;              // the UI: the starport tab
    int BulkReadyOfType(int player, int queue, const char* type) const;
    bool BulkDelivery(int player, int queue, int* ticksLeft) const; // the delivery under way (countdown, -1: arrived)
    int BulkReadyLast(int player, int queue) const;             // the last ActorsReadyForDelivery's template
    void QueueBulkUnload(int producer, int owner, int player, int queue, int exit);
    int ClosestAirdropProducer(const Actor& self) const;
    CPos ChooseClosestEdgeCell(CPos cell) const;                // [Map.ChooseClosestEdgeCell]
    void SetAirPosition(Actor& a, WPos pos);                    // [Aircraft.SetPosition]
    int FallToEarthAcceleration(const Actor& a);                // [FallToEarth] its constructor's draw
    bool FallToEarthTick(Actor& self, int acceleration, int* spin); // [FallToEarth.Tick] true: landed and killed
    bool CanLand(const Actor& a, CPos cell, bool blockedByMobile, int dockingActor = -1) const; // [Aircraft.CanLand]
    // Atreides 05 (engine/carryall.cpp): AutoCarryall / Carryall / AutoCarryable / Carryable
    bool ValidAutoCarryDistance(const Actor& self, CPos destination) const;
    void SetNotMobile(Actor& a, int delta);
    bool CarryableReserve(Actor& cargo, int carrier);
    void CarryableUnReserve(Actor& cargo);
    void TransportMovementCancelled(Actor& self);   // [AutoCarryable.MovementCancelled]
    bool CarryableAutoReserve(Actor& cargo, int carrier);
    int LockForPickup(Actor& cargo, int carrier);   // 0 Success, 1 Pending, 2 Failed
    void RequestTransport(Actor& self, CPos destination); // [AutoCarryable.RequestTransport]
    bool CarrierBusy(Actor& c);
    void UnreserveCarryable(Actor& c);
    bool ReserveCarryable(Actor& c, Actor& cargo);
    WVec CarryOffset(const Actor& c, const Actor& cargo) const;
    bool AutoReserveCarryable(Actor& c, Actor& cargo);
    bool RequestTransportNotify(Actor& c, Actor& cargo);
    void AircraftBecomingIdle(Actor& a);
    void FindCarryableForTransport(Actor& c);
    bool IsBestAutoCarryallForCargo(Actor& c, const Actor& cargo); // [AutoCarryall.IsBestAutoCarryallForCargo]
    void DetachCarryable(Actor& c);
    void AttachUnitTask(int carrier, int cargo);
    void CarryableReleased(Actor& cargo);
    bool HasBuildingAt(CPos cell) const { return InMap(cell) && !buildingInfluence_[CellIndex(cell)].empty(); }
    void MobilePauseChanged(Actor& a);
    static bool MobilePaused(const Actor& a) // Mobile.IsTraitPaused ("notmobile"; the devastator: "|| being-demolished")
    {
        return a.mobilePaused || a.notMobile > 0 || (a.demolishPausesMobile && !a.demolitions.empty());
    }
    bool FindLandingLocation(const Actor& a, CPos cell, int range, CPos* out) const;
    void AddLandingInfluence(Actor& a, CPos cell);              // [Aircraft.AddInfluence]
    void RemoveLandingInfluence(Actor& a);                      // [Aircraft.RemoveInfluence]
    void ReleaseCargo(Actor& carrier);                          // [DeliverUnit.ReleaseUnit.OnFirstRun]
    CPos RandomEdgeCell();                                      // [Map.ChooseRandomEdgeCell(SharedRandom)]
    void DisposeActor(Actor& a);                                // [Actor.Dispose]: removed at the frame end
    // Harvester / docks
    bool HarvIsFull(const Actor& a) const;
    bool HarvIsEmpty(const Actor& a) const { return a.harvContents == 0; }
    bool CanHarvestCell(CPos cell) const;                       // [Harvester.CanHarvestCell]
    int RemoveResource(CPos cell);                              // [ResourceLayer.RemoveResource](1)
    void HarvesterAddResource(Actor& a);                        // [Harvester.AddResource]
    bool FindHarvestablePath(Actor& a, CPos searchFrom, int radius, bool hasDock, WPos dockPos, CPos* out);
    WPos DockPosition(const Actor& host) const;                 // [DockHost.DockPosition]
    bool HostEnabled(const Actor& host) const;                  // [DockHost.IsEnabledAndInWorld]
    int ClosestDock(Actor& client);                             // [DockClientManager.ClosestDock(null)]
    bool ReserveHost(Actor& client, int host);                  // [DockClientManager.ReserveHost]
    void UnreserveHost(Actor& client);                          // [DockClientManager.UnreserveHost]
    int LastReservedHost(Actor& client);                        // [DockClientManager.LastReservedHost]
    bool CanDockAt(const Actor& client, const Actor& host, bool ignoreOccupancy) const;
    bool OnDockTick(Actor& client, Actor& host);                // [Harvester.OnDockTick]
    void OnDockCompleted(Actor& client, Actor& host);           // [DockHost/DockClientManager.OnDockCompleted]
    void PlayBodyThen(Actor& a, Activity* after, int kind);     // [WithSpriteBody.PlayCustomAnimation(dock)]
    void PlayBodyRepeating(Actor& a);

    // AttackFrontal / Armament
    bool HasAttack(const Actor& a) const;
    bool ArmamentValidFor(const Actor& a, const SimTarget& t, bool forceAttack) const; // [ChooseArmamentsForTarget].Any
    int ArmamentMaxRange(const Actor& a) const;
    int ArmamentMinRange(const Actor& a) const;
    int MaxRangeVersusTarget(const Actor& a, const SimTarget& t) const;     // [GetMaximumRangeVersusTarget]
    bool TargetInFiringArc(const Actor& a, const SimTarget& t) const;
    WPos AttackTargetPosition(const Actor& a, const SimTarget& t) const;    // [AttackBase.GetTargetPosition]
    WAngle FacingTolerance(const Actor& a) const;
    // [AttackBase.DoAttack]: Armament.CheckFire of every armament (chosenOnly: of ChooseArmamentsForTarget, Attack.cs)
    void CheckFire(Actor& a, const SimTarget& t, bool forceAttack, bool chosenOnly);
    void SetAiming(Actor& a, bool aiming) { a.isAiming = aiming; }
    bool CanInteractWithGroundLayer(const Actor& a) const { (void)a; return true; }
    // Several armaments (CMB6: the fremen's Armament@PRIMARY / @SECONDARY), in trait order.
    int ArmCount(const Actor& a) const { return int(CombatOf(a).arms.size()); }
    bool ArmValidFor(const Actor& a, int k, const SimTarget& t, bool forceAttack) const; // [ChooseArmamentsForTarget] has k
    int MinRangeVersusTarget(const Actor& a, const SimTarget& t) const;     // [GetMinimumRangeVersusTarget]
    bool HasAnyValidWeapons(const Actor& a, const SimTarget& t, bool reloadingIsInvalid) const; // [AttackBase]
    void ChosenRanges(const Actor& a, const SimTarget& t, bool forceAttack, int* minRange, int* maxRange) const; // [Attack.TickAttack]
    WPos AttackTargetPositionFrom(WPos pos, const SimTarget& t) const;      // [AttackBase.GetTargetPosition(pos, t)]

    // ---- Atreides 04: AttackFollow / AttackTurreted + Turreted (engine/turret.cpp). For the UI: a turret's
    // facing (Turreted.WorldOrientation's yaw, quantized to the turret sprite's facings as OpenRA draws it;
    // -1: no turret) -- combat tanks and the gun turrets.
    int TurretFacing(const Actor& a) const { return a.turretLocal < 0 ? -1 : TurretWorldYaw(a); }
    // Walls (type "wall", and the gun turrets they join): WithWallSpriteBody's connection mask, the sprite frame
    // index (bit 1 a connector above, 2 right, 4 below, 8 left; -1: not a wall connector). A PlaceBuilding of a
    // LineBuild type (the wall) runs PlaceBuilding's "LineBuild" order: no placement check, segments up to the
    // next wall / turret within LineBuild.Range -- check CanPlaceBuilding in the UI before sending it.
    int WallConnections(const Actor& a) const;
    int TurretWorldYaw(const Actor& a) const;
    WVec TurretPosition(const Actor& a) const;                              // [Turreted.Position]
    bool TurretReady(const Actor& a) const;                                 // [Turreted.HasAchievedDesiredFacing]
    bool FaceTarget(Actor& a, const SimTarget& t);                          // [Turreted.FaceTarget]
    bool IsAttackFollow(const Actor& a) const { return CombatOf(a).attackFollow; }
    bool HasGuard(const Actor& a) const { return CombatOf(a).hasGuard; }           // Guard + IMove: actor.Guard
    int GuardableRange(const Actor& a) const { return CombatOf(a).guardableRange; } // -1: not Guardable
    // [AttackBase.GetAttackActivity] (AttackFrontal's Attack, AttackFollow's AttackActivity) and
    // [AttackBase.AttackTarget]: queue it, then OnResolveAttackOrder (AttackFollow presets its target).
    Activity* NewAttackActivity(Actor& a, const SimTarget& t, bool allowMove, bool forceAttack);
    void AttackTarget(Actor& a, const SimTarget& t, bool queued, bool allowMove, bool forceAttack);
    void SetRequestedTarget(Actor& a, const SimTarget& t, bool forceAttack, Activity* preset); // [AttackFollow]
    void ClearRequestedTarget(Actor& a);                                    // [AttackFollow]
    bool AutoTargetOverride(const Actor& a, SimTarget* t) const;            // [IOverrideAutoTarget]
    // [BlocksProjectiles.AnyBlockingActorsBetween] (walls)
    bool AnyBlockingActorsBetween(int owner, WPos start, WPos end, int width, WPos* hit) const;
    int RangeMargin(const Actor& a) const;                                  // [AttackFollowInfo.RangeMargin]
    void TargetPositionList(const SimTarget& t, std::vector<WPos>* out) const; // [Target.Positions]

    void QueueActivity(Actor& a, bool queued, Activity* act); // [Actor.QueueActivity]
    template <class T> T* Own(Actor& a, T* act) { a.activities.push_back(act); return act; }

    // Frame end tasks (World.AddFrameEndTask), run in queue order at the end of Tick.
    enum
    {
        FT_ATTACKING = 1,      // WithInfantryBody.Attacking
        FT_DISPOSE = 2,        // Actor.Dispose (killed)
        FT_PLACE_BUILDING = 3, // PlaceBuilding.ResolveOrder (actor = player, arg = template, cell = target)
        FT_ADD_ACTOR = 4,      // World.Add (DoDelivery's carrier)
        FT_RELEASE_CARGO = 5,  // DeliverUnit.ReleaseUnit's World.Add(cargo)
        FT_KILL_SELF = 6,      // KillsSelf.Kill
        FT_SPAWN = 7,          // SpawnActorOnDeath's CreateActor (actor = the dead one, arg = template)
        FT_REMOVE = 8,         // Actor.Dispose (RemoveSelf)
        FT_FROZEN_REFRESH = 9, // FrozenUnderFog.Created (actor)
        FT_SCRIPT = 10,        // a mission script task (arg = its index, script/mission.cpp)
        FT_ADD_EFFECT = 11,    // World.Add of a creeps effect (arg = index into pendingEffects_)
        FT_BLOOM_REMOVE = 12,  // the burst bloom's Dispose (arg: SpawnActorOnDeath fires)
        FT_SPAWN_CREEP = 13,   // ActorSpawnManager.SpawnActor's CreateActor (actor = spawn point)
        FT_SWALLOW = 14,       // SwallowActor.AttackTargets: Dispose (actor = the victim)
        FT_INSURANCE = 15,     // HarvesterInsurance.TryActivate (arg = player)
        FT_REVEAL = 16,        // RevealOnFire's RevealShroudEffect (actor = the attacker, arg = target player)
        FT_DISPOSE_ACTOR = 17, // a frame end task calling Actor.Dispose (the worm going away)
        FT_PROJECTILE = 18,    // FireProjectilesOnDeath: Projectile.Create + World.Add (arg = pendingProjectiles_ index)
        FT_HUSK = 19,          // SpawnActorOnDeath's CreateActor of a killed unit (arg = template, owner, facing)
        FT_BUILD_UNIT = 20,    // ProductionItem.OnComplete of a unit (actor = player, owner = queue, arg = template)
        FT_PRODUCE = 21,       // Production.DoProduction's CreateActor (actor = factory, arg = pendingUnits_ index)
        FT_CARGO_INIT = 22,    // Cargo.Created's frame end task (actor = transport)
        FT_UNLOADED = 23,      // UnloadCargo's frame end task (actor = passenger, cell, arg = sub-cell, pos = spawn)
        FT_CRATE_CASH = 24,    // GiveCashCrateAction (actor = player, arg = amount)
        FT_CRATE_LEVEL = 25,   // LevelUpCrateAction (actor = recipient, arg = levels)
        FT_CRATE_UNITS = 26,   // GiveUnitCrateAction (actor = collector, arg = pendingCrates_ index)
        FT_TRANSFORM = 27,     // Transform.DoTransform's task (actor = the transforming actor)
        FT_MAKE_DONE = 28,     // WithMakeAnimation.Forward's completion: RevokeCondition (actor)
        FT_ATTACH_UNIT = 29,   // PickupUnit.AttachUnit's task (actor = carryall, arg = cargo)
        FT_CAPTURE = 30,       // CaptureActor.DoCapture's task (actor = captor, arg = target, owner = old owner, facing = Captures)
        FT_CAPTURED_RESET = 31, // CaptureManager.OnCapture's task: BeingCaptured = false (actor)
        FT_SELL_REVERSED = 32, // WithMakeAnimation.Reverse's task: QueueActivity(false, Sell) (actor)
        FT_SPAWN_SOLD = 33,    // SpawnActorsOnSell's CreateActor (arg = template, cell, owner)
        FT_CHANGE_OWNER = 34,  // Actor.ChangeOwner's task: ChangeOwnerSync (actor, arg = new owner)
        FT_NUKE_CAMERA = 35,   // NukePower.Activate's RevealShroudEffect (actor = the palace, pos = the target)
        FT_AIRSTRIKE_ADD = 36, // SendAirstrike's task: w.Add + the Fly / Fly / RemoveSelf of each aircraft (arg = strike)
        FT_AIRSTRIKE_CAMERA = 37, // OnEnterRange's task: the CameraActor at the target (arg = strike)
        FT_DEMOLISH = 38,         // Demolish.OnEnterComplete's task (actor = saboteur, arg = target)
        FT_BULK_DELIVER = 39,     // ProductionBulkAirdrop.DeliverOrder's task (actor = producer, arg = queue, owner = player)
        FT_BULK_UNLOAD = 40,      // DeliverBulkOrder's DoProduction (actor = producer, arg = queue, owner = player, facing = exit, speed = owner)
        FT_CRATE_SPAWN = 42,   // CrateSpawner.SpawnCrate's task (actor = the crate template, arg = x * 65536 + y)
        FT_PLAYER_ACTOR_OWNER = 41 // a player actor's Actor.ChangeOwner task (actor = its player, arg = new owner)
    };
    void SpawnActorsOnSell(Actor& self);                                              // [SpawnActorsOnSell.Emit]
    void QueueSellSpawn(Actor& self, int tmpl, CPos loc);
    void SpawnSoldTask(int tmpl, int owner, CPos loc);
    enum { BODY_SELL = 4 }; // the body's backwards make animation of a sale (harvest.cpp: 1 dock, 2 undock, 3 make)
    void StartBodyMake(Actor& a, int kind);                                           // [WithSpriteBody.PlayCustomAnimation(make)]
    void SellReversed(Actor& a);

    // ---- capturing (engine/capture.cpp; "units" UNT3)
    uint32_t CapturableTypes(const Actor& t) const;                                   // [CaptureManager.capturableTypes]
    bool CaptureCanTargetOwner(const Actor& captor, int targetOwner, uint32_t types) const;
    bool CaptureCanTarget(const Actor& captor, const Actor& t) const;                 // [CaptureManager.CanTarget]
    int ValidCaptures(const Actor& captor, const Actor& t) const;                     // [ValidCapturesWithLowestSabotageThreshold]
    bool StartCapture(Actor& self, int target, int* captures);                       // [CaptureManager.StartCapture]
    void CancelCapture(Actor& self, int target);                                      // [CaptureManager.CancelCapture]
    void CaptureDisposing(Actor& self);
    bool PreventsAutoTarget(const Actor& attacker, const Actor& t) const;             // [IDisableEnemyAutoTarget]
    void DoCapture(Actor& self, int target, int captures);                            // [CaptureActor.DoCapture]
    void CaptureTask(int captor, int target, int oldOwner, int captures);
    void ChangeOwnerSync(int index, int newOwner);                                    // [Actor.ChangeOwnerSync]
    void ChangeOwner(int index, int newOwner) { QueueFrameTask(FT_CHANGE_OWNER, index, newOwner); } // [Actor.ChangeOwner]
    // A player actor (Player.PlayerActor of `player`): its owner, and Actor.ChangeOwner on it (the Lua Owner setter)
    int PlayerActorOwner(int player) const { return players_[size_t(player)].actorOwner; }
    void ChangePlayerActorOwner(int player, int newOwner) { QueueFrameTask(FT_PLAYER_ACTOR_OWNER, player, newOwner); }
    void PlayerActorOwnerSync(int player, int newOwner);
    bool FrozenValid(const SimTarget& t) const { return FrozenAt(t).owner >= 0; }     // [FrozenActor.IsValid]

private:
    friend class MissionScript;
    MissionScript* script_;
    void ReserveScriptActors(); // script/mission.cpp

    struct Locomotor
    {
        std::string name;
        std::vector<int16_t> cost;    // per cell, MovementCostForCell
        std::vector<uint16_t> speed;  // per cell, terrain speed percent
        int16_t cheapestCost;         // min TerrainSpeeds cost ("pathing" entry)
        uint32_t crushes;             // Crushes ("units" entry crush class mask)
        World world;                  // the blocking rules' world with this locomotor's Crushes
        bool sharesCell;
        PathMapInfo pathMap;
        HierarchicalPathFinder* hpfNone;
        HierarchicalPathFinder* hpfImmovable;
    };
    struct MobileType
    {
        std::string name;
        int locomotor;
        int speed;
        int turnSpeed;
    };
    struct Warhead
    {
        int kind; // 1 SpreadDamage, 2 none, 3 CreateResource, 4 DamagesConcrete (damage), 5 ChangeOwner, 6 GrantExternalCondition, 7 FireCluster,
                  // 8 CreateEffect with an Inaccuracy (its SharedRandom draw), 9 DestroyResource
        int inaccuracy, airThreshold; bool impactActors; // CreateEffect
        int clusterWeapon, clusterCount, clusterW, clusterH; // FireCluster (+ resource: the footprint)
        int ownerRange, duration; // ChangeOwner / GrantExternalCondition (+ resource: the condition)
        int sizeOuter, sizeInner;   // CreateResource
        std::string resource;
        int damage;
        std::vector<int> range, falloff;
        uint32_t damageTypes;
        int calcType;
        uint32_t validTargets, invalidTargets;
        int validRelationships;
        bool affectsParent;
        std::vector<int> versusArmor, versusPercent;
    };
    struct Weapon
    {
        std::string name;
        int range, minRange, reloadDelay, burst;
        std::vector<int> burstDelays;
        uint32_t validTargets, invalidTargets;
        bool canTargetSelf;
        int projectile; // 0 none, 1 InstantHit, 2 Bullet, 3 Missile (CMB7), 4 SonicBlast
        int inaccuracy, inaccuracyType;
        int speedMin, speedMax, angleMin, angleMax; // Bullet (+ inaccuracy above)
        int bounceCount, bounceRangeModifier, width, bounceRelationships;
        bool blockable; // Bullet.Blockable (CMB6), Missile.Blockable
        // Missile (CMB7; width / inaccuracy / blockable above)
        int mSpeed, mMinLaunchSpeed, mMaxLaunchSpeed, mMinLaunchAngle, mMaxLaunchAngle, mAcceleration, mArm;
        int mLockOnInaccuracy, mLockOnProbability, mHRot, mVRot, mGravity, mRangeLimit, mCruiseAltitude;
        int mHomingDelay, mCloseEnough;
        bool mExplodeWhenEmpty, mAllowSnapping;
        // SonicBlast (4; width / inaccuracy / blockable above): Speed (1 or 2 values), DamageInterval, MinDistance, Falloff at Range
        int sSpeedCount, sDamageInterval, sMinDistance;
        WVec gVelocity, gAcceleration; // GravityBomb (CMB11, projectile 5)
        std::vector<int> sFalloff, sRange;
        std::vector<Warhead> warheads;
        // ---- gaps-sim: the CreateEffect warheads' impact filters ("impf.<weapon>"; empty: unknown, every impact counts)
        struct EffectFilter
        {
            int warhead;                 // index into warheads
            bool impactActors, affectsParent, hasSounds, hasExplosion;
            uint32_t validTargets, invalidTargets;
            int validRelationships, airThreshold;
        };
        std::vector<EffectFilter> effects;   // in warhead order: bit k of an impact's effectMask is effects[k]
        std::vector<int> effectOfWarhead;    // warhead index -> effects index, -1
        // ---- end gaps-sim
    };
    const Weapon& ArmWeapon(const Actor& a, int k) const; // armament k's weapon
    struct DeathWeapon // FireWarheadsOnDeath
    {
        int table;               // the condition's truth table (DeathTraitEnabled)
        int weapon, emptyWeapon; // 255: none
        int chance, loadedChance;
        bool footprint, killer;
    };
    struct Shape // HitShape: 1 circle, 2 rectangle (no LocalYaw); offsets from CenterPosition
    {
        int type, radius, cx, cy, qx, qy, top, bottom;
    };
    struct Overlay // WithDamageOverlay
    {
        int minState, maxState;
        std::vector<int> initialDelay, loopCount;
        bool seqExists[3];        // Start, Loop, End
        int seqLength[3], seqTick[3];
    };
    struct DeathProjectiles // FireProjectilesOnDeath
    {
        int table;               // the condition's truth table (DeathTraitEnabled)
        std::vector<int> weapons, pieces;
        int range[2];
        int minDamage, maxDamage;
    };
    struct CrateAction // Crates/*CrateAction.cs
    {
        int kind; // 1 GiveCash, 2 Explode, 3 LevelUp, 4 GiveUnit, 5 GiveBaseBuilder, 6 RevealMap (CMB7), 7 HideMap (skirmish)
        bool includeAllies; // RevealMap
        bool enabled;
        int shares, timeDelay;
        std::vector<std::string> prerequisites, excluded;
        int amount, weapon, levels, range, maxExtra, noBaseShares;
        std::vector<int> units; // templates (255: not exported)
        std::vector<int> unitLocomotors; // -1: none
        uint32_t factionPlayers;
    };
    struct CombatInfo
    {
        int initHp, initStance; // the record's Health.HP / AutoTarget.Stance (copied into the actor)
        int maxHp;
        int hitShape; // 0 none, 1 circle, 2 other
        int hitRadius;
        std::vector<WPos> targetablePositions; // empty: CenterPosition
        int armor;
        uint32_t targetTypes;
        uint32_t landedTargetTypes; // the record's targetTypes (Targetable without !airborne-type conditions)
        bool alwaysTurnInPlace;
        int quantizedFacings, cameraPitch;
        bool classicFudge;
        bool hasAutoTarget;
        bool atAllowMovement, atAllowTurning, atScanOnIdle;
        int atScanRadius, atMinScan, atMaxScan;
        std::vector<int> prioPriority, prioRelationships;
        std::vector<uint32_t> prioValid, prioInvalid;
        std::vector<uint8_t> prioAttackMoveOff; // off while the AttackMoveCondition is granted (bot owners)
        bool hasAttack;
        bool swallow;            // AttackSwallow (AttackRequiresEnteringCell)
        int attackDelay, returnDelay;
        int facingTolerance;
        bool targetFrozenActors;     // AttackBase.TargetFrozenActors (CMB7)
        bool forceFireIgnoresActors; // AttackBase.ForceFireIgnoresActors (CMB7: order targeting, the UI)
        struct Arm // one Armament (CMB6: several per actor)
        {
            int weapon;
            std::vector<WVec> barrels;
            int targetRelationships;
            int turret;                  // 0 none, 1 the TakeCover turret, 2 Turreted
            int recoil, recoilRecovery;
            int fireDelay;               // ArmamentInfo.FireDelay (the projectile follows that many ticks after the shot)
        };
        std::vector<Arm> arms;
        int weapon;              // the first armament's weapon (-1: no armament)
        int targetRelationships; // UnforcedAttackTargetStances: every armament's TargetRelationships
        bool turretIsTakeCover;  // the (first) armament sits on TakeCover's turret
        // AttackFollow / AttackTurreted (CMB6)
        bool attackFollow;
        bool opportunityFire, persistentTargeting, pausedByMake;
        bool pausedByLowPower; // PauseOnCondition "disabled || build-incomplete" (CMB7): disabled = lowpower
        int rangeMargin;
        // Turreted (CMB6)
        bool hasTurret;
        int turretTurnSpeed, turretInitialFacing, realignDelay, turretFacings, turretInitLocal;
        WVec turretOffset;
        // BlocksProjectiles (CMB6) and the largest HitShape OuterRadius
        bool blocksProjectiles;
        int blockHeight, blockRelationships, outerRadius;
        bool hasGuard;           // Guard + IMove (CMB6)
        int guardableRange;      // Guardable.Range (-1: not guardable)
        // CMB8: NukePower (the Death Hand; fired by the script's ActivateNukePower)
        bool nuke, nukeSkipAscent, nukeRemoveOnDetonation;
        bool bomber;    // CMB11: AttackBomber (the airstrike's ornithopter)
        bool airstrike; // CMB11: AirstrikePower: UnitType / CameraActor templates (-1: none), SquadSize, SquadOffset, ...
        int asUnit, asCamera, asSquad, asFacings, asCordon, asCameraDelay, asAltitude;
        WVec asOffset;
        int nukeWeapon, nukeMissileDelay, nukeFlightDelay, nukeVelocity, nukeDetonationAltitude;
        WVec nukeLaunchOffset;
        int nukeTrailCount, nukeTrailDelay, nukeTrailInterval;
        int nukeCameraRange, nukeCameraSpawnAdvance, nukeCameraRemoveDelay, nukeCameraRelationships;
        // CMB9: TemporaryOwnerManager; the actor's ExternalConditions; the Targetable-switching one ("unit-captured")
        bool tempOwner;
        std::vector<std::string> externals;
        std::string captureCondition;  // empty: none
        uint32_t capturedTargetTypes, freeTargetTypes;
        // CMB10: Cloak (initial / uncloak delays, UncloakOn flags, damage states pausing it), DetectCloaked
        bool cloak, detects, detectGated;
        // CMB12: FallsToEarth (an aircraft husk): Explosion weapon (-1: none), MaximumSpinSpeed (-1: no limit), Moves, Velocity
        bool falls, fallsMoves;
        int fallsExplosion, fallsMaxSpin, fallsVelocity;
        // CMB12: Demolishable flags (1 present, 8 grants "being-demolished", 2 that pauses Mobile, 4 disables Sellable)
        int demolishFlags;
        bool demolition;
        int demoDelay, demoEnter, demoRelationships; // DetonationDelay, EnterBehaviour (0 Exit, 1 Suicide, 2 Dispose)
        uint32_t demoDamageTypes;
        int cloakInitialDelay, cloakDelay, cloakUncloakOn, cloakPauseStates, detectRange;
        bool hasTakeCover;
        int tcDuration, tcSpeedModifier;
        uint32_t tcDamageTriggers;
        std::vector<uint32_t> tcModTypes;
        std::vector<int> tcModPercent;
        WVec tcProneOffset, tcTurretOffset;
        std::vector<int> terrainModIndex, terrainModPercent;
        bool hasInfantryBody;
        int minIdleDelay, maxIdleDelay;
        std::vector<int> idleLength, idleTick;
        bool attackSeqExists[2];
        int attackSeqLength[2], attackSeqTick[2];
        int bloomWeapon;         // SpiceBloom.Weapon (-1: not a bloom)
        int bursts[2], bloomRange[2], burstInterval;
        std::vector<DeathWeapon> deathWeapons;
        std::vector<Shape> shapes;
        std::vector<Overlay> overlays;
        std::vector<DeathProjectiles> deathProjectiles;
        bool crate;              // Crate (CMB5)
        std::vector<CrateAction> crateActions;
        bool baseBuilding;       // BaseBuilding
    };
    struct InstantHit
    {
        uint32_t seq; // World.Add order (SimWorld::effectSeq_)
        int firedBy;
        int weapon;
        WPos source;
        SimTarget target;
        int facing;
        bool removed;
        std::vector<int> damageModifiers; // ProjectileArgs.DamageModifiers (the shooter's firepower)
    };

    bool LoadPathing(const PackFile& pack, char* err, size_t errLen);
    bool LoadCombat(const PackFile& pack, char* err, size_t errLen);
    bool LoadShroud(const PackFile& pack, char* err, size_t errLen);
    void ShroudAddMapActors();
    void InitCtx(Actor& a);
    const CombatInfo& CombatOf(const Actor& a) const { return combat_[size_t(a.info)]; }
    const Weapon* ActorWeapon(const Actor& a) const;
    void AddInfluence(Actor& a);
    void RemoveInfluence(Actor& a);
    void SyncMapKind(Actor& a);
  public:
    int Relationship(int a, int b) const; // PlayerRelationship bits: 1 enemy, 2 neutral, 4 ally
  private:

    // Actor.Tick and the ITick traits
    void ActorTick(Actor& a);
    void TickIdle(Actor& a);
    void TraitTicks(Actor& a);
    void SweepActivities(Actor& a);
    // Actor.Disposed: killed (removed at the frame end) or disposed; an actor out of the world that
    // is neither (created, not yet added; cargo) still ticks its traits.
    static bool Disposed(const Actor& a) { return a.isDead || a.disposing; }

    // AutoTarget
    SimTarget ChooseTarget(Actor& a, bool allowMove, bool allowTurn);
    void AutoTargetAttack(Actor& a, const SimTarget& t, bool allowMove);
    // Turreted / AttackFollow (turret.cpp)
    void InitArms(Actor& a);                                     // Armament / Turreted / AttackFollow constructors
    void TurretTick(Actor& a);                                   // [Turreted.Tick]
    void MoveTurret(Actor& a);                                   // [Turreted.MoveTurret]
    int DesiredLocalFacing(const Actor& a) const;                // [Turreted.DesiredLocalFacing]
    void AttackFollowTick(Actor& a);                             // [AttackFollow.Tick]
    bool CanAimAtTarget(Actor& a, const SimTarget& t, bool forceAttack); // [AttackFollow.CanAimAtTarget]
    void AttackFollowDoAttack(Actor& a, const SimTarget& t);     // [AttackTurreted.CanAttack + AttackBase.DoAttack]
    void WriteTurretTrace(FILE* f) const;

    // Combat
    void FireProjectile(Actor& a, int k, const SimTarget& t, const WPos& source, const WPos& passiveTarget);
    void FireBarrel(Actor& a, int k, const SimTarget& t, const WVec& barrel);
    void CheckFireArm(Actor& a, int k, const SimTarget& t);              // [Armament.CheckFire]
    bool ArmCanFire(const Actor& a, int k, const SimTarget& t) const;    // [Armament.CanFire]
    WVec MuzzleOffset(const Actor& a, int k, const WVec& barrel) const;
    void TickInstantHit(InstantHit& p);
    void DemolishTask(int saboteur, int target);                // [Demolish.OnEnterComplete] the frame end task
    void DemolishableTick(Actor& a);                            // [Demolishable.Tick]
    int HitShapeDistance(const Actor& victim, WPos pos);       // [HitShape.DistanceFromEdge] the closest shape
    void CreateEffectImpact(const Warhead& wh, WPos pos, int firedBy); // [CreateEffectWarhead.DoImpact] Inaccuracy draw
    void SpreadDamage(const Weapon& w, const Warhead& wh, WPos pos, int firedBy, const std::vector<int>& modifiers);
    void InflictDamage(Actor& victim, int attacker, int damage, uint32_t damageTypes, bool ignoreModifiers = false);
    bool TargetTypesValid(uint32_t types, uint32_t valid, uint32_t invalid) const
    {
        return (valid & types) != 0 && (invalid & types) == 0;
    }

    // WithInfantryBody
    bool IsModifyingSequence(const Actor& a) const { return CombatOf(a).hasTakeCover && a.isProne; }
    void PlayStandAnimation(Actor& a);
    void AnimTick(Actor& a);
    void InfantryAttacking(Actor& a);

    // ---- plan P6 (economy.cpp, aircraft.cpp, harvest.cpp) ----
    struct FrameTask
    {
        int kind, actor, arg;
        CPos cell;
        WPos pos;
        int owner, facing, speed; // FT_HUSK (speed: HuskSpeedInit, 0: none)
    };
    struct LocoTerrain
    {
        int16_t cost;
        int32_t speed;
    };
    bool LoadEconomy(const PackFile& pack, char* err, size_t errLen);
    void InitEcoFields(Actor& a);
  public:
    int TemplateIndex(const char* type) const;
  private:
    // mobileLocation: a mobile actor gets the LocationInit (cell, sub-cell centre) and, if facing >= 0,
    // the FacingInit (the mission script's Reinforcements); without it Mobile starts at cell 0,0.
    int CreateActor(int tmpl, int owner, CPos location, bool hasCenter, WPos center, int facing,
                    bool mobileLocation = false);
    void AddToWorld(int index);
    void RemoveFromWorld(int index, bool ownerChange = false);
    void RunFrameTasks();
    void RunFrameTask(FrameTask t);
    void PlayerTicks();
    void DevChangeCash(int player, long amount); // PlayerResources.ChangeCash (devmode.cpp)
    void DevPowerTick(int player);     // PowerManager.Tick's wasHackEnabled handling (devmode.cpp)
    bool DevAllTech(int player) const { return players_[size_t(player)].devAllTech; }
    bool DevFastBuild(int player) const { return players_[size_t(player)].devFastBuild; }
    void QueueTick(int player, int queue);
    void ItemTick(int player, int queue, ProductionItem& item);
    int BuildTime(int player, int queue, const EcoQueueItemInfo& item) const;
    bool ItemBuildable(int player, const EcoQueueItemInfo& item) const;
    bool HasPrerequisite(int player, const std::string& token) const;
  public:
    const EcoQueueItemInfo* QueueItemInfo(int player, int queue, int tmpl) const;
    void StartProductionIn(int player, int queue, int tmpl, int count); // ProductionQueue.ResolveOrder("StartProduction")
    void SetCash(int player, int cash) { players_[size_t(player)].cash = cash; } // PlayerResources.Cash
    bool IsBot(int player) const { return shroud_[size_t(player)].isBot; }   // Player.IsBot
    // Map.GetTerrainInfo(cell).Type (custom terrain included); NULL outside the map.
    const char* TerrainTypeAt(CPos cell) const { return InMap(cell) ? terrainNames_[terrain_[CellIndex(cell)]].c_str() : NULL; }
  private:
    // production.cpp
    struct PendingUnit { int factory, tmpl, owner, facing, delay; CPos cell; WPos spawn; std::vector<CPos> rally; std::string type; bool noExit, hasType; };
    std::vector<PendingUnit> pendingUnits_;
    void BuildUnitTask(int player, int queue, int tmpl);
    bool BuildUnit(int player, int queue, int tmpl);
    bool CanUseExit(Actor& factory, int tmpl, const EcoExit& exit);
    bool Produce(int factory, int tmpl, const char* type, int player);
    // supportpower.cpp: SupportPowerManager
    const EcoInfo::SupportPowerDef& PowerDef(const EcoPlayer::PowerInstance& p) const;
    bool PowerDisabled(int player, const EcoPlayer::PowerInstance& p) const;
    bool PowerPaused(const Actor& a, const EcoInfo::SupportPowerDef& d) const;
    void SupportPowersActorAdded(int index);
    void SupportPowersActorRemoved(int index);
    void SupportPowersTechUpdate(int player);
    void SupportPowersTick(int player);
    // starport.cpp: BulkProductionQueue, ProductionBulkAirdrop
    bool BulkBuildable(int player, int queue, const EcoQueueItemInfo& item) const;
    void BulkQueueTick(int player, int queue);
    bool BulkBuildUnit(int player, int queue, int tmpl);
    int BulkProducer(int player, const char* type, bool airdropOnly) const;
    void BulkDeliveryArrived(int player, int queue);
    void BulkDeliverOrder(int producer, int player, int queue);
    void BulkDeliverTask(int producer, int player, int queue);
    void BulkTransportDisposing(Actor& a);
    void BulkUnloadTask(int producer, int owner, int player, int queue, int exit);
    void DoProduction(int factory, int tmpl, const EcoExit* exit, const char* type, int player); // exit NULL: none
    void ProduceTask(int pending);
    void RepairTick(Actor& a);
    // crates (production.cpp)
    struct PendingCrate { int crate, action; };
    std::vector<PendingCrate> pendingCrates_;
    void CrateCrush(Actor& crate, Actor& collector);
    int CrateShares(const Actor& crate, const CrateAction& c, const Actor& collector);
    bool CrateCanGiveTo(const Actor& crate, const CrateAction& c, const Actor& collector);
    void CrateSuitableCells(const Actor& crate, CPos near, int locomotor, std::vector<CPos>* out);
    void CrateGiveUnits(int collector, int pending);
  public:
    bool PlayerHasPrerequisites(int player, const std::vector<std::string>& prereqs) const; // TechTree.HasPrerequisites
  private:
  public:
    // Cargo (production.cpp): Cargo.Load (scripted cargo), the transport's ReinforceWithTransport frame end
    // (Cargo.Created), UnloadCargo's helpers.
    // ProductionProperties.Produce's WaitFor condition (the script's actor.Produce): true once produced.
    bool ScriptProduce(int factory, int tmpl);
    void CargoLoad(int transport, int passenger);
    void QueueCargoInit(int transport);
    bool CargoCanUnload(Actor& transport);
    void CargoAdjacentCells(const Actor& transport, std::vector<CPos>* out) const;
    int CargoUnload(Actor& transport); // Cargo.Unload(self): the last passenger
    void QueueUnloaded(int passenger, CPos cell, int sub, WPos spawn);
    bool AtLandAltitude(const Actor& a) const { return a.pos.z == LandAltitude(a); }
    const EcoInfo& TemplateEco(int tmpl) const { return ecoInfo_[size_t(templateEcoBase_ + tmpl)]; }
    bool HasActorCapacity(size_t n) const { return actors_.size() + n <= actors_.capacity() && combat_.size() + n <= combat_.capacity(); }
    int CreateTemplateActor(int tmpl, int owner, CPos location, bool hasCenter, WPos center, int facing)
    {
        return CreateActor(tmpl, owner, location, hasCenter, center, facing);
    }
  private:
    void RefundItem(int player, ProductionItem& item);
    bool TakeCash(int player, int amount);
    void GiveResources(int player, int amount);
    int PowerState(int player) const; // 0 normal, 1 low, 2 critical
    void PowerUpdateActor(Actor& a);
    void PowerRemoveActor(Actor& a);
    int ProducerCount(int player, const char* type) const;
    void DoPlaceBuilding(int player, int tmpl, CPos topLeft);
    bool CanPlaceBuildingAt(int tmpl, CPos topLeft, int toIgnore = -1) const; // [World.CanPlaceBuilding]
    bool IsCellBuildable(int tmpl, CPos cell, int toIgnore = -1) const;      // [BuildingUtils.IsCellBuildable]
    void LineBuildPlace(int player, int tmpl, CPos topLeft);    // [PlaceBuilding.ResolveOrder "LineBuild"]
    bool IsCloseEnoughToBase(int player, int tmpl, CPos topLeft) const;
    bool AnyBuildingAt(CPos cell, int except) const;
    void BuildingAddedToWorld(Actor& a);
    void SetCustomTerrain(CPos cell, int index);
    void BuildPathFinders();                                    // [PathFinder.WorldLoaded]
    void PathCellUpdated(CPos cell);                            // [ActorMap.CellUpdated -> HierarchicalPathFinder]
    bool CellBlocksPath(const Locomotor& loco, CPos cell, std::vector<uint32_t>* ids) const;
    void BuildingTick(Actor& a);
    void KillsSelfTick(Actor& a);
    // edge: the Fly target cell when the draw already happened (a load delivery), NULL: draw it now.
    // loadCarrier / loadCargo: the pack's records of a load delivery (else both are created).
    void DoDelivery(int refinery, const CPos* edge = NULL, int loadCarrier = -1, int loadCargo = -1);
    // A map refinery's FreeActorWithDelivery, run in its constructor while the map loaded (ECO3).
    struct LoadDelivery { int refinery; uint32_t carrierId, cargoId; CPos edge; };
    std::vector<LoadDelivery> loadDeliveries_;
    void AircraftTick(Actor& a);
    void BloomTick(Actor& a);

    // ---- plan P9 (creeps.cpp)
    struct CreepInfo // the "creeps" CRP1 record (map actors, then templates: indexed like ecoInfo_)
    {
        bool spawner;
        std::vector<std::string> spawnerTypes;
        bool attracts;
        int intensity;
        std::vector<int> awRange, awFalloff;
        bool worm;
        int wanderRadius, reduceDelay, minMoveDelay, maxMoveDelay, rescan, maxSearch, ignoreNoise, chanceToDisappear;
        int bloomSpawn, bloomSpawnProbability;
        std::vector<int> ksDelay;
    };
    struct SpawnManager // ActorSpawnManager
    {
        bool present, enabled;
        int minimum, maximum, initialDelay, spawnCountdown, actorsPresent;
        std::vector<int> interval, actors;
        int owner;
        std::vector<std::string> types;
    };
    struct CreepEffect // FireProjectilesEffect (kind 0) / Bullet (kind 1) / Missile (kind 2, engine/missile.cpp) / SonicBlast (3) / NukeLaunch (4)
    {
        // NukeLaunch (source / target: the ascent; delay: the launch delay; length: FlightDelay = impactDelay)
        WPos descendSource, descendTarget;
        int turn, trailTicks, nukeInfo; // nukeInfo: the palace's combat record
        bool detonated;
        uint32_t seq;
        int kind;
        bool removed;
        int firedBy, weapon;
        WPos source;
        std::vector<WPos> stack; // FireProjectilesEffect: passive targets, popped from the back
        int delay, delayInfo;
        WPos target;
        int ticks, length;
        WPos pos, lastPos;       // Bullet (lastPos: the blocking check, CMB6)
        int angle, speed, remainingBounces;
        std::vector<int> damageModifiers; // ProjectileArgs.DamageModifiers (an armament's firepower; empty: 100%)
        // Missile (Projectiles/Missile.cs; pos / lastPos / source / speed above): its state
        SimTarget guided;          // ProjectileArgs.GuidedTarget
        WPos targetPosition;
        WVec offset, tarVel, predVel, velocity;
        int state;                 // 0 Freefall, 1 Homing, 2 Hitting
        int hFacing, vFacing, loopRadius, distanceCovered, rangeLimit;
        bool lockOn, targetPassedBy, allowPassBy;
    };
    // Bullet's constructor; inaccuracyModifiers: ProjectileArgs.InaccuracyModifiers (NULL: none)
    CreepEffect MakeBullet(int weapon, int firedBy, WPos source, WPos passiveTarget, const std::vector<int>* inaccuracyModifiers = NULL);
    bool TickBullet(CreepEffect& b, WPos* impact);                                   // Bullet.Tick: explodes
    WVec ProjectileInaccuracy(const Weapon& w, WPos source, WPos passiveTarget, const std::vector<int>* inaccuracyModifiers);
    CreepEffect MakeSonicBlast(int weapon, int firedBy, WPos source, WPos passiveTarget, const std::vector<int>* inaccuracyModifiers);
    void TickSonicBlast(CreepEffect& b);
  public:
    void NukeActivate(int actor, WPos target);                   // [NukePower.Activate] (ActivateNukePower)
    int GrantRevealCondition(int actor, const char* condition, int duration); // [ExternalCondition.GrantCondition] -1: none
    bool HasAutoTarget(const Actor& a) const { return CombatOf(a).hasAutoTarget; } // [AutoTarget] present (Lua Stance)
    bool HasNuke(const Actor& a) const { return CombatOf(a).nuke; }
    bool HasAirstrike(const Actor& a) const { return CombatOf(a).airstrike; }
    void SendAirstrike(int actor, WPos target, int facing, std::vector<int>* aircraft); // [AirstrikePower.SendAirstrike] facing -1: random
    // A projectile's SourceActor: an actor index, -1 none, or -2 - player for a player actor (the Death Hand's
    // NukeLaunch fires with firedBy.PlayerActor, which the native world has no actor for).
    static int PlayerActorSource(int player) { return -2 - player; }
    int SourceOwner(int firedBy) const { return firedBy >= 0 ? actors_[size_t(firedBy)].ownerIndex : -2 - firedBy; }
  private:
    void TickNukeLaunch(CreepEffect& m);
    void FireCluster(const Warhead& wh, WPos pos, int firedBy, const std::vector<int>& modifiers);
    void ChangeOwnerImpact(const Warhead& wh, WPos pos, int firedBy);       // [ChangeOwnerWarhead.DoImpact]
    void GrantConditionImpact(const Warhead& wh, WPos pos, int firedBy);    // [GrantExternalConditionWarhead.DoImpact]
    bool WarheadValidAgainst(const Warhead& wh, const Actor& victim, int firedBy) const; // [Warhead.IsValidAgainst]
    void DeviatorTraitsTick(Actor& a); // ExternalCondition.Tick (the captured tokens), TemporaryOwnerManager.Tick
  public:
    bool Cloaked(const Actor& a) const;                        // [Cloak.Cloaked]
    bool CloakVisible(const Actor& a, int viewer) const;       // [Cloak.IsVisible]
  private:
    void CloakUncloak(Actor& a, int type);                     // [Cloak.Uncloak] when UncloakOn has the type
    void CloakTick(Actor& a);                                  // [Cloak.Tick]
    // Missile's constructor (facing: ProjectileArgs.Facing in facings 0..255) and Tick (missile.cpp)
    CreepEffect MakeMissile(int weapon, int firedBy, WPos source, WPos passiveTarget, const SimTarget& guided, int facing,
                            const std::vector<int>* inaccuracyModifiers);
    bool TickMissile(CreepEffect& m, WPos* impact);                                  // true: Explode
    int MissileHomingInner(CreepEffect& m, int relTarHorDist, int relTarHgt, int diffClfMslHgt);
    void MissileChangeSpeed(CreepEffect& m, int sign);
    WPos ClosestTargetPosition(const SimTarget& t, WPos from) const; // Target.Positions.ClosestToIgnoringPath
    bool LoadCreeps(const PackFile& pack, char* err, size_t errLen);
    const CreepInfo& CreepOf(const Actor& a) const { return creepInfo_[size_t(a.eco)]; }
    void InitCreepFields(Actor& a, bool created);
    void SpawnManagerTick();
    void BloomKill(Actor& a, int killer = -1); // killer: the damage source (-1: self, its natural end)
    void FireDeathWeapons(Actor& a, int killer);
    void WeaponImpact(int weapon, WPos pos, int firedBy, const std::vector<int>* damageModifiers = NULL);
    bool CanAddResource(CPos cell) const;
    void AddResource(CPos cell, int amount);
    void SandwormTick(Actor& a);
    void WandersTickIdle(Actor& a);
    void WormBecomingIdle(Actor& a);
    void RescanForTargets(Actor& a);
    bool AttackHasAnyValidWeapons(Actor& a, int target, bool reloadingIsInvalid);
    bool WormPathExists(const Actor& a, CPos to) const;
    void RevealOnFire(Actor& a, const SimTarget& t);
    void WormDisposing(Actor& a);
    // plan P9 part 2: damaged / destroyed buildings (creeps.cpp)
    int DamageStateOf(const Actor& a) const;
    void OverlaysDamaged(Actor& a, int damage);
    void OverlaysTick(Actor& a);
    void OverlaysAnimTick(Actor& a);
    void OverlayStart(Actor& a, size_t i);
    void OverlayPlay(Actor& a, size_t i, int state);
    void OverlayPlayThen(Actor& a, size_t i, int seq, int callback);
    void OnKilled(Actor& victim, int attacker, int damage);
    void LaunchBullet(int weapon, int firedBy, WPos source, WPos passiveTarget);
    bool AnyValidTargetsInRadius(WPos pos, int radius, int firedBy, int relationships) const;
    struct PendingProjectile { int weapon, firedBy, facing; WPos source, target; };
    std::vector<PendingProjectile> pendingProjectiles_;
    std::vector<CreepInfo> creepInfo_;
    SpawnManager spawnManager_;
    std::vector<uint8_t> insurance_;
    std::vector<CreepEffect> creepEffects_, pendingEffects_;
    struct Airstrike // AirstrikePower.SendAirstrike's closure state
    {
        int source, camera;              // the power's actor; the camera actor (-1: none yet)
        WPos target, finishEdge;         // target at cruise altitude
        std::vector<int> aircraft;       // creation order
        std::vector<WVec> spawnOffsets;
        std::vector<char> inRange;       // aircraftInRange
    };
    std::vector<Airstrike> airstrikes_;
    void AttackBomberTick(Actor& a);          // [AttackBomber.Tick]
    void AirstrikeRemoveCamera(Airstrike& s); // [AirstrikePower.RemoveCamera]
    void AirstrikeRemoved(Actor& a);          // [AttackBomber.OnRemovedFromWorld] handler
    int DistanceToEdge(WPos pos, const WVec& dir) const; // [Map.DistanceToEdge]
    void BodyAnimTick(Actor& a);
    void WriteEconomyTrace(FILE* f) const;

    // ---- the rest of a mission (units.cpp)
    bool LoadUnits(const PackFile& pack, char* err, size_t errLen);
    void InitUnitFields(Actor& a, bool created);
    const std::vector<int>& UnitModifiers(const Actor& a, int kind) const;
    void GiveExperience(Actor& a, int amount);
    void GivesExperienceKilled(Actor& victim, int attacker);
    void ChangesHealthTick(Actor& a);
    void ChangesHealthDamaged(Actor& a, int damage);
    bool DeathTraitEnabled(const Actor& a, int table) const;
    void SpawnOnKilled(Actor& victim, int attacker, size_t fpod);
    void QueueDeathSpawns(int victim);
    void ConcreteAdded(CPos cell);
    void HitTile(WPos pos, int damage);
    void WriteUnitsTrace(FILE* f) const;
    void SetCrushableFlags(const Actor& a);
    void ScriptTickIdle(Actor& a);
    uint64_t CrushablePlayers(const Actor& a, uint32_t crushes) const;     // [ICrushable.CrushableBy(self, crushClasses)]
    bool CrushableBy(const Actor& a, int crusherOwner, uint32_t crushes) const; // [ICrushable.CrushableBy(self, crusher, ..)]
  public:
    void MobileCrush(Actor& self, bool onCrush);                            // [Mobile.FinishedMoving / EnteringCell]
    void HuskCrush(Actor& self);                                            // [DragAndCrush.OnFirstRun]
    void AircraftTickIdle(Actor& a) { if (script_) ScriptTickIdle(a); }     // [FlyIdle's INotifyIdle.TickIdle]
    bool SharesCell(const Actor& a) const { return locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)].sharesCell; }
    int FreeSubCell(CPos cell, int preferred, int self) const;              // [ActorMap.FreeSubCell(cell, preferred, a => a != self)]
  private:
    void CrushActor(Actor& victim, Actor& crusher);                         // [Crushable.OnCrush]
    struct PendingSpawn { int victim, spawn, attacker; };
    std::vector<PendingSpawn> pendingSpawns_;
    std::vector<UnitInfo> unitInfo_;
    int concreteMax_;
    std::vector<int> concreteStrength_;
    mutable std::vector<int> tracedConcrete_;
    bool InMap(CPos c) const { return c.X() >= 0 && c.Y() >= 0 && c.X() < mapW_ && c.Y() < mapH_; }
    size_t CellIndex(CPos c) const { return size_t(c.Y()) * mapW_ + c.X(); }

    std::vector<EcoInfo> ecoInfo_;          // map actors, then templates
    std::vector<std::string> templateNames_;
    std::vector<std::string> unexported_;   // ECO5: producible types without a template (ordering one aborts)
    std::vector<int> templateMobileType_;   // per template, -1: not mobile
    int templateEcoBase_, templateCombatBase_;
    std::vector<EcoPlayer> players_;
    std::vector<std::string> playerNames_;
    uint32_t nextActorId_;
    // ---- skirmish (skirmishworld.cpp)
    struct SkFaction { std::string name; bool selectable; std::vector<std::string> random; };
    struct SkStartClass
    {
        std::string cls, base;
        std::vector<std::string> factions, support;
        int offX, offY, baseFacing, supportFacing, inner, outer;
    };
    struct SkTypeRule { std::string name; int flags, lostAction; std::vector<std::string> deathTypes; std::string owner; };
    struct SkInfo
    {
        std::vector<std::string> playable;
        std::vector<std::pair<std::string, std::string> > nonPlayable;
        int worldOwner;                    // index into nonPlayable (OwnsWorld)
        // CrateSpawner
        bool hasCrates, cratesDefault;
        int crateMin, crateMax, crateInterval, crateInitialDelay, crateWaterChance, crateDuration;
        std::vector<std::string> crateValidGround, crateActors;
        std::vector<int> crateShares;
        std::vector<SkFaction> factions;
        std::vector<CPos> spawns;
        bool separateTeamSpawns, shortGame, explored, fog, creeps, cheats;
        int exploreRange, defaultCash;
        std::string defaultClass, techLevel;
        std::vector<SkStartClass> classes;
        std::vector<std::pair<std::string, std::vector<std::string> > > playerPrereq, techLevels, prereqCheckboxes; // checkboxes: id -> prerequisites
        std::vector<bool> prereqCheckboxDefault;
        std::vector<SkTypeRule> typeRules;
        int draws;
        uint32_t firstFreeId;
        std::vector<std::pair<int, std::string> > variants;
    };
    SkInfo sk_;
    bool skActive_ = false, skGameOver_ = false, skShortGame_ = false, skAnySpectating_ = false, skExplored_ = false, skCratesEnabled_ = false;
    int skCrateTicks_ = 0, skCrates_ = 0;
    uint64_t skCrateGround_ = 0;
    void SkCrateSpawnerTick();
    void SkCrateSpawn();
    std::vector<int> skFaction_, skSpawn_, skWin_, skObjective_, skTeam_;
    std::vector<uint8_t> skHasObjective_, skSpectating_, skCombatant_, skOthersKnown_;
    std::vector<std::vector<int> > skOthers_;
    std::vector<std::vector<int> > skVariant_; // per template: its variant per faction (-1)
    bool LoadSkirmishInfo(const PackFile& pack, char* err, size_t errLen);
    int SkResolveFaction(const std::string& name, bool requireSelectable, MersenneTwister& rng) const;
    int SkTypeFlags(const Actor& a) const;
    void SkirmishVictoryTick(int player);
    bool NoFog(int player) const { return shroud_[size_t(player)].disabled || shroud_[size_t(player)].fogOff; } // !Shroud.FogEnabled
    void SkirmishOwnerLost(int player);
    void SkMarkFailed(int player);
    void SkMarkCompleted(int player);
    void WriteSkirmishTrace(FILE* f) const;
    int ResolveVariant(int tmpl, int owner) const;
    std::vector<std::string> combatNames_;
    std::vector<std::string> terrainNames_;
    std::vector<uint8_t> baseTerrain_, customTerrain_; // 255: no custom terrain
    std::vector<std::vector<LocoTerrain> > locoTerrain_;
    std::vector<CPos> edgeCells_;
    std::string resourceName_;
    int resourceValue_, resourceMaxDensity_, resourceTerrain_;
    uint64_t resourceAllowed_;
    std::vector<uint8_t> resources_;
    mutable std::vector<uint8_t> tracedResources_;
    mutable bool tracedResourcesValid_;
    std::vector<std::vector<int> > buildingInfluence_; // per cell: building actor indices
    std::vector<FrameTask> frameTasks_;
    // ---- shroud / fog (engine/shroud.cpp)
    struct PlayerShroud
    {
        std::string name;
        bool isBot;
        bool playable;                     // Player.Playable (shroud entry v6; v5: !isBot)
        bool disabled;                     // Shroud.Disabled (DeveloperMode DevVisibility / DevAll: devmode.cpp)
        bool fogOff;                       // the lobby's fog option off: !Shroud.FogEnabled without Disabled (skirmishworld.cpp)
        std::vector<int16_t> visibleCount; // per cell (mapW * mapH)
        std::vector<uint8_t> explored;
        std::vector<uint8_t> resolved;     // Shroud.resolvedType: 0 shroud, 1 fog, 2 visible
        std::vector<CPos> changes;
    };
    struct Reveal // per actor: RevealsShroud + default visibility (the "shroud" entry) and state
    {
        bool reveals;
        int range, minRange, threshold, type, relationships;
        int altRange;                 // RevealsShroud@lowpower's Range (-1: none), used while altActive
        bool altActive;
        bool airPair;                 // v5 carryall: range while !airborne, altRange while airborne && !cruising
        int airState;                 // its cached state (0 ground, 1 airborne, 2 cruising)
        bool extGated;                // SHR2: RequiresCondition = an ExternalCondition (altRange 0 while no token)
        std::string extCondition;
        int extPermanent;             // ExternalCondition's permanent tokens
        std::vector<int> extExpiries; // its timed tokens' Expires (ascending)
        bool rangeCached;             // AffectsShroud.cachedRange was set by a Tick (false: WDist.Zero)
        bool onDeath;                 // RevealOnDeath
        int deathDuration, deathRadius, deathRelationships;
        bool onFire;                  // RevealOnFire (plan P9: the sandworm)
        int fireDuration, fireRadius, fireRelationships;
        int visibility; // 0 always visible, 1 HiddenUnderFog, 2 FrozenUnderFog
        int visRelationships, visType;
        std::vector<CPos> footprint;  // FrozenUnderFog
        std::vector<int> cells;       // the source's cells (indices), added to the players in addedTo
        uint32_t addedTo;
        WPos cachedPos;
        CPos cachedLocation;
    };
    static int RevealRangeNow(const Reveal& v);
    struct Frozen // FrozenActor, one per (FrozenUnderFog actor, player)
    {
        bool visible, removed;
        int owner;   // -1: never seen or invalidated (IsValid false)
        int hp;
        uint32_t targetTypes;
        WPos center;
        std::vector<WPos> positions;
    };
    void AddShroudSources(Actor& a);       // [AffectsShroud.AddedToWorld / UpdateShroudCells]
    void RemoveShroudSources(Actor& a);    // [AffectsShroud.RemovedFromWorld]
    void ShroudActorCreated(Actor& a, int tmpl, CPos location); // plan P6: runtime actors (economy.cpp)
    void ShroudAddedToWorld(Actor& a);
    void ShroudRemovedFromWorld(Actor& a);
    void ShroudRefreshFrozen(const Actor& a);
    void ShroudOwnerChanged(const Actor& a, int oldOwner); // [FrozenUnderFog.OnOwnerChanged]
    void ShroudCenterPositionChanged(Actor& a);
    void ShroudMovementStopped(Actor& a);
    void ShroudRevealTick(Actor& a);
    void ShroudTick();                     // the player actors' Shroud + FrozenActorLayer ticks
    void ShroudActorKilled(const Actor& a); // RevealOnDeath's frame-end task (adds the effect)
    struct RevealEffect
    {
        uint32_t seq;
        WPos pos;
        int owner, radius, relationships, duration, ticks;
        std::vector<int> cells;
        uint32_t addedTo;
    };
    std::vector<RevealEffect> revealEffects_;
    int revealTokens_ = 0;
    void ProjectedCellsInRange(WPos pos, int minRange, int maxRange, std::vector<int>* out) const;
    const Frozen* FrozenOf(int player, int actor) const;
    const Frozen& FrozenAt(const SimTarget& t) const { return frozen_[size_t(t.actor) * shroud_.size() + size_t(t.viewer)]; }
    // Target.Positions for actor / frozen targets (NULL: the CenterPosition alone).
    const std::vector<WPos>* TargetPositions(const SimTarget& t) const;
    // WeaponInfo.IsValidAgainst(target, world, firedBy) for actor / frozen targets.
    bool WeaponValidAgainstTarget(const Actor& a, const Weapon& w, const SimTarget& t) const;
    bool HiddenUnderFogVisible(const Actor& a, int player) const;
    std::vector<PlayerShroud> shroud_;
    std::vector<Reveal> reveal_; // one per actor: an actor added after Load needs its entry + AddShroudSources
    std::vector<Reveal> templateReveal_; // per economy template (footprints relative to cell 0,0)
    std::vector<Frozen> frozen_; // [actor * PlayerCount() + player], only for FrozenUnderFog actors

    // ---- spatial.cpp
    struct FrozenBin { std::vector<int> slots; std::vector<int> freeList; }; // a Dictionary's entries
    void InitSpatial();
    void GrowSpatialFlags(int index);
    void MapsAddPosition(int index);
    void MapsRemovePosition(int index);
    void ActorMapTick();
    struct ProximityTrigger // ActorMap.ProximityTrigger
    {
        WPos pos;
        int range;
        int minRow, maxRow, minCol, maxCol; // BinsInBox(TopLeft, BottomRight)
        bool inBins, dirty;
        std::vector<int> current;           // currentActors (HashSet: insertion order)
        int entryRef, exitRef;
        int id;                             // ActorMap.nextTriggerId (shared with the cell triggers)
    };
    std::vector<ProximityTrigger> proxTriggers_; // the Dictionary: never shrinks
    struct CellTrigger // ActorMap.CellTrigger (Atreides 05: Trigger.OnEnteredFootprint)
    {
        std::vector<CPos> footprint;
        bool dirty, influencing;            // influencing: still in cellTriggerInfluence (RemoveCellTrigger)
        std::vector<int> current;
        int entryRef, exitRef, id;
    };
    std::vector<CellTrigger> cellTriggers_; // the Dictionary: never shrinks
    int nextTriggerId_;
    void CellTriggersDirty();
    void CellTriggerTick();
    void ProximityDirtyBin(int row, int col);
    void ProximityTick();
    void FrozenBounds(int actor, int* l, int* t, int* r, int* b) const;
    void FrozenBinRange(int l, int t, int r, int b, int* minRow, int* maxRow, int* minCol, int* maxCol) const;
    void FrozenPartitionAdd(int player, int actor);
    void FrozenPartitionRemove(int player, int actor);
    int binCols_, binRows_, fbCols_, fbRows_;
    std::vector<std::vector<int> > posBins_;
    std::vector<int> binAdd_;
    std::vector<uint8_t> binAddFlag_, binRemoveFlag_;
    bool binRemoveAny_;
    std::vector<std::vector<FrozenBin> > frozenBins_; // [player][bin]

    int mapW_, mapH_;
    int bounds_[4];
    bool InShroudBounds(CPos cell) const; // Map.Contains(PPos) (the flat map: the bounds)
    std::vector<uint8_t> terrain_;
    int heuristicWeight_;
    int subCellCount_;
    int defaultSubCell_;
    std::vector<WVec> subCellOffsets_;
    int largestActorRadius_;
    int largestBlockingRadius_; // ActorMap.LargestBlockingActorRadius (CMB6)
    int worldTick_;
    std::vector<Locomotor> locomotors_;
    std::vector<MobileType> mobileTypes_;
    std::vector<Actor> actors_;
    std::vector<CombatInfo> combat_;
    std::vector<Weapon> weapons_;
    std::vector<SoundEvent> soundEvents_; // write only; capped (kMaxSoundEvents), reserved once
    // gaps-sim: CreateEffectWarhead.DoImpact's validity (IsValidAgainst of the actors at the impact, else the terrain), evaluated where
    // the warhead sits in the weapon's warhead order (WeaponImpact / TickInstantHit): ImpactEffectNote at the start of each warhead,
    // ImpactEffectPatch writes the mask into the events the impact emitted.
    bool LoadImpactFilters(const PackFile& pack);
    bool ImpactIsValid(const Weapon::EffectFilter& f, WPos pos, int firedBy, int owner);
    void ImpactEffectNote(const Weapon& w, size_t warhead, WPos pos, int firedBy, uint32_t* mask);
    void ImpactEffectPatch(const Weapon& w, size_t soundIndex, size_t fxIndex, uint32_t mask);
    void EmitSound(int kind, int weapon, WPos pos);
    std::vector<ImpactFx> impactFx_;      // package B: write only, capped (256), cleared by Tick
    size_t impactEnd_ = 0;                // gaps-sim: impactFx_.size() at the end of the last Tick (what follows came from orders)
    int impactPreExplosions_ = 0;         // gaps-sim: the valid explosion warheads of those (the trace's "I" line adds them)
    int ImpactExplosionCount(size_t from) const;
    void EmitImpactFx(int weapon, WPos pos, int firedBy)
    {
        if (impactFx_.capacity() < 256)
            impactFx_.reserve(256);
        if (impactFx_.size() >= 256)
            return;
        ImpactFx e = { weapon, SourceOwner(firedBy), pos, 0xFFFFFFFFu };
        impactFx_.push_back(e);
    }
    std::vector<InstantHit> effects_;
    ActorMap map_;
    World world_;
    MersenneTwister sharedRandom_;

    // ---- the campaign bot (engine/bot.cpp, "bot" BOT2): ModularBot + BaseBuilderBotModule
  public:
    // Transforms.DeployTransform: TransformProperties.Deploy (the script's actor.Deploy(), 03b's HarvesterDebris;
    // queued) or the "DeployTransform" order (the mcv, not queued): queues the Transform activity; at its frame end
    // the actor is replaced by its IntoActor (production.cpp). False: no Transforms. A non-queued order where the
    // building does not fit (CanDeployTransform false) would issue ClearBlockersOrders: not ported (SimAbort) --
    // the UI shows the deploy-blocked cursor and does not send it.
    bool DeployTransform(int index, bool queued = true);
    bool CanDeployTransform(int index) const;   // [Transforms.CanDeploy]: World.CanPlaceBuilding ignoring the actor
    void TransformTask(int index);
    enum { BODY_MAKE = 3 }; // a body PlayThen of WithMakeAnimation (harvest.cpp: 1 dock, 2 undock)
    // World.Add order of every effect (script DelayedAction / SpawnActorEffect, Bullets, InstantHits,
    // RevealShroudEffects): World.Tick's effect pass ticks them in it.
    uint32_t NextEffectSeq() { return ++effectSeq_; }
  private:
    uint32_t effectSeq_;
    void TickEffectPass();
    void TickCreepEffect(size_t i);
    bool TickRevealEffect(size_t i); // true: done (removed at the frame end)
  public:
    // PlayerConditionProperties.GrantCondition(condition): ExternalCondition on the player actor; a bot
    // module requiring it is enabled (TraitEnabled). Returns the token, -1 if no such condition.
    int GrantPlayerCondition(int player, const char* condition);
    // ProductionQueue.ResolveOrder "CancelProduction" on the player actor (every queue: the last item of
    // `type`, refunded), `count` times.
    void CancelProduction(int player, const char* type, int count);
    // The bot's orders (ModularBot.QueueOrder -> World.IssueOrder) take effect like the UI's: an order
    // issued during the tick that made WorldTick() == k runs at OrderTick(k). OrderFile::Apply runs them
    // per issue tick before the order file's own (OpenRA's order of issue); Tick() runs any left over.
    void ApplyBotOrders(long tick, long issuedUpTo);
  private:
    // .NET HashSet<Actor> enumeration order (ActorIndex): insertion order with freed slots reused LIFO.
    struct DotNetSet
    {
        std::vector<int> entries; // -1: free
        std::vector<int> freeList;
        void Add(int v);
        void Remove(int v);
    };
    struct BotModuleInfo
    {
        std::string condition;
        std::vector<std::string> categories; // BuildingQueues, then DefenseQueues
        std::vector<std::string> conyards, refineries, powers, productions, techs, silos, defenses;
        int minBaseRadius, maxBaseRadius, minExcessPower, maxExcessPower, excessPowerIncrement, excessPowerThreshold;
        int initialRefineries, additionalRefineries, inactiveDelay, activeDelay, randomBonusDelay, maxFailed;
        int maxResourceCells, newProductionCash, newProductionChance, rallyScanRadius, minCash, rallyInterval;
        int resourceInterval, tolerateOnCash;
        std::vector<int> expansionTolerate, forceExpansionTolerate;
        std::vector<std::pair<std::string, int> > fractions, limits;
    };
    struct BotBuilder // BaseBuilderQueueManager
    {
        int waitTicks, failCount;
        bool hasKeepsFailing;
        std::string lastFailed;
    };
    struct BotOrder { int kind; int player; int actor; int tmpl; CPos cell; long issued; };
    struct BotState
    {
        bool enabled, firstTick;
        int assignTicks, resourceTicks;
        std::vector<int> rallyStack;
        bool hasResourceCenter;
        CPos resourceCenter;
        std::vector<std::pair<int, int> > beingProduced; // template, count
        DotNetSet refineries, powers, conyards, productions;
        std::vector<BotBuilder> builders;
        int currentBuilder;
        std::vector<BotOrder> queued; // ModularBot.orders
    };
    struct BotBuildingInfo { int power; bool unsupported; };
    bool LoadBot(const PackFile& pack, char* err, size_t errLen);
    void BotTick(int player);                         // ModularBot.Tick
    void BaseBuilderTick(int player);                 // BaseBuilderBotModule.BotTick
    void BuilderTick(int player, int builder);        // BaseBuilderQueueManager.Tick
    bool BuilderTickQueue(int player, int builder, int queueOwner, int queue, const std::vector<int>& buildings, bool* queuedThisTick);
    int ChooseBuildingToBuild(int player, int builder, int queue, const std::vector<int>& buildings, int minExcessPower);
    bool ChooseBuildLocation(int player, int builder, int tmpl, bool refinery, CPos* out);
    bool BotFindPos(int player, int tmpl, CPos center, CPos target, int minRange, int maxRange, CPos* out);
    void BotSetRallyPoint(int player, int actor);
    bool BotRallyPointValid(const Actor& producer, CPos cell, const std::vector<int>& locomotors) const;
    bool BotCellBuildable(const EcoInfo& e, CPos cell) const; // World.IsCellBuildable(cell, null, bi)
    void BotIndexAdded(int index);                    // ActorIndex: World.ActorAdded / ActorRemoved
    void BotIndexRemoved(int index);
    bool BotNameIn(const std::vector<std::string>& v, const Actor& a) const;
    int BotPower(int tmpl) const;                     // the EnabledByDefault Power sum of a building type
    int BotRandomBaseCenter(int player, CPos* out);   // GetRandomBaseCenter
    void BotQueue(int player, int kind, int actor, int tmpl, CPos cell);
    enum { BOT_START = 1, BOT_PLACE = 2, BOT_CANCEL = 3, BOT_RALLY = 4 };
    std::vector<uint8_t> botPlayers_;                 // Player.IsBot with an active ModularBot
    std::vector<BotModuleInfo> botModules_;           // shortcut: one module per condition, all players share them
    std::vector<BotState> bots_;                      // per (player, module): BotSlot
    std::vector<std::vector<BotOrder> > botQueued_;   // per player: ModularBot.orders
    std::vector<char> botResourceMapTicked_;          // per player: ResourceMapBotModule's first tick done
    int botCur_ = 0;                                  // the module BaseBuilderTick runs (several can be enabled)
    size_t BotSlot(int player) const { return size_t(player) * (botModules_.empty() ? 1 : botModules_.size()) + size_t(botCur_); }
    std::vector<std::pair<std::string, BotBuildingInfo> > botBuildings_;
    std::vector<BotOrder> botIssued_;                 // World.IssueOrder'ed, waiting for their net frame
    int conditionTokens_;
    int resourceMapInterval_;                         // ResourceMapBotModule.UpdateResourceMapInverval (-1: none)
    bool resourcesValuable_;   // BOT2: false when the ResourceMapModule values no resource type (d2k: "spice" vs "Spice")
    MersenneTwister botRandom_;                       // World.LocalRandom of the bot modules (harness: BotTickSwap)
};

} // namespace openra_port

#endif
