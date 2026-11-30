// engine/simworld.h -- the mission's simulation: OpenRA's world at tick 0 (PackBuilder "world",
// "pathing" and "combat" entries, exported from the real OpenRA world) plus the ported traits and
// activities, ticked as OpenRA's World.Tick does (actors in ActorID order: activities and idle
// notifications; then every ITick trait, actor by actor; then effects; then frame-end tasks).
//
// Ported traits (only the parts the 01a parity run exercises; each function cites its C# file):
//   Mobile (sub-cells, influence, movement types, speed), Health, AutoTarget, AttackFrontal /
//   AttackBase, Armament, InstantHit, SpreadDamage, TakeCover, TerrainModifiesDamage,
//   WithInfantryBody + its Animation (both draw from World.SharedRandom).
//
// Parity reference: native/tests/world/csharp (OpenRA.WorldHarness) -- same order file, same trace
// format; native/tests/world/compare_world.py reports the first divergence.
#ifndef OPENRA_NATIVE_ENGINE_SIMWORLD_H
#define OPENRA_NATIVE_ENGINE_SIMWORLD_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "activity.h"
#include "actormap.h"
#include "hpf.h"
#include "moveact.h"
#include "pack.h"
#include "random.h"
#include "wmath.h"

namespace openra_port {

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
    bool disposing;

    // AutoTarget
    int stance;
    int nextScanTime;

    // Armament (one per actor, see the combat entry)
    int fireDelay, burst, ticksSinceLastShot, currentBarrel;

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
    // An "Attack" (or "ForceAttack") order for the map actor `mapName` on the actor at index
    // `target` (AttackBase.ResolveOrder). False if there is no such map actor.
    bool IssueAttack(const char* mapName, int target, bool forceAttack);
    // The same orders for the actor at `index` (the UI's handle; actors without a map name too).
    bool IssueMoveAt(int index, CPos cell);
    bool IssueAttackAt(int index, int target, bool forceAttack);
    // Health.MaxHP of an actor (0: no health).
    int MaxHp(const Actor& a) const;
    // Index of the map actor `name` (map.yaml key), -1 if none.
    int FindMapActor(const char* name) const;
    // PathFinder.FindPathToTargetCell(actor, [Mobile.ToCell], target, check) as Move calls it
    // (lane bias on). False if `actorId` is not a mobile actor.
    bool FindPath(uint32_t actorId, CPos target, BlockedByActor check, CPos* source, std::vector<CPos>* path);
    void Tick();
    // OpenRA.WorldHarness trace lines for the tick just run ("T <tick> - <SharedRandom draws>": no
    // sync hash yet).
    void WriteTrace(FILE* f, int tick) const;

    int MapWidth() const { return mapW_; }
    // The map's Bounds origin in cells: world px (x,y) - origin * TileSize is the pack's view space.
    int BoundsX() const { return bounds_[0]; }
    int BoundsY() const { return bounds_[1]; }
    int MapHeight() const { return mapH_; }

    const std::vector<Actor>& Actors() const { return actors_; }

    // ---- the simulation API the activities use (C# member they port in brackets) ----
    enum { SUBCELL_INVALID = 255, SUBCELL_ANY = 254, SUBCELL_FULL = 0 };
    enum { MOVE_INPROGRESS = 0, MOVE_REACHED = 1, MOVE_BLOCKED = 2, MOVE_CANCELED = 3 };
    enum { MT_HORIZONTAL = 1, MT_VERTICAL = 2, MT_TURN = 4 };
    enum { ANIM_NONE = 0, ANIM_STAND = 1 };

    int WorldTick() const { return worldTick_; }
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
    bool CanStayInCell(CPos cell) const;                                    // [Mobile.CanStayInCell]
    int MovementSpeedForCell(const Actor& a, CPos cell) const;              // [Mobile.MovementSpeedForCell]
    CPos NearestMoveableCell(Actor& a, CPos target);                        // [Mobile.NearestMoveableCell]
    bool GetAdjacentEnterableCell(Actor& a, CPos* out);                     // [Mobile.GetAdjacentEnterableCell]
    std::vector<CPos> FindPathToTargetCell(Actor& a, CPos source, CPos target, BlockedByActor check, bool laneBias);
    std::vector<CPos> FindPathToTargetCells(Actor& a, CPos source, const std::vector<CPos>& targets, BlockedByActor check);
    void FindTilesInAnnulus(CPos center, int minRange, int maxRange, std::vector<CPos>* out) const;

    // Targets
    bool TargetValid(const SimTarget& t) const;              // [Target.Type != Invalid]
    bool TargetValidFor(const SimTarget& t) const;           // [Target.IsValidFor]
    WPos TargetCenter(const SimTarget& t) const;             // [Target.CenterPosition]
    bool TargetInRange(const SimTarget& t, WPos origin, int range) const; // [Target.IsInRange]

    // AttackFrontal / Armament
    bool HasAttack(const Actor& a) const;
    bool ArmamentValidFor(const Actor& a, const SimTarget& t, bool forceAttack) const; // [ChooseArmamentsForTarget].Any
    int ArmamentMaxRange(const Actor& a) const;
    int ArmamentMinRange(const Actor& a) const;
    int MaxRangeVersusTarget(const Actor& a, const SimTarget& t) const;     // [GetMaximumRangeVersusTarget]
    bool TargetInFiringArc(const Actor& a, const SimTarget& t) const;
    WPos AttackTargetPosition(const Actor& a, const SimTarget& t) const;    // [AttackBase.GetTargetPosition]
    WAngle FacingTolerance(const Actor& a) const;
    void CheckFire(Actor& a, const SimTarget& t);                           // [Armament.CheckFire]
    void SetAiming(Actor& a, bool aiming) { a.isAiming = aiming; }
    bool CanInteractWithGroundLayer(const Actor& a) const { (void)a; return true; }

    void QueueActivity(Actor& a, bool queued, Activity* act); // [Actor.QueueActivity]
    template <class T> T* Own(Actor& a, T* act) { a.activities.push_back(act); return act; }

private:
    struct Locomotor
    {
        std::string name;
        std::vector<int16_t> cost;    // per cell, MovementCostForCell
        std::vector<uint16_t> speed;  // per cell, terrain speed percent
        int16_t cheapestCost;         // min TerrainSpeeds cost ("pathing" entry)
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
        int kind; // 1 SpreadDamage, 2 none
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
        int inaccuracy, inaccuracyType;
        std::vector<Warhead> warheads;
    };
    struct CombatInfo
    {
        int maxHp;
        int hitShape; // 0 none, 1 circle, 2 other
        int hitRadius;
        std::vector<WPos> targetablePositions; // empty: CenterPosition
        int armor;
        uint32_t targetTypes;
        bool alwaysTurnInPlace;
        int quantizedFacings, cameraPitch;
        bool classicFudge;
        bool hasAutoTarget;
        bool atAllowMovement, atAllowTurning, atScanOnIdle;
        int atScanRadius, atMinScan, atMaxScan;
        std::vector<int> prioPriority, prioRelationships;
        std::vector<uint32_t> prioValid, prioInvalid;
        bool hasAttack;
        int facingTolerance;
        int weapon; // -1: no armament
        std::vector<WVec> barrels;
        int targetRelationships;
        int armFireDelay;
        bool turretIsTakeCover;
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
    };
    struct InstantHit
    {
        int firedBy;
        int weapon;
        WPos source;
        SimTarget target;
        int facing;
        bool removed;
    };

    bool LoadPathing(const PackFile& pack, char* err, size_t errLen);
    bool LoadCombat(const PackFile& pack, char* err, size_t errLen);
    void InitCtx(Actor& a);
    const CombatInfo& CombatOf(const Actor& a) const { return combat_[size_t(a.info)]; }
    const Weapon* ActorWeapon(const Actor& a) const;
    void AddInfluence(Actor& a);
    void RemoveInfluence(Actor& a);
    void SyncMapKind(Actor& a);
    int Relationship(int a, int b) const; // PlayerRelationship bits: 1 enemy, 2 neutral, 4 ally

    // Actor.Tick and the ITick traits
    void ActorTick(Actor& a);
    void TickIdle(Actor& a);
    void TraitTicks(Actor& a);
    void SweepActivities(Actor& a);

    // AutoTarget
    SimTarget ScanForTarget(Actor& a, bool allowMove, bool allowTurn);
    SimTarget ChooseTarget(Actor& a, bool allowMove, bool allowTurn);
    void AutoTargetAttack(Actor& a, const SimTarget& t, bool allowMove);
    bool AllowMove(const Actor& a) const;

    // Combat
    void FireBarrel(Actor& a, const SimTarget& t, const WVec& barrel);
    WVec MuzzleOffset(const Actor& a, const WVec& barrel) const;
    void TickInstantHit(InstantHit& p);
    void SpreadDamage(const Weapon& w, const Warhead& wh, WPos pos, int firedBy, const std::vector<int>& modifiers);
    void InflictDamage(Actor& victim, int attacker, int damage, uint32_t damageTypes);
    bool TargetTypesValid(uint32_t types, uint32_t valid, uint32_t invalid) const
    {
        return (valid & types) != 0 && (invalid & types) == 0;
    }

    // WithInfantryBody
    bool IsModifyingSequence(const Actor& a) const { return CombatOf(a).hasTakeCover && a.isProne; }
    void PlayStandAnimation(Actor& a);
    void AnimTick(Actor& a);
    void InfantryAttacking(Actor& a);

    int mapW_, mapH_;
    int bounds_[4];
    std::vector<uint8_t> terrain_;
    int heuristicWeight_;
    int subCellCount_;
    int defaultSubCell_;
    std::vector<WVec> subCellOffsets_;
    int largestActorRadius_;
    int worldTick_;
    std::vector<Locomotor> locomotors_;
    std::vector<MobileType> mobileTypes_;
    std::vector<Actor> actors_;
    std::vector<CombatInfo> combat_;
    std::vector<Weapon> weapons_;
    std::vector<InstantHit> effects_;
    std::vector<int> frameEndAttacking_; // WithInfantryBody.PreparingAttack frame-end tasks (actor indices)
    std::vector<int> frameEndDispose_;
    ActorMap map_;
    World world_;
    MersenneTwister sharedRandom_;
};

} // namespace openra_port

#endif
