// engine/units.cpp -- the rest of a whole mission (SimWorld members), from PackBuilder's "units"
// entry (D2kUnits.cs). Ported, each function citing its C# source:
//   OpenRA.Mods.D2k/Traits/World/BuildableTerrainLayer.cs (AddTile, HitTile, RemoveTile),
//   OpenRA.Mods.D2k/Warheads/DamagesConcreteWarhead.cs,
//   OpenRA.Mods.Common/Traits/GivesExperience.cs, GainsExperience.cs (+ the rank conditions'
//   Damage/Firepower/Speed/ReloadDelay/InaccuracyMultiplier, evaluated by PackBuilder per level),
//   Traits/Conditions/GrantConditionOnDamageState.cs (+ its SpeedMultiplier), Traits/ChangesHealth.cs,
//   Traits/SpawnActorOnDeath.cs (a unit killed by damage), Traits/Husk.cs (+ DragAndCrush),
//   Traits/Conditions/GrantRandomCondition.cs, Traits/Crushable.cs, Traits/Mobile.cs (CrushAction).
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "simworld.h"
#include "../script/mission.h"

namespace openra_port {

namespace {

struct UntReader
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
    std::string Str()
    {
        const int n = U8();
        if (!Need(size_t(n)))
            return std::string();
        std::string s(reinterpret_cast<const char*>(p), size_t(n));
        p += n;
        return s;
    }
};

void ReadUnitRecord(UntReader& r, SimWorld::UnitInfo& u)
{
    u.givesExp = r.S32();
    u.givesRelationships = r.U8();
    u.actorExpModifier = r.S32();
    const int levels = r.U8();
    for (int i = 0; i < levels; ++i)
        u.required.push_back(r.S32());
    u.initialExperience = r.S32();
    u.heavyStates = r.U8();
    const int states = u.heavyStates != 0 ? 2 : 1;
    u.mods.resize(size_t((levels + 1) * states * SimWorld::MOD_KINDS));
    for (size_t i = 0; i < u.mods.size() && r.ok; ++i)
    {
        const int n = r.U8();
        for (int k = 0; k < n; ++k)
            u.mods[i].push_back(r.S32());
    }
    const int nh = r.U8();
    for (int i = 0; i < nh && r.ok; ++i)
    {
        SimWorld::UnitInfo::Heal h;
        h.step = r.S32();
        h.percentageStep = r.S32();
        h.delay = r.S32();
        h.startIfBelow = r.S32();
        h.damageCooldown = r.S32();
        h.levels = uint32_t(r.S32());
        h.ticks = r.S32();
        h.damageTicks = r.S32();
        u.heals.push_back(h);
    }
    const int ns = r.U8();
    for (int i = 0; i < ns && r.ok; ++i)
    {
        SimWorld::UnitInfo::Spawn s;
        s.tmpl = r.U8();
        s.probability = r.S32();
        s.ownerType = r.U8();
        s.internalOwner = r.U8();
        s.afterDefeat = r.U8() != 0;
        s.table = r.U8();
        s.fpodBefore = r.U8();
        const int ox = r.S16(), oy = r.S16(); // UNT2: SpawnActorOnDeath.Offset
        s.offset = CVec::Make(ox, oy);
        u.spawns.push_back(s);
    }
    u.husk = r.U8() != 0;
    u.huskLocomotor = 255;
    u.randomConditions = 0;
    if (u.husk)
    {
        u.huskLocomotor = r.U8();
        u.randomConditions = r.U8();
    }
    u.crushable = r.U8() != 0;
    u.crushClasses = 0;
    u.crushedByFriendlies = false;
    u.warnProbability = 0;
    if (u.crushable)
    {
        u.crushClasses = uint32_t(r.S32());
        u.crushedByFriendlies = r.U8() != 0;
        u.warnProbability = r.S32();
    }
    u.requiresForceFire = r.U8() != 0;
    u.immobileOccupies = r.U8() != 0;
    u.occupancyCostModifier = r.S32();
    u.idleSpeed = r.S32();
    u.idleTurnSpeed = r.S16();
    // UNT3: CaptureManager / Captures / Capturable
    u.captureManager = r.U8() != 0;
    u.preventsAutoTarget = false;
    u.captureUnsupported = false;
    if (!u.captureManager)
        return;
    u.preventsAutoTarget = r.U8() != 0;
    const int nc = r.U8();
    for (int i = 0; i < nc && r.ok; ++i)
    {
        SimWorld::UnitInfo::Captures c;
        c.types = uint32_t(r.S32());
        c.relationships = r.U8();
        c.delay = r.S32();
        c.consumed = r.U8() != 0;
        u.captures.push_back(c);
    }
    const int nb = r.U8();
    for (int i = 0; i < nb && r.ok; ++i)
    {
        SimWorld::UnitInfo::Capturable c;
        c.types = uint32_t(r.S32());
        c.buildIncomplete = r.U8() != 0;
        c.cancelActivity = r.U8() != 0;
        u.capturables.push_back(c);
    }
    u.captureUnsupported = r.U8() != 0;
}

} // namespace

bool SimWorld::LoadUnits(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("units");
    std::vector<uint8_t> buf;
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_UNT3)
    {
        snprintf(err, errLen, "units entry missing (rebuild the mission pack)");
        return false;
    }
    buf.resize(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "units entry unreadable");
        return false;
    }
    UntReader r = { &buf[0], &buf[0] + buf.size(), true };
    concreteMax_ = r.S32();
    concreteStrength_.assign(size_t(mapW_) * mapH_, 0);
    const int nc = r.U16();
    for (int i = 0; i < nc && r.ok; ++i)
    {
        const int x = r.S16(), y = r.S16();
        const int32_t v = r.S32();
        if (!InMap(CPos::Make(x, y, 0)))
            r.ok = false;
        else
            concreteStrength_[CellIndex(CPos::Make(x, y, 0))] = v;
    }
    // BuildableTerrainLayer.AddTile set Map.CustomTerrain under the map buildings' concrete even where the tile is
    // concrete already (LoadEconomy only saw terrain that differs): D2kBuilding skips such cells when re-added
    for (size_t c = 0; c < concreteStrength_.size(); ++c)
        if (concreteStrength_[c] > 0 && customTerrain_[c] == 255)
            customTerrain_[c] = terrain_[c];
    tracedConcrete_.assign(concreteStrength_.size(), 0);
    const int names = r.U8();
    for (int i = 0; i < names; ++i)
        r.Str();
    const int locos = r.U8();
    if (locos != int(locomotors_.size()))
        r.ok = false;
    for (int i = 0; i < locos && r.ok; ++i)
        locomotors_[size_t(i)].crushes = uint32_t(r.S32());

    if (r.U16() != templateEcoBase_)
        r.ok = false;
    unitInfo_.resize(size_t(templateEcoBase_));
    for (size_t i = 0; i < size_t(templateEcoBase_) && r.ok; ++i)
        ReadUnitRecord(r, unitInfo_[i]);
    const int templates = r.U8();
    if (templateEcoBase_ + templates != int(ecoInfo_.size()))
        r.ok = false;
    unitInfo_.resize(ecoInfo_.size());
    for (size_t i = size_t(templateEcoBase_); i < unitInfo_.size() && r.ok; ++i)
        ReadUnitRecord(r, unitInfo_[i]);
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "units entry inconsistent");
        return false;
    }
    for (size_t i = 0; i < unitInfo_.size(); ++i)
        for (size_t k = 0; k < unitInfo_[i].spawns.size(); ++k)
            if (unitInfo_[i].spawns[k].tmpl != 255 && unitInfo_[i].spawns[k].tmpl >= int(templateNames_.size()))
            {
                snprintf(err, errLen, "units: a husk template out of range");
                return false;
            }
    // Each locomotor's blocking rules see its own Crushes (Crushable.CrushableBy per locomotor).
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        locomotors_[l].world = world_;
        locomotors_[l].world.crushes = locomotors_[l].crushes;
        locomotors_[l].world.locomotorCrushesEmpty = locomotors_[l].crushes == 0;
    }
    for (size_t i = 0; i < size_t(templateEcoBase_); ++i)
    {
        InitUnitFields(actors_[i], false);
        SetCrushableFlags(actors_[i]);
    }
    return true;
}

// ScriptTriggers.TickIdle (an aircraft's FlyIdle ticks its INotifyIdle traits)
void SimWorld::ScriptTickIdle(Actor& a)
{
    script_->OnIdle(a.index);
}

// ------------------------------------------------------------------ crushing

// ICrushable.CrushableBy(self, crushClasses): the players whose units crush `a` (Crushable.cs)
uint64_t SimWorld::CrushablePlayers(const Actor& a, uint32_t crushes) const
{
    const UnitInfo& u = UnitOf(a);
    if (!u.crushable || (u.crushClasses & crushes) == 0)
        return 0;
    if (u.crushedByFriendlies)
        return world_.allPlayersMask;
    const ::openra_port::Player& p = world_.players[a.ownerIndex];
    return world_.allPlayersMask & ~(p.allied | p.mask);
}

// ICrushable.CrushableBy(self, crusher, crushClasses) -> Crushable.CrushableInner
bool SimWorld::CrushableBy(const Actor& a, int crusherOwner, uint32_t crushes) const
{
    const UnitInfo& u = UnitOf(a);
    if (!u.crushable)
        return false;
    if (!u.crushedByFriendlies && Relationship(crusherOwner, a.ownerIndex) == 4)
        return false;
    return (u.crushClasses & crushes) != 0;
}

// The ActorMap's crushable fields of an actor (Locomotor.UpdateCellBlocking / IsBlockedBy answer
// them per locomotor, World::crushes).
void SimWorld::SetCrushableFlags(const Actor& a)
{
    const UnitInfo& u = UnitOf(a);
    if (u.crushable)
        map_.SetCrushable(a.mapSlot, u.crushClasses, u.crushedByFriendlies);
}

// Crushable.OnCrush: self.Kill(crusher) (the bloom's Kill runs its burst: BloomKill)
void SimWorld::CrushActor(Actor& victim, Actor& crusher)
{
    if (CombatOf(victim).crate)
    {
        CrateCrush(victim, crusher); // Crate.OnCrush (MobileCrush checked the crush class)
        return;
    }
    if (victim.isDead || victim.hp <= 0 || !CrushableBy(victim, crusher.ownerIndex, ~0u))
        return;
    if (victim.eco >= 0 && EcoOf(victim).bloom)
        BloomKill(victim);
    else
        InflictDamage(victim, crusher.index, CombatOf(victim).maxHp, 0, true); // Health.Kill
}

// Mobile.CrushAction at ToCell / ToSubCell: FinishedMoving -> INotifyCrushed.OnCrush, EnteringCell ->
// WarnCrush (Crushable: a Mobile victim draws SharedRandom and may get a Nudge).
void SimWorld::MobileCrush(Actor& self, bool onCrush)
{
    if (!self.inWorld || self.pos.z != 0 || self.mobileType < 0 || unitInfo_.empty() || !InMap(self.cell)) // !IsAtGroundLevel()
        return;
    const uint32_t crushes = locomotors_[size_t(mobileTypes_[size_t(self.mobileType)].locomotor)].crushes;
    if (crushes == 0 || !InMap(self.toCell))
        return;
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(self.toCell, &ids, &subs);
    const bool always = self.toSub == SUBCELL_FULL || self.toSub == SUBCELL_ANY;
    for (size_t k = 0; k < ids.size(); ++k)
    {
        if (ids[k] == self.mapSlot || !(always || subs[k] == self.toSub || subs[k] == SUBCELL_FULL))
            continue;
        Actor& other = actors_[size_t(ids[k] - 1)];
        if (other.eco < 0 || !CrushableBy(other, self.ownerIndex, crushes) || other.pos.z != 0)
            continue;
        if (onCrush)
            CrushActor(other, self);
        else if (other.mobileType >= 0 && sharedRandom_.Next(100) <= UnitOf(other).warnProbability)
            QueueActivity(other, false, Own(other, new NudgeActivity(self.index))); // Crushable.WarnCrush
    }
}

// DragAndCrush.OnFirstRun (Husk.cs): the husk's Locomotor crushes what lies in its cell.
void SimWorld::HuskCrush(Actor& self)
{
    const UnitInfo& u = UnitOf(self);
    if (u.huskLocomotor == 255)
        return;
    const uint32_t crushes = locomotors_[size_t(u.huskLocomotor)].crushes;
    if (crushes == 0)
        return;
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(CellContaining(self.pos), &ids, &subs);
    for (size_t k = 0; k < ids.size(); ++k)
    {
        if (ids[k] == self.mapSlot)
            continue;
        Actor& other = actors_[size_t(ids[k] - 1)];
        if (other.eco >= 0 && CrushableBy(other, self.ownerIndex, crushes) && other.pos.z == 0)
            CrushActor(other, self);
    }
}

// The per-actor state of the traits above: map actors take the exported state, created actors the
// constructors' (GrantRandomCondition.Created draws for a husk).
void SimWorld::InitUnitFields(Actor& a, bool created)
{
    const UnitInfo& u = UnitOf(a);
    a.experience = u.initialExperience;
    a.level = 0;
    a.generation = 0; // capturing (engine/capture.cpp)
    a.techOwner = -1;
    a.captureTarget = -1;
    a.captureDelay = 0;
    a.captors.clear();
    a.beingCaptured = false;
    a.attackMoveTokens = 0;
    a.healTicks.clear();
    a.healDamageTicks.clear();
    for (size_t k = 0; k < u.heals.size(); ++k)
    {
        a.healTicks.push_back(created ? 0 : u.heals[k].ticks);
        a.healDamageTicks.push_back(created ? 0 : u.heals[k].damageTicks);
    }
    if (created && u.husk)
        a.current = Own(a, new DragAndCrushActivity()); // Husk.Created: QueueActivity(DragAndCrush)
    a.randomCondition = -1;
    if (created && u.randomConditions > 0)
        a.randomCondition = sharedRandom_.Next(u.randomConditions); // GrantRandomCondition.Created: Conditions.Random(SharedRandom)
}

// The modifier list of `kind` (MOD_DAMAGE..MOD_INACCURACY) for the actor's level and damage state
// (GrantConditionOnDamageState: the condition follows Health.DamageState).
const std::vector<int>& SimWorld::UnitModifiers(const Actor& a, int kind) const
{
    const UnitInfo& u = UnitOf(a);
    const int states = u.heavyStates != 0 ? 2 : 1;
    const int heavy = u.heavyStates != 0 && a.hp >= 0 && (u.heavyStates & DamageStateOf(a)) != 0 ? 1 : 0;
    return u.mods[size_t((a.level * states + heavy) * MOD_KINDS + kind)];
}

// GainsExperience.GiveExperience (silent: the level-up notification and effect are UI only)
void SimWorld::GiveExperience(Actor& a, int amount)
{
    const UnitInfo& u = UnitOf(a);
    const int maxLevel = int(u.required.size());
    if (maxLevel == 0)
        return;
    int e = a.experience + amount;
    const int cap = u.required[size_t(maxLevel - 1)];
    a.experience = e < 0 ? 0 : (e > cap ? cap : e);
    while (a.level < maxLevel && a.experience >= u.required[size_t(a.level)])
        a.level++; // GrantCondition(rank-veteran): the level's modifiers and ChangesHealth apply at once
}

// GivesExperience.Killed (the victim's first simulation INotifyKilled)
void SimWorld::GivesExperienceKilled(Actor& victim, int attacker)
{
    const UnitInfo& u = UnitOf(victim);
    if (u.givesExp <= 0 || attacker < 0)
        return;
    Actor& att = actors_[size_t(attacker)];
    if (!att.inWorld && Disposed(att)) // e.Attacker.Disposed: removed at an earlier frame end
        return;
    if ((u.givesRelationships & Relationship(att.ownerIndex, victim.ownerIndex)) == 0)
        return;
    const int pct = u.actorExpModifier;
    if (att.eco >= 0)
        GiveExperience(att, ApplyPercentageModifiers(u.givesExp, &pct, 1));
    // GivesExperience.Killed: PlayerExperience.GiveExperience(ApplyPercentageModifiers(exp, [PlayerExperienceModifier])) of the
    // attacker's owner; the rules' modifier is 1 (percent) for every GivesExperience (PackBuilder D2kUnits asserts it)
    const int playerPct = 1;
    players_[size_t(att.ownerIndex)].experience += ApplyPercentageModifiers(u.givesExp, &playerPct, 1);
}

// ChangesHealth.Tick, for each ChangesHealth trait of the actor (trait order).
void SimWorld::ChangesHealthTick(Actor& a)
{
    const UnitInfo& u = UnitOf(a);
    for (size_t k = 0; k < u.heals.size(); ++k)
    {
        const UnitInfo::Heal& h = u.heals[k];
        if (a.isDead || a.hp <= 0 || (h.levels & (1u << a.level)) == 0)
            continue;
        const int64_t maxHp = CombatOf(a).maxHp;
        if (a.hp >= h.startIfBelow * maxHp / 100)
            continue;
        if (a.healDamageTicks[k] > 0)
        {
            --a.healDamageTicks[k];
            continue;
        }
        if (--a.healTicks[k] <= 0)
        {
            a.healTicks[k] = h.delay;
            // self.InflictDamage(self, -(Step + PercentageStep * MaxHP / 100))
            InflictDamage(a, a.index, -int(h.step + h.percentageStep * maxHp / 100), 0);
        }
    }
}

// ChangesHealth.Damaged (INotifyDamage)
void SimWorld::ChangesHealthDamaged(Actor& a, int damage)
{
    if (damage <= 0 || a.eco < 0)
        return;
    const UnitInfo& u = UnitOf(a);
    for (size_t k = 0; k < u.heals.size(); ++k)
        a.healDamageTicks[k] = u.heals[k].damageCooldown;
}

// SpawnActorOnDeath.Killed for the spawns whose turn comes before FireProjectilesOnDeath number
// `fpod` in the INotifyKilled order: the probability draw; the actor is created once
// RemovedFromWorld ran (FT_DISPOSE).
void SimWorld::SpawnOnKilled(Actor& victim, int attacker, size_t fpod)
{
    const UnitInfo& u = UnitOf(victim);
    for (size_t k = 0; k < u.spawns.size(); ++k)
    {
        const UnitInfo::Spawn& s = u.spawns[k];
        if (size_t(s.fpodBefore) != fpod || !DeathTraitEnabled(victim, s.table) || !victim.inWorld)
            continue;
        if (sharedRandom_.Next(100) > s.probability)
            continue;
        if (s.tmpl == 255)
        {
            LogLine("simworld: %s killed: its SpawnActorOnDeath actor is not exported (aircraft husk, not modelled)",
                    victim.type.c_str());
            SimAbort();
        }
        PendingSpawn p;
        p.victim = victim.index;
        p.spawn = int(k);
        p.attacker = attacker;
        pendingSpawns_.push_back(p);
    }
}

// The death traits' conditions (truth table over harvester-empty, cruising, being-demolished).
bool SimWorld::DeathTraitEnabled(const Actor& a, int table) const
{
    const int bit = (a.eco >= 0 && EcoOf(a).harvester && HarvIsEmpty(a) ? 1 : 0) + (a.cruising ? 2 : 0) +
        (a.demolitions.empty() || (CombatOf(a).demolishFlags & 8) == 0 ? 0 : 4);
    return (table & (1 << bit)) != 0;
}

// SpawnActorOnDeath.RemovedFromWorld: queues CreateActor (LocationInit, CenterPositionInit, the owner,
// FacingInit from Mobile's IDeathActorInitModifier) for every spawn the victim's Killed recorded.
void SimWorld::QueueDeathSpawns(int victim)
{
    for (size_t i = 0; i < pendingSpawns_.size(); ++i)
    {
        if (pendingSpawns_[i].victim != victim)
            continue;
        const Actor& v = actors_[size_t(victim)];
        const UnitInfo::Spawn& s = UnitOf(v).spawns[size_t(pendingSpawns_[i].spawn)];
        const bool defeated = script_ && script_->WinState(v.ownerIndex) == MissionScript::WIN_LOST;
        pendingSpawns_.erase(pendingSpawns_.begin() + long(i));
        --i;
        if (defeated && !s.afterDefeat)
            continue;
        int owner = v.ownerIndex;
        if (s.ownerType == 2 || (s.ownerType == 0 && defeated))
            owner = s.internalOwner;
        else if (s.ownerType == 1)
        {
            LogLine("simworld: SpawnActorOnDeath OwnerType Killer (not modelled)");
            SimAbort();
        }
        FrameTask t;
        t.kind = FT_HUSK;
        t.actor = victim;
        t.arg = s.tmpl;
        t.cell = v.cell + s.offset; // LocationInit(self.Location + Info.Offset)
        t.pos = v.pos;
        t.owner = owner;
        t.facing = v.facing;
        // Mobile.ModifyDeathActorInit: HuskSpeedInit(MovementSpeedForCell(Location)) when the cell can be
        // entered (ignoring the victim, Stationary; it is out of the ActorMap already)
        t.speed = v.mobileType >= 0 && CanEnterCell(v, v.cell, BLOCK_STATIONARY) ? MovementSpeedForCell(v, v.cell) : 0;
        frameTasks_.push_back(t);
    }
}

// ------------------------------------------------------------------ concrete

// BuildableTerrainLayer.AddTile: the strength part (D2kBuilding.AddedToWorld sets the terrain).
void SimWorld::ConcreteAdded(CPos cell)
{
    if (InMap(cell))
        concreteStrength_[CellIndex(cell)] = concreteMax_;
}

// DamagesConcreteWarhead.DoImpact -> BuildableTerrainLayer.HitTile
void SimWorld::HitTile(WPos pos, int damage)
{
    const CPos cell = CellContaining(pos);
    if (!InMap(cell) || concreteStrength_[CellIndex(cell)] == 0)
        return;
    // Buildings (but not other actors) block damage to cells under their footprint (ActorMap: their
    // occupied cells)
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& b = actors_[i];
        if (!b.inWorld || b.eco < 0 || !EcoOf(b).isBuilding)
            continue;
        for (size_t c = 0; c < b.occupied.size(); ++c)
            if (b.occupied[c].bits == cell.bits)
                return;
    }
    int& s = concreteStrength_[CellIndex(cell)];
    s -= damage;
    if (s < 1)
    {
        // RemoveTile: CustomTerrain back to the map's tile, strength 0; Locomotor.UpdateCellCost
        s = 0;
        SetCustomTerrain(cell, 255);
    }
}

// The trace's "C" (concrete strength per changed cell) and "E" (experience) lines.
void SimWorld::WriteUnitsTrace(FILE* f) const
{
    for (int y = 0; y < mapH_; ++y)
        for (int x = 0; x < mapW_; ++x)
        {
            const size_t c = size_t(y) * mapW_ + x;
            if (tracedConcrete_[c] == concreteStrength_[c])
                continue;
            tracedConcrete_[c] = concreteStrength_[c];
            fprintf(f, "C %d %d %d\n", x, y, concreteStrength_[c]);
        }
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].inWorld && actors_[i].experience > 0)
            fprintf(f, "E %lu %d %d\n", (unsigned long)actors_[i].id, actors_[i].experience, actors_[i].level);
    // gaps-sim: "I <n>": the explosions this tick's impacts create (the valid CreateEffect warheads with an explosion, incl. those the
    // orders applied just before the tick made; weapons without "impf." filters are not counted -- the C# harness emits its
    // count only for a "trace-impacts" order file)
    {
        const int n = impactPreExplosions_ + ImpactExplosionCount(0);
        if (n > 0)
            fprintf(f, "I %d\n", n);
    }
    // gaps-sim: "Y <player> <PlayerExperience.Experience>" for the players a DevPlayerExperience order was given to
    for (size_t p = 0; p < players_.size(); ++p)
        if (players_[p].experienceTraced && players_[p].experience != 0)
            fprintf(f, "Y %s %d\n", shroud_[p].name.c_str(), players_[p].experience);
}

} // namespace openra_port
