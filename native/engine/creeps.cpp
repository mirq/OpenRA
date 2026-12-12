// engine/creeps.cpp -- plan P9: what Arrakis does on its own in a long game (SimWorld members).
// Ported, each function citing its C# source:
//   OpenRA.Mods.D2k/Traits/SpiceBloom.cs (Tick's burst, SeedResources, FireProjectilesEffect),
//   OpenRA.Mods.Common/Projectiles/Bullet.cs (the draws and the flight length),
//   Warheads/CreateResourceWarhead.cs, Traits/World/ResourceLayer.cs (CanAddResource, AddResource),
//   Traits/FireWarheadsOnDeath.cs, Traits/SpawnActorOnDeath.cs, Traits/KillsSelf.cs (the lifetime draw),
//   Traits/World/ActorSpawnManager.cs + Traits/ActorSpawner.cs, Traits/Wanders.cs,
//   OpenRA.Mods.D2k/Traits/Sandworm.cs, AttractsWorms.cs, AttackSwallow.cs, Activities/SwallowActor.cs,
//   Traits/Player/HarvesterInsurance.cs, OpenRA.Mods.Common/Traits/RevealOnFire.cs.
// The data comes from PackBuilder's "creeps" entry (D2kCreeps.cs) and the CMB4 / shroud v3 records.
#include <stdlib.h>
#include <string.h>

#include "ecoact.h"
#include "log.h"
#include "moveact.h"
#include "simworld.h"
#include "../script/mission.h"

namespace openra_port {

namespace {

struct CrpReader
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
        const int n = U8();
        for (int i = 0; i < n; ++i)
            out->push_back(Str());
    }
};

// int2.Lerp
int Lerp(int a, int b, int mul, int div) { return a + (b - a) * mul / div; }

// Util.RandomInRange (1 or 2 values; none: 0)
int RandomInRange(MersenneTwister& r, const std::vector<int>& range)
{
    if (range.empty())
        return 0;
    if (range.size() == 1)
        return range[0];
    return r.Next(range[0], range[1]);
}

// C# int division of each component (WVec / int)
WVec DivV(const WVec& v, int d) { return WVec::Make(v.x / d, v.y / d, v.z / d); }

} // namespace

// ------------------------------------------------------------------ loading

bool SimWorld::LoadCreeps(const PackFile& pack, char* err, size_t errLen)
{
    const int idx = pack.FindEntry("creeps");
    std::vector<uint8_t> buf;
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_CRP1)
    {
        snprintf(err, errLen, "creeps entry missing (rebuild the mission pack)");
        return false;
    }
    buf.resize(pack.EntrySize(idx));
    if (buf.empty() || !pack.ReadEntryConst(idx, &buf[0], buf.size()))
    {
        snprintf(err, errLen, "creeps entry unreadable");
        return false;
    }
    CrpReader r = { &buf[0], &buf[0] + buf.size(), true };
    const int templates = int(ecoInfo_.size()) - templateEcoBase_;

    SpawnManager& m = spawnManager_;
    m.present = r.U8() != 0;
    m.enabled = false;
    m.minimum = m.maximum = m.initialDelay = m.spawnCountdown = m.actorsPresent = 0;
    m.owner = 0;
    if (m.present)
    {
        m.enabled = r.U8() != 0;
        m.minimum = r.S32();
        m.maximum = r.S32();
        m.initialDelay = r.S32();
        m.spawnCountdown = r.S32();
        m.actorsPresent = r.S32();
        const int ni = r.U8();
        for (int i = 0; i < ni; ++i)
            m.interval.push_back(r.S32());
        const int na = r.U8();
        for (int i = 0; i < na; ++i)
        {
            m.actors.push_back(r.U8());
            if (m.actors.back() >= templates)
                r.ok = false;
        }
        m.owner = r.U8();
        r.Strs(&m.types);
        if (m.owner >= int(playerNames_.size()) || m.interval.empty() || m.interval.size() > 2 || m.actors.empty())
            r.ok = false;
    }
    if (r.U8() != int(playerNames_.size()))
        r.ok = false;
    for (size_t p = 0; p < playerNames_.size(); ++p)
        insurance_.push_back(uint8_t(r.U8()));

    if (r.U16() != templateEcoBase_)
        r.ok = false;
    creepInfo_.resize(ecoInfo_.size());
    for (size_t i = 0; i < creepInfo_.size() && r.ok; ++i)
    {
        if (int(i) == templateEcoBase_ && r.U8() != templates)
            r.ok = false;
        CreepInfo& c = creepInfo_[i];
        c.spawner = r.U8() != 0;
        if (c.spawner)
            r.Strs(&c.spawnerTypes);
        c.attracts = r.U8() != 0;
        c.intensity = 0;
        if (c.attracts)
        {
            c.intensity = r.S32();
            const int n = r.U8();
            for (int k = 0; k < n; ++k)
                c.awRange.push_back(r.S32());
            for (int k = 0; k < n; ++k)
                c.awFalloff.push_back(r.S32());
            if (n == 0)
                r.ok = false;
        }
        c.worm = r.U8() != 0;
        c.wanderRadius = c.reduceDelay = c.minMoveDelay = c.maxMoveDelay = 0;
        c.rescan = c.maxSearch = c.ignoreNoise = c.chanceToDisappear = 0;
        if (c.worm)
        {
            c.wanderRadius = r.S32();
            c.reduceDelay = r.S32();
            c.minMoveDelay = r.S32();
            c.maxMoveDelay = r.S32();
            c.rescan = r.S32();
            c.maxSearch = r.S32();
            c.ignoreNoise = r.S32();
            c.chanceToDisappear = r.S32();
        }
        c.bloomSpawn = r.U8();
        if (c.bloomSpawn == 255)
            c.bloomSpawn = -1;
        else if (c.bloomSpawn >= templates)
            r.ok = false;
        c.bloomSpawnProbability = r.S32();
        const int nd = r.U8();
        for (int k = 0; k < nd; ++k)
            c.ksDelay.push_back(r.S32());
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "creeps entry inconsistent");
        return false;
    }
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        InitCreepFields(actors_[i], false);
        if (CreepOf(actors_[i]).worm)
        {
            snprintf(err, errLen, "creeps: a sandworm on the map at tick 0 (not modelled)");
            return false;
        }
    }
    return true;
}

// The constructors' state: Wanders (countdown draw), Sandworm; KillsSelf's lifetime draw for actors
// created at runtime (map actors come with their exported lifetime).
void SimWorld::InitCreepFields(Actor& a, bool created)
{
    a.wanderCountdown = a.ticksIdle = 0;
    a.effectiveMoveRadius = 0;
    a.wormCountdown = 0;
    a.wormAttacking = a.wormMovingToTarget = a.wormDisposed = false;
    a.overlays.clear();
    if (a.info >= 0 && size_t(a.info) < combat_.size())
    {
        Actor::OverlayState o;
        memset(&o, 0, sizeof(o));
        o.delay = -1;
        o.seq = -1;
        a.overlays.assign(CombatOf(a).overlays.size(), o);
    }
    if (!created || a.eco < 0 || creepInfo_.empty())
        return;
    const CreepInfo& c = CreepOf(a);
    if (EcoOf(a).killsSelf && !c.ksDelay.empty())
        a.ksLifetime = RandomInRange(sharedRandom_, c.ksDelay); // KillsSelf's constructor
    if (c.worm)
    {
        a.effectiveMoveRadius = c.wanderRadius;
        a.wanderCountdown = sharedRandom_.Next(c.minMoveDelay, c.maxMoveDelay); // Wanders' constructor
    }
}

int SimWorld::BloomStage(const Actor& a) const
{
    if (a.eco < 0 || !EcoOf(a).bloom || a.bloomGrowTicks <= 0)
        return -1;
    return 3 * a.bloomTicks / a.bloomGrowTicks; // SpiceBloom.Tick: GrowthSequences.Length * ticks / growTicks
}

// ------------------------------------------------------------------ resources

// ResourceLayer.CanAddResource(type, cell, 1) for the map's single resource type.
bool SimWorld::CanAddResource(CPos cell) const
{
    if (!CanStayInCell(cell)) // Map.Contains
        return false;
    const size_t c = CellIndex(cell);
    if (resources_[c] != 0)
        return resources_[c] + 1 <= resourceMaxDensity_;
    if (1 > resourceMaxDensity_)
        return false;
    // AllowResourceAt: no ramps on the supported maps (flat d2k terrain); the cell's terrain (custom
    // terrain included) is allowed; every building there accepts the resource's terrain type.
    if ((resourceAllowed_ & (uint64_t(1) << terrain_[c])) == 0)
        return false;
    const std::vector<int>& b = buildingInfluence_[c];
    for (size_t i = 0; i < b.size(); ++i)
        if ((EcoOf(actors_[size_t(b[i])]).terrainTypes & (uint64_t(1) << resourceTerrain_)) == 0)
            return false;
    return true;
}

// ResourceLayer.AddResource(type, cell, amount): a new cell starts at density 1 (CreateResourceCell
// clamps 0 to 1) and gets the resource's terrain type.
void SimWorld::AddResource(CPos cell, int amount)
{
    if (!InMap(cell))
        return;
    const size_t c = CellIndex(cell);
    if (resources_[c] == 0)
    {
        SetCustomTerrain(cell, resourceTerrain_);
        resources_[c] = 1;
        HarvesterCellChanged(int(c), true); // ResourceLayer.CellChanged
    }
    const int density = resources_[c] + amount;
    resources_[c] = uint8_t(density < resourceMaxDensity_ ? density : resourceMaxDensity_);
}

// WeaponInfo.Impact(Target.FromPos(pos), firedBy): the warheads in order (no delays: PackBuilder).
void SimWorld::WeaponImpact(int weapon, WPos pos, int firedBy, const std::vector<int>* damageModifiers)
{
    const Weapon& w = weapons_[size_t(weapon)];
    const size_t soundIndex = soundEvents_.size(), fxIndex = impactFx_.size(); // gaps-sim
    uint32_t effectMask = 0;
    EmitSound(SOUND_IMPACT, weapon, pos); // cosmetic: the warheads' ImpactSounds (SoundEvents)
    EmitImpactFx(weapon, pos, firedBy); // package B
    // firepower modifiers: the armament's (rank) for its projectiles, else 100% (PackBuilder)
    const std::vector<int> modifiers = damageModifiers ? *damageModifiers : std::vector<int>();
    for (size_t i = 0; i < w.warheads.size(); ++i)
    {
        const Warhead& wh = w.warheads[i];
        ImpactEffectNote(w, i, pos, firedBy, &effectMask); // gaps-sim
        if (wh.kind == 1)
            SpreadDamage(w, wh, pos, firedBy, modifiers);
        else if (wh.kind == 7)
            FireCluster(wh, pos, firedBy, modifiers);
        else if (wh.kind == 5)
            ChangeOwnerImpact(wh, pos, firedBy);
        else if (wh.kind == 6)
            GrantConditionImpact(wh, pos, firedBy);
        else if (wh.kind == 4)
            HitTile(pos, wh.damage); // DamagesConcreteWarhead
        else if (wh.kind == 8)
            CreateEffectImpact(wh, pos, firedBy);
        else if (wh.kind == 9)
        {
            // DestroyResourceWarhead.DoImpact: ResourceLayer.ClearResources in FindTilesInAnnulus(cell, inner, outer)
            if (pos.z > wh.airThreshold)
                continue;
            std::vector<CPos> cells;
            FindTilesInAnnulus(CellContaining(pos), wh.sizeInner, wh.sizeOuter, &cells);
            for (size_t k = 0; k < cells.size(); ++k)
                if (InMap(cells[k]) && resources_[CellIndex(cells[k])] != 0)
                {
                    resources_[CellIndex(cells[k])] = 0;
                    SetCustomTerrain(cells[k], 255);
                    HarvesterCellChanged(int(CellIndex(cells[k])), false);
                }
        }
        else if (wh.kind == 3)
        {
            // CreateResourceWarhead.DoImpact (DistanceAboveTerrain is pos.Z on the flat map)
            if (wh.resource != resourceName_)
            {
                LogLine("simworld: CreateResource of %s (not modelled)", wh.resource.c_str());
                SimAbort();
            }
            if (pos.z > 0) // AirThreshold: 128? shortcut: impacts here are on the ground (z 0)
                continue;
            std::vector<CPos> cells;
            FindTilesInAnnulus(CellContaining(pos), wh.sizeInner, wh.sizeOuter, &cells);
            for (size_t k = 0; k < cells.size(); ++k)
            {
                if (!CanAddResource(cells[k]))
                    continue;
                const int splash = sharedRandom_.Next(1, resourceMaxDensity_ - resources_[CellIndex(cells[k])]);
                AddResource(cells[k], splash);
            }
        }
    }
    ImpactEffectPatch(w, soundIndex, fxIndex, effectMask); // gaps-sim
}

// ------------------------------------------------------------------ the spice bloom's burst

// SpiceBloom.Tick's self.Kill(self): Health.Kill -> INotifyKilled in the bloom's trait order
// (SpawnActorOnDeath, SpiceBloom.SeedResources, FireWarheadsOnDeath; PackBuilder PACKBUILDER_TRAITS),
// then Dispose (RemoveOnDeath) at the frame end; SpawnActorOnDeath creates its actor after that.
void SimWorld::BloomKill(Actor& a, int killer)
{
    const CombatInfo& cb = CombatOf(a);
    const CreepInfo& cr = CreepOf(a);
    a.hp = 0;
    a.isDead = true;

    // SpawnActorOnDeath.Killed
    bool spawn = false;
    if (cr.bloomSpawn >= 0 && a.inWorld)
        spawn = sharedRandom_.Next(100) <= cr.bloomSpawnProbability;

    // SpiceBloom.Killed -> SeedResources
    if (cb.bloomWeapon >= 0)
    {
        const int pieces = Lerp(cb.bursts[0], cb.bursts[1], a.bloomTicks, a.bloomGrowTicks);
        const int range = Lerp(cb.bloomRange[0], cb.bloomRange[1], a.bloomTicks, a.bloomGrowTicks);
        std::vector<CPos> cells, empty;
        FindTilesInAnnulus(a.cell, 1, range, &cells);
        for (size_t i = 0; i < cells.size(); ++i)
            if (resources_[CellIndex(cells[i])] == 0 && CanAddResource(cells[i]))
                empty.push_back(cells[i]);
        CreepEffect e;
        e.kind = 0;
        e.removed = false;
        e.firedBy = a.index;
        e.weapon = cb.bloomWeapon;
        e.source = a.pos;
        e.delay = e.delayInfo = cb.burstInterval;
        e.target = a.pos;
        e.ticks = e.length = 0;
        for (int i = 0; i < pieces; ++i)
        {
            const std::vector<CPos>& from = empty.empty() ? cells : empty;
            if (from.empty())
            {
                LogLine("simworld: a spice bloom with no cell to seed (C# throws)");
                SimAbort();
            }
            const CPos cell = from[size_t(sharedRandom_.Next(int(from.size())))];
            e.stack.push_back(CenterOfCell(cell)); // projectiles.Push
        }
        pendingEffects_.push_back(e);
        QueueFrameTask(FT_ADD_EFFECT, a.index, int(pendingEffects_.size()) - 1);
    }

    FireDeathWeapons(a, killer < 0 ? a.index : killer);
    QueueFrameTask(FT_BLOOM_REMOVE, a.index, spawn ? 1 : 0);
}

// FireWarheadsOnDeath.Killed for each enabled one (trait order).
void SimWorld::FireDeathWeapons(Actor& a, int killer)
{
    const CombatInfo& cb = CombatOf(a);
    for (size_t i = 0; i < cb.deathWeapons.size(); ++i)
    {
        const DeathWeapon& d = cb.deathWeapons[i];
        if (!a.inWorld)
            return;
        if (!DeathTraitEnabled(a, d.table))
            continue;
        if (sharedRandom_.Next(100) > d.chance)
            continue;
        // ChooseWeaponForExplosion
        int weapon = d.weapon;
        bool allReloading = true; // armaments.All(a => a.IsReloading)
        for (size_t k = 0; k < a.arms.size(); ++k)
            allReloading = allReloading && a.arms[k].fireDelay > 0;
        if (!a.arms.empty())
        {
            if (sharedRandom_.Next(100) > d.loadedChance)
                weapon = d.emptyWeapon;
            else if (allReloading)
                weapon = d.emptyWeapon;
        }
        if (weapon == 255)
            continue;
        const int source = d.killer ? killer : a.index;
        if (d.footprint)
        {
            for (size_t k = 0; k < a.occupied.size(); ++k) // BuildingInfo.OccupiedTiles(self.Location)
                WeaponImpact(weapon, CenterOfCell(a.occupied[k]), source);
        }
        else
            WeaponImpact(weapon, a.pos, source);
    }
}

// One creeps' effect (FireProjectilesEffect / Bullet) in the effect pass (TickEffectPass: World.Add order).
void SimWorld::TickCreepEffect(size_t i)
{
    {
        if (creepEffects_[i].removed)
            return;
        if (creepEffects_[i].kind == 0)
        {
            // FireProjectilesEffect.Tick
            CreepEffect& e = creepEffects_[i];
            if (e.stack.empty())
            {
                e.removed = true;
                return;
            }
            if (--e.delay > 0)
                return;
            e.delay = e.delayInfo;
            const WPos target = e.stack.back();
            e.stack.pop_back();
            const Weapon& w = weapons_[size_t(e.weapon)];
            if (w.projectile != 2)
            {
                LogLine("simworld: a bloom weapon without a Bullet (not ported)");
                SimAbort();
            }
            // Projectile.Create now, World.Add at the frame end
            pendingEffects_.push_back(MakeBullet(e.weapon, e.firedBy, e.source, target));
            QueueFrameTask(FT_ADD_EFFECT, e.firedBy, int(pendingEffects_.size()) - 1);
        }
        else if (creepEffects_[i].kind == 2)
        {
            // Missile.Tick -> Explode (removed at the frame end; no impact while ticks <= Arm)
            WPos pos;
            if (!TickMissile(creepEffects_[i], &pos))
                return;
            creepEffects_[i].removed = true;
            if (creepEffects_[i].ticks <= weapons_[size_t(creepEffects_[i].weapon)].mArm)
                return;
            const int weapon = creepEffects_[i].weapon, firedBy = creepEffects_[i].firedBy;
            const std::vector<int> mods = creepEffects_[i].damageModifiers; // copy: impacts may add effects
            WeaponImpact(weapon, pos, firedBy, &mods);
        }
        else if (creepEffects_[i].kind == 3)
            TickSonicBlast(creepEffects_[i]); // may not touch creepEffects_ (adds go to pendingEffects_)
        else if (creepEffects_[i].kind == 4)
            TickNukeLaunch(creepEffects_[i]);
        else if (creepEffects_[i].kind == 5)
        {
            // GravityBomb.Tick: falls; at the passive target's height: removed at the frame end, Impact
            CreepEffect& b = creepEffects_[i];
            const Weapon& w = weapons_[size_t(b.weapon)];
            b.lastPos = b.pos;
            b.pos = WPos::Add(b.pos, b.velocity);
            b.velocity = WVec::Make(b.velocity.x + w.gAcceleration.y, b.velocity.y - w.gAcceleration.x, b.velocity.z + w.gAcceleration.z);
            if (b.pos.z > b.target.z)
                return;
            b.pos = WPos::Make(b.pos.x, b.pos.y, b.target.z);
            b.removed = true;
            const int weapon = b.weapon, firedBy = b.firedBy;
            const WPos pos = b.pos;
            const std::vector<int> mods = b.damageModifiers; // copy: impacts may add effects
            WeaponImpact(weapon, pos, firedBy, &mods);
        }
        else
        {
            WPos pos;
            if (!TickBullet(creepEffects_[i], &pos))
                return;
            creepEffects_[i].removed = true; // Explode: removed at the frame end
            const int weapon = creepEffects_[i].weapon, firedBy = creepEffects_[i].firedBy;
            const std::vector<int> mods = creepEffects_[i].damageModifiers; // copy: impacts may add effects
            WeaponImpact(weapon, pos, firedBy, &mods); // may not touch creepEffects_ (adds go to pendingEffects_)
        }
    }
}

// Util.GetProjectileInaccuracy (InaccuracyModifiers: the shooter's rank; range modifiers are 100%) times
// WVec.FromPDF(SharedRandom, 2) / 1024: the offset a Bullet / SonicBlast adds to its passive target.
WVec SimWorld::ProjectileInaccuracy(const Weapon& w, WPos source, WPos passiveTarget, const std::vector<int>* inaccuracyModifiers)
{
    // Util.GetProjectileInaccuracy (InaccuracyModifiers: the shooter's rank; range modifiers are 100%)
    const int inaccuracy = inaccuracyModifiers && !inaccuracyModifiers->empty()
        ? ApplyPercentageModifiers(w.inaccuracy, &(*inaccuracyModifiers)[0], int(inaccuracyModifiers->size()))
        : w.inaccuracy;
    const int length = WPos::Diff(passiveTarget, source).Length();
    int maxOffset = inaccuracy;
    if (w.inaccuracyType == 0)
        maxOffset = inaccuracy * length / w.range;
    else if (w.inaccuracyType == 1)
        maxOffset = inaccuracy * length / 1024;
    const int x0 = sharedRandom_.Next(-1024, 1024);
    const int x1 = sharedRandom_.Next(-1024, 1024);
    const int y0 = sharedRandom_.Next(-1024, 1024);
    const int y1 = sharedRandom_.Next(-1024, 1024);
    const int px = (x0 + x1) / 2, py = (y0 + y1) / 2;
    return WVec::Make(px * maxOffset / 1024, py * maxOffset / 1024, 0);
}

// Bullet's constructor: LaunchAngle, Speed (Next(low, high) draws only for a range), the inaccuracy
// (WVec.FromPDF, Util.GetProjectileInaccuracy with 100% modifiers), the flight length.
SimWorld::CreepEffect SimWorld::MakeBullet(int weapon, int firedBy, WPos source, WPos passiveTarget,
                                           const std::vector<int>* inaccuracyModifiers)
{
    const Weapon& w = weapons_[size_t(weapon)];
    if (w.projectile != 2)
    {
        LogLine("simworld: %s is not a Bullet (not ported)", w.name.c_str());
        SimAbort();
    }
    CreepEffect b;
    b.kind = 1;
    b.removed = false;
    b.firedBy = firedBy;
    b.weapon = weapon;
    b.source = b.pos = b.lastPos = source;
    b.angle = sharedRandom_.Next(w.angleMin, w.angleMax);
    b.speed = sharedRandom_.Next(w.speedMin, w.speedMax);
    b.target = passiveTarget;
    if (w.inaccuracy > 0)
        b.target = WPos::Add(b.target, ProjectileInaccuracy(w, source, passiveTarget, inaccuracyModifiers));
    const int len = WPos::Diff(b.target, source).Length() / b.speed;
    b.length = len > 1 ? len : 1;
    b.ticks = 0;
    b.remainingBounces = w.bounceCount;
    b.delay = b.delayInfo = 0;
    return b;
}

// SonicBlast's constructor (OpenRA.Mods.D2k/Projectiles/SonicBlast.cs): Speed (a draw only for two values), the
// inaccuracy, then the blast is stretched to MinDistance from the shooter's CenterPosition along its yaw.
SimWorld::CreepEffect SimWorld::MakeSonicBlast(int weapon, int firedBy, WPos source, WPos passiveTarget,
                                               const std::vector<int>* inaccuracyModifiers)
{
    const Weapon& w = weapons_[size_t(weapon)];
    CreepEffect b;
    b.kind = 3;
    b.removed = false;
    b.firedBy = firedBy;
    b.weapon = weapon;
    b.speed = w.sSpeedCount > 1 ? sharedRandom_.Next(w.speedMin, w.speedMax) : w.speedMin;
    b.source = b.pos = b.lastPos = source;
    b.target = passiveTarget;
    if (w.inaccuracy > 0)
        b.target = WPos::Add(b.target, ProjectileInaccuracy(w, source, passiveTarget, inaccuracyModifiers));
    const WVec dir = RotateYaw(WVec::Make(0, -1024, 0), WPos::Diff(b.target, b.pos).Yaw());
    const int dist = WPos::Diff(actors_[size_t(firedBy)].pos, b.target).Length();
    const int extra = w.sMinDistance > dist ? w.sMinDistance - dist : 0;
    b.target = WPos::Add(b.target, WVec::Make(dir.x * extra / 1024, dir.y * extra / 1024, dir.z * extra / 1024));
    const int len = WPos::Diff(b.target, b.pos).Length() / b.speed;
    b.length = len > 1 ? len : 1;
    b.ticks = 0;
    b.remainingBounces = 0;
    b.angle = 0;
    b.delay = b.delayInfo = 0;
    return b;
}

// Warhead.IsValidAgainst(victim, firedBy): not the shooter itself (AffectsParent false), ValidRelationships of the
// shooter's owner towards the victim's, the victim's enabled target types.
bool SimWorld::WarheadValidAgainst(const Warhead& wh, const Actor& victim, int firedBy) const
{
    if (victim.index == firedBy)
        return false;
    if ((wh.validRelationships & Relationship(SourceOwner(firedBy), victim.ownerIndex)) == 0)
        return false;
    const uint32_t types = CombatOf(victim).targetTypes;
    return (wh.validTargets & types) != 0 && (wh.invalidTargets & types) == 0;
}

// ChangeOwnerWarhead.DoImpact (the deviator; Target.FromPos: FindActorsInCircle(pos, Range)): each valid victim not
// owned by the shooter's owner changes owner -- for Duration ticks through TemporaryOwnerManager -- and cancels its
// activities ("you have new enemies").
void SimWorld::ChangeOwnerImpact(const Warhead& wh, WPos pos, int firedBy)
{
    std::vector<int> found;
    FindActorsInCircle(pos, wh.ownerRange, &found);
    const int newOwner = SourceOwner(firedBy);
    for (size_t n = 0; n < found.size(); ++n)
    {
        Actor& a = actors_[size_t(found[n])];
        if (a.info < 0 || !WarheadValidAgainst(wh, a, firedBy) || a.ownerIndex == newOwner)
            continue;
        if (wh.duration == 0)
            ChangeOwner(a.index, newOwner); // permanent
        else
        {
            if (!CombatOf(a).tempOwner)
                continue;
            // TemporaryOwnerManager.ChangeOwner
            if (a.tempOriginal < 0)
                a.tempOriginal = a.ownerIndex;
            a.tempRemaining = wh.duration;
            a.tempChanging = newOwner;
            ChangeOwner(a.index, newOwner);
        }
        a.current = Activity::SkipDoneActivities(a.current);
        if (a.current != NULL)
            a.current->Cancel(*this, a); // CancelActivity
    }
}

// GrantExternalConditionWarhead.DoImpact: the first ExternalCondition of the condition on each valid victim gets a
// token (Duration ticks; 0 permanent). Only the Targetable-switching one is modelled ("unit-captured").
void SimWorld::GrantConditionImpact(const Warhead& wh, WPos pos, int firedBy)
{
    std::vector<int> found;
    FindActorsInCircle(pos, wh.ownerRange, &found);
    for (size_t n = 0; n < found.size(); ++n)
    {
        Actor& a = actors_[size_t(found[n])];
        if (a.info < 0 || !WarheadValidAgainst(wh, a, firedBy))
            continue;
        CombatInfo& c = combat_[size_t(a.info)];
        if (c.captureCondition != wh.resource)
        {
            for (size_t k = 0; k < c.externals.size(); ++k)
                if (c.externals[k] == wh.resource)
                {
                    LogLine("simworld: GrantExternalCondition %s on %s (not ported)", wh.resource.c_str(), a.type.c_str());
                    SimAbort();
                }
            continue;
        }
        if (wh.duration > 0)
        {
            const int expires = worldTick_ + wh.duration;
            std::vector<int>::iterator it = a.capturedExpiries.begin();
            while (it != a.capturedExpiries.end() && *it < expires)
                ++it;
            a.capturedExpiries.insert(it, expires);
        }
        else
            a.capturedPermanent++;
        c.targetTypes = c.capturedTargetTypes; // Targetable@CAPTURED on, the normal one off
    }
}

// ExternalCondition.Tick: timed tokens with Expires < WorldTick are revoked (the target types switch back with the
// last one); TemporaryOwnerManager.Tick: the original owner back when the duration runs out (in the world only).
void SimWorld::DeviatorTraitsTick(Actor& a)
{
    CombatInfo& c = combat_[size_t(a.info)];
    if (!a.capturedExpiries.empty())
    {
        size_t expired = 0;
        while (expired < a.capturedExpiries.size() && a.capturedExpiries[expired] < worldTick_)
            ++expired;
        a.capturedExpiries.erase(a.capturedExpiries.begin(), a.capturedExpiries.begin() + long(expired));
        if (a.capturedExpiries.empty() && a.capturedPermanent == 0)
            c.targetTypes = c.freeTargetTypes;
    }
    if (c.tempOwner && a.inWorld && --a.tempRemaining == 0)
    {
        const int original = a.tempOriginal >= 0 ? a.tempOriginal : a.ownerIndex;
        a.tempChanging = original;
        ChangeOwner(a.index, original);
        a.current = Activity::SkipDoneActivities(a.current);
        if (a.current != NULL)
            a.current->Cancel(*this, a); // CancelActivity
    }
}

// Cloak.Cloaked: enabled (always here), not paused (GrantConditionOnDamageState -> PauseOnCondition), remainingTime <= 0.
bool SimWorld::Cloaked(const Actor& a) const
{
    const CombatInfo& c = CombatOf(a);
    return c.cloak && (c.cloakPauseStates & DamageStateOf(a)) == 0 && a.cloakRemaining <= 0;
}

// Cloak.IsVisible(self, viewer): not cloaked, allied with the viewer, or within range of an in-world DetectCloaked of a
// player allied with the viewer (the outpost's only while not "disabled": low power).
bool SimWorld::CloakVisible(const Actor& a, int viewer) const
{
    if (!Cloaked(a) || Relationship(a.ownerIndex, viewer) == 4)
        return true;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& d = actors_[i];
        if (!d.inWorld || d.info < 0 || d.ownerIndex < 0)
            continue;
        const CombatInfo& dc = CombatOf(d);
        if (!dc.detects || Relationship(d.ownerIndex, viewer) != 4 || (dc.detectGated && ActorDisabled(d)))
            continue;
        if (WPos::Diff(a.pos, d.pos).LengthSquared() <= int64_t(dc.detectRange) * dc.detectRange)
            return true;
    }
    return false;
}

// Cloak.Uncloak(CloakDelay) when UncloakOn has the type (1 Attack, 64 Damage, 128 Heal, 256 SelfHeal)
void SimWorld::CloakUncloak(Actor& a, int type)
{
    const CombatInfo& c = CombatOf(a);
    if (c.cloak && (c.cloakUncloakOn & type) != 0 && a.cloakRemaining < c.cloakDelay)
        a.cloakRemaining = c.cloakDelay;
}

// Cloak.Tick: remainingTime counts down while not paused (no docking actor cloaks here; no Move uncloak: PackBuilder)
void SimWorld::CloakTick(Actor& a)
{
    const CombatInfo& c = CombatOf(a);
    if ((c.cloakPauseStates & DamageStateOf(a)) == 0 && a.cloakRemaining > 0)
        a.cloakRemaining--;
}

static WPos LerpQuadratic(const WPos& a, const WPos& b, WAngle pitch, int mul, int div);

// NukePower.Activate (OpenRA.Mods.Common/Traits/SupportPowers/NukePower.cs): the NukeLaunch (Projectiles/NukeLaunch.cs)
// is added at the frame end, then the camera's RevealShroudEffect; the beacon draws nothing the sim sees.
void SimWorld::NukeActivate(int actor, WPos target)
{
    const Actor& a = actors_[size_t(actor)];
    const CombatInfo& c = CombatOf(a);
    CreepEffect m;
    m.kind = 4;
    m.removed = false;
    m.firedBy = PlayerActorSource(a.ownerIndex); // SourceActor = firedBy.PlayerActor
    m.weapon = c.nukeWeapon;
    m.nukeInfo = a.info;
    const WPos launch = c.nukeSkipAscent ? WPos::Make(0, 0, 0) : WPos::Add(a.pos, c.nukeLaunchOffset);
    m.delay = m.delayInfo = c.nukeMissileDelay;
    m.length = c.nukeFlightDelay; // impactDelay
    m.turn = c.nukeSkipAscent ? 0 : c.nukeFlightDelay / 2;
    const WVec offset = WVec::Make(0, 0, c.nukeVelocity * (c.nukeFlightDelay - m.turn));
    m.source = launch;
    m.target = WPos::Add(launch, offset);
    m.descendSource = WPos::Add(target, offset);
    m.descendTarget = target;
    m.pos = m.lastPos = c.nukeSkipAscent ? m.descendSource : m.source;
    m.trailTicks = c.nukeTrailDelay;
    m.ticks = 0;
    m.detonated = false;
    m.speed = m.angle = m.remainingBounces = 0;
    pendingEffects_.push_back(m);
    QueueFrameTask(FT_ADD_EFFECT, actor, int(pendingEffects_.size()) - 1);
    if (c.nukeCameraRange != 0)
    {
        FrameTask t;
        t.kind = FT_NUKE_CAMERA;
        t.actor = actor;
        t.arg = a.ownerIndex;
        t.cell = CPos::Make(0, 0, 0);
        t.pos = target;
        t.owner = a.ownerIndex;
        t.facing = t.speed = 0;
        frameTasks_.push_back(t);
    }
}

// NukeLaunch.Tick: the launch delay, the ascent to the turn, the descent; a trail SpriteEffect every TrailInterval
// ticks draws its sequence from SharedRandom (one sequence: Next(1), no draw); explodes at the impact delay or below
// DetonationAltitude while descending (Target.FromPos(pos), SourceActor the player actor).
void SimWorld::TickNukeLaunch(CreepEffect& m)
{
    if (m.delay-- > 0)
        return;
    const CombatInfo& c = combat_[size_t(m.nukeInfo)];
    const bool descending = m.ticks >= m.turn;
    if (!descending)
        m.pos = LerpQuadratic(m.source, m.target, WAngle::Make(0), m.ticks, m.turn);
    else
        m.pos = LerpQuadratic(m.descendSource, m.descendTarget, WAngle::Make(0), m.ticks - m.turn, m.length - m.turn);
    if (c.nukeTrailCount > 0 && --m.trailTicks < 0)
    {
        sharedRandom_.Next(c.nukeTrailCount); // trailSequences.Random(SharedRandom)
        m.trailTicks = c.nukeTrailInterval;
    }
    if (m.ticks == m.length || (descending && m.pos.z <= c.nukeDetonationAltitude))
    {
        // Explode(removeProjectile: ticks == impactDelay || RemoveMissileOnDetonation): removed at the frame end
        if (m.ticks == m.length || c.nukeRemoveOnDetonation)
            m.removed = true;
        if (!m.detonated)
        {
            m.detonated = true;
            const int weapon = m.weapon, firedBy = m.firedBy;
            const WPos pos = m.pos;
            WeaponImpact(weapon, pos, firedBy, NULL); // may not touch creepEffects_ (adds go to pendingEffects_)
        }
    }
    m.ticks++;
}

// FireClusterWarhead.DoImpact: the footprint's 'X' cells, then RandomClusterCount random 'x' cells (SharedRandom);
// FireProjectileAtCell: a terrain target valid for the weapon (in the map, "Ground"), Projectile.Create now (its
// draws), World.Add at the frame end. Only Bullet cluster weapons (DeathHandCluster).
void SimWorld::FireCluster(const Warhead& wh, WPos pos, int firedBy, const std::vector<int>& modifiers)
{
    const CPos center = CellContaining(pos);
    const int x0 = center.X() - (wh.clusterW - 1) / 2, y0 = center.Y() - (wh.clusterH - 1) / 2;
    std::vector<CPos> fixed, random;
    for (int j = 0, k = 0; j < wh.clusterH; ++j)
        for (int i = 0; i < wh.clusterW; ++i, ++k)
        {
            if (wh.resource[size_t(k)] == 'X')
                fixed.push_back(CPos::Make(x0 + i, y0 + j, 0));
            else if (wh.resource[size_t(k)] == 'x')
                random.push_back(CPos::Make(x0 + i, y0 + j, 0));
        }
    const Weapon& sub = weapons_[size_t(wh.clusterWeapon)];
    if (sub.projectile != 2)
    {
        LogLine("simworld: a FireCluster weapon without a Bullet (not ported)");
        SimAbort();
    }
    uint32_t ground = 0;
    for (size_t i = 0; i < combatNames_.size(); ++i)
        if (combatNames_[i] == "Ground")
            ground = uint32_t(1) << i;
    // the X cells, then each random x cell picked right before its projectile (the Bullet's draws interleave)
    const int count = wh.clusterCount == 0 || random.empty() ? 0 : wh.clusterCount < 0 ? int(random.size()) : wh.clusterCount;
    for (int i = 0; i < int(fixed.size()) + count; ++i)
    {
        const CPos cell = i < int(fixed.size()) ? fixed[size_t(i)] : random[size_t(sharedRandom_.Next(int(random.size())))];
        if (!CanStayInCell(cell) || (sub.validTargets & ground) == 0 || (sub.invalidTargets & ground) != 0)
            continue; // WeaponInfo.IsValidAgainst(Target.FromCell): Map.Contains, the terrain's TargetTypes
        CreepEffect b = MakeBullet(wh.clusterWeapon, firedBy, pos, CenterOfCell(cell));
        b.damageModifiers = modifiers;
        pendingEffects_.push_back(b);
        QueueFrameTask(FT_ADD_EFFECT, firedBy >= 0 ? firedBy : 0, int(pendingEffects_.size()) - 1);
    }
}

// WPos.LerpQuadratic (the decimal arithmetic is exact here: 64-bit, truncated toward zero)
static WPos LerpQuadratic(const WPos& a, const WPos& b, WAngle pitch, int mul, int div)
{
    const WPos ret = WPos::Lerp(a, b, mul, div);
    if (pitch.angle == 0)
        return ret;
    const int64_t num = int64_t(WPos::Diff(b, a).Length()) * pitch.Tan() * mul * (div - mul);
    const int64_t den = int64_t(1024) * div * div;
    return WPos::Make(ret.x, ret.y, int32_t((num + int64_t(ret.z) * den) / den));
}

// SonicBlast.Tick: removed at the frame end once past its length (that tick still moves and hits); an impact every
// DamageInterval ticks with the range falloff appended to the shooter's damage modifiers.
void SimWorld::TickSonicBlast(CreepEffect& b)
{
    const Weapon& w = weapons_[size_t(b.weapon)];
    if (b.ticks++ >= b.length)
        b.removed = true;
    b.lastPos = b.pos;
    b.pos = LerpQuadratic(b.source, b.target, WAngle::Make(0), b.ticks, b.length);
    WPos blocked;
    if (w.blockable && AnyBlockingActorsBetween(SourceOwner(b.firedBy), b.lastPos, b.pos, w.width, &blocked))
    {
        b.pos = blocked;
        b.length = b.ticks < b.length ? b.ticks : b.length;
    }
    if (b.ticks % w.sDamageInterval != 0)
        return;
    // GetFalloff: int2.Lerp between the steps around the distance from the source, 0 beyond the last
    const int distance = WPos::Diff(b.source, b.pos).Length();
    int falloff = 0, inner = w.sRange[0];
    for (size_t i = 1; i < w.sRange.size(); ++i)
    {
        const int outer = w.sRange[i];
        if (outer > distance)
        {
            falloff = w.sFalloff[i - 1] + (w.sFalloff[i] - w.sFalloff[i - 1]) * (distance - inner) / (outer - inner);
            break;
        }
        inner = outer;
    }
    std::vector<int> mods = b.damageModifiers; // copy: impacts may add effects
    mods.push_back(falloff);
    WeaponImpact(b.weapon, b.pos, b.firedBy, &mods);
}

// Bullet.Tick + ShouldExplode (blockable by walls; no trail draws: PackBuilder); true: Explode at *impact.
bool SimWorld::TickBullet(CreepEffect& b, WPos* impact)
{
    const Weapon& w = weapons_[size_t(b.weapon)];
    b.lastPos = b.pos;
    b.pos = LerpQuadratic(b.source, b.target, WAngle::Make(b.angle), b.ticks, b.length);
    *impact = b.pos;
    // Check for walls or other blocking obstacles (BlocksProjectiles, CMB6)
    WPos blocked;
    if (w.blockable && AnyBlockingActorsBetween(SourceOwner(b.firedBy), b.lastPos, b.pos, w.width, &blocked))
    {
        b.pos = *impact = blocked;
        return true;
    }
    const bool reached = b.ticks++ >= b.length;
    const bool bounce = b.remainingBounces > 0;
    if (reached && bounce)
    {
        if (!CanStayInCell(CellContaining(b.pos)))
            return true;
        if (AnyValidTargetsInRadius(b.pos, w.width, b.firedBy, w.bounceRelationships))
            return true;
        const WVec d = WPos::Diff(b.pos, b.source);
        b.target = WPos::Add(b.target, WVec::Make(d.x * w.bounceRangeModifier / 100, d.y * w.bounceRangeModifier / 100,
                                                  d.z * w.bounceRangeModifier / 100));
        b.target.z = 0; // target -= DistanceAboveTerrain(target) (flat map)
        const int len = WPos::Diff(b.target, b.pos).Length() / b.speed;
        b.length = len > 1 ? len : 1;
        b.ticks = 0;
        b.source = b.pos;
        b.remainingBounces--;
    }
    if (reached && !bounce)
        return true;
    if (b.pos.z < 0) // DistanceAboveTerrain
        return true;
    if (b.remainingBounces < w.bounceCount && AnyValidTargetsInRadius(b.pos, w.width, b.firedBy, w.bounceRelationships))
        return true;
    return false;
}

// Bullet.AnyValidTargetsInRadius(world, pos, Width, SourceActor, checkTargetType: true): an actor that
// is a valid target, of a blocking relationship, whose HitShape contains the position.
// (FindActorsOnCircle: the ActorMap bins decide which actors are seen at all, spatial.cpp.)
bool SimWorld::AnyValidTargetsInRadius(WPos pos, int radius, int firedBy, int relationships) const
{
    const int owner = SourceOwner(firedBy);
    std::vector<int> found;
    FindActorsInCircle(pos, radius + largestActorRadius_, &found);
    for (size_t n = 0; n < found.size(); ++n)
    {
        const size_t i = size_t(found[n]);
        const Actor& v = actors_[i];
        if (!TargetValidFor(ActorTarget(int(i)), firedBy))
            continue;
        if ((relationships & Relationship(owner, v.ownerIndex)) == 0)
            continue;
        const std::vector<Shape>& shapes = CombatOf(v).shapes;
        for (size_t k = 0; k < shapes.size(); ++k)
        {
            const Shape& h = shapes[k];
            // HitShape.DistanceFromEdge(victim, pos): origin = CenterPosition (no turrets)
            WVec d;
            if (pos.z > v.pos.z + h.top)
                d = WVec::Make(pos.x - v.pos.x, pos.y - v.pos.y, pos.z - (v.pos.z + h.top));
            else if (pos.z < v.pos.z + h.bottom)
                d = WVec::Make(pos.x - v.pos.x, pos.y - v.pos.y, pos.z - (v.pos.z + h.bottom));
            else
                d = WVec::Make(pos.x - v.pos.x, pos.y - v.pos.y, 0);
            if (h.type == 1)
            {
                if (d.Length() <= h.radius)
                    return true;
            }
            else
            {
                if (v.facing >= 0 && v.facing != 0)
                {
                    LogLine("simworld: a rectangle HitShape on a rotated actor (not ported)");
                    SimAbort();
                }
                const int ex = (d.x - h.cx < 0 ? h.cx - d.x : d.x - h.cx) - h.qx;
                const int ey = (d.y - h.cy < 0 ? h.cy - d.y : d.y - h.cy) - h.qy;
                if (ex <= 0 && ey <= 0)
                    return true;
            }
        }
    }
    return false;
}

// ------------------------------------------------------------------ damaged and destroyed actors

// Health.DamageState (the C# enum values): 1 Undamaged, 2 Light, 4 Medium, 8 Heavy, 16 Critical, 32 Dead
int SimWorld::DamageStateOf(const Actor& a) const
{
    const int64_t max = CombatOf(a).maxHp, hp = a.hp;
    if (hp == max)
        return 1;
    if (hp <= 0)
        return 32;
    if (hp * 100 < max * 25)
        return 16;
    if (hp * 100 < max * 50)
        return 8;
    if (hp * 100 < max * 75)
        return 4;
    return 2;
}

// Animation.PlayThen for an overlay (its tickFunc and `after` callback)
void SimWorld::OverlayPlayThen(Actor& a, size_t i, int seq, int callback)
{
    Actor::OverlayState& o = a.overlays[i];
    o.seq = seq;
    o.timeUntilNextFrame = CombatOf(a).overlays[i].seqTick[seq];
    o.frame = 0;
    o.hasFunc = true;
    o.callback = callback;
}

// WithDamageOverlay.PlayAnimation(animationState)
void SimWorld::OverlayPlay(Actor& a, size_t i, int state)
{
    const Overlay& info = CombatOf(a).overlays[i];
    Actor::OverlayState& o = a.overlays[i];
    if (!o.playing)
        return;
    state++;
    if (state < o.loopCount && info.seqExists[1])
    {
        o.animState = state;
        OverlayPlayThen(a, i, 1, 1);
    }
    else if (info.seqExists[2])
        OverlayPlayThen(a, i, 2, 2);
    else
        o.playing = false;
}

// WithDamageOverlay.StartAnimation
void SimWorld::OverlayStart(Actor& a, size_t i)
{
    const Overlay& info = CombatOf(a).overlays[i];
    Actor::OverlayState& o = a.overlays[i];
    o.delay = -1;
    o.loopCount = RandomInRange(sharedRandom_, info.loopCount);
    o.playing = true;
    if (info.seqExists[0])
    {
        o.animState = -1;
        OverlayPlayThen(a, i, 0, 1);
    }
    else
        OverlayPlay(a, i, -1);
}

// WithDamageOverlay.Damaged (INotifyDamage), every overlay in trait order
void SimWorld::OverlaysDamaged(Actor& a, int damage)
{
    if (a.overlays.empty())
        return;
    const int state = DamageStateOf(a);
    for (size_t i = 0; i < a.overlays.size(); ++i)
    {
        const Overlay& info = CombatOf(a).overlays[i];
        Actor::OverlayState& o = a.overlays[i];
        if (state < info.minState || state > info.maxState)
        {
            o.playing = false;
            continue;
        }
        if (damage < 0)
            continue;
        if (!o.playing && o.delay <= -1)
        {
            o.delay = RandomInRange(sharedRandom_, info.initialDelay);
            if (o.delay <= 0)
                OverlayStart(a, i);
        }
    }
}

// WithDamageOverlay.Tick
void SimWorld::OverlaysTick(Actor& a)
{
    for (size_t i = 0; i < a.overlays.size(); ++i)
    {
        const Overlay& info = CombatOf(a).overlays[i];
        Actor::OverlayState& o = a.overlays[i];
        if (o.delay < 0)
            continue;
        const int state = DamageStateOf(a);
        if (state < info.minState || state > info.maxState)
            o.delay = -1;
        else if (--o.delay <= 0)
            OverlayStart(a, i);
    }
}

// RenderSprites.Tick for the overlays' animations: Animation.Tick(40), callbacks included.
void SimWorld::OverlaysAnimTick(Actor& a)
{
    for (size_t i = 0; i < a.overlays.size(); ++i)
    {
        const Overlay& info = CombatOf(a).overlays[i];
        a.overlays[i].timeUntilNextFrame -= 40;
        while (a.overlays[i].timeUntilNextFrame <= 0)
        {
            Actor::OverlayState& o = a.overlays[i];
            if (o.hasFunc)
            {
                ++o.frame;
                if (o.frame >= info.seqLength[o.seq])
                {
                    o.frame = info.seqLength[o.seq] - 1;
                    o.hasFunc = false;
                    if (o.callback == 1)
                        OverlayPlay(a, i, o.animState);
                    else if (o.callback == 2)
                        o.playing = false;
                }
            }
            a.overlays[i].timeUntilNextFrame += a.overlays[i].seq < 0 ? 40 : info.seqTick[a.overlays[i].seq];
        }
    }
}

// INotifyKilled of an actor killed by damage, the simulation ones in trait order (PackBuilder checks
// FireProjectilesOnDeath before FireWarheadsOnDeath): FireProjectilesOnDeath, FireWarheadsOnDeath.
void SimWorld::OnKilled(Actor& victim, int attacker, int damage)
{
    const CombatInfo& c = CombatOf(victim);
    // UpdatesPlayerStatistics, GivesExperience, ScriptTriggers: the INotifyKilled order of every unit (^ExistsInWorld)
    if (script_)
        script_->CountKill(victim.index, attacker);
    if (victim.eco >= 0)
        GivesExperienceKilled(victim, attacker);
    if (script_)
        script_->OnKilled(victim.index, attacker);
    for (size_t k = 0; k <= c.deathProjectiles.size(); ++k)
    {
        // SpawnActorOnDeath's draw sits between the FireProjectilesOnDeath traits (PackBuilder: fpodBefore)
        if (victim.eco >= 0)
            SpawnOnKilled(victim, attacker, k);
        if (k == c.deathProjectiles.size())
            break;
        const DeathProjectiles& d = c.deathProjectiles[k];
        if (!victim.inWorld || !DeathTraitEnabled(victim, d.table)) // IsTraitDisabled || !self.IsInWorld
            continue;
        if (damage <= d.minDamage || damage >= d.maxDamage)
            continue;
        for (size_t j = 0; j < d.weapons.size(); ++j)
        {
            const int pieces = RandomInRange(sharedRandom_, d.pieces);
            const int range = sharedRandom_.Next(d.range[0], d.range[1]);
            for (int i = 0; i < pieces; ++i)
            {
                const WAngle yaw = WAngle::Make(sharedRandom_.Next(1024));
                const int facing = WAngle::Make(sharedRandom_.Next(1024)).Facing(); // ProjectileArgs.Facing (a Missile)
                // a husk that hit the ground sits below it: source = CenterPosition - (0, 0, DistanceAboveTerrain)
                const WPos source = victim.pos.z < 0 ? WPos::Make(victim.pos.x, victim.pos.y, 0) : victim.pos;
                PendingProjectile p;
                p.weapon = d.weapons[j];
                p.firedBy = victim.index;
                p.facing = facing;
                p.source = source;
                p.target = WPos::Add(source, RotateYaw(WVec::Make(range, 0, 0), yaw));
                pendingProjectiles_.push_back(p);
                QueueFrameTask(FT_PROJECTILE, victim.index, int(pendingProjectiles_.size()) - 1);
            }
        }
    }
    // Carryall.Killed / Cargo.Killed (after the SpawnActorOnDeaths; a carryall holds either a carried unit or
    // passengers): the carried unit is put at the carryall's cell and killed by the attacker; the passengers are
    // killed (no EjectOnDeath in the air); then UnreserveCarryable.
    if (victim.carrying && victim.cargo >= 0)
    {
        Actor& c = actors_[size_t(victim.cargo)];
        victim.carrying = false;
        victim.cargo = -1;
        if (!c.isDead)
        {
            SetPosition(c, CellContaining(victim.pos), c.fromSub);
            InflictDamage(c, attacker, MaxHp(c), 0, true); // Actor.Kill
        }
    }
    else if (victim.cargo >= 0)
        UnreserveCarryable(victim);
    if (!victim.passengers.empty())
    {
        if (victim.eco >= 0 && EcoOf(victim).ejectOnDeath)
        {
            LogLine("simworld: %s killed with passengers and EjectOnDeath (not modelled)", victim.type.c_str());
            SimAbort();
        }
        const std::vector<int> passengers = victim.passengers;
        victim.passengers.clear();
        for (size_t i = 0; i < passengers.size(); ++i)
        {
            Actor& p = actors_[size_t(passengers[i])];
            if (!p.isDead)
                InflictDamage(p, attacker, MaxHp(p), 0, true);
        }
    }
    FireDeathWeapons(victim, attacker);
    if (victim.eco >= 0 && EcoOf(victim).storage != 0)
    {
        // StoresPlayerResources.Killed: player.TakeResources(Stored) (no draws: its INotifyKilled order is free)
        EcoPlayer& p = players_[size_t(victim.ownerIndex)];
        const int stored = p.capacity == 0 ? 0 : int(int64_t(EcoOf(victim).storage) * p.resources / p.capacity);
        if (p.resources >= stored)
            p.resources -= stored;
    }
}

// ------------------------------------------------------------------ ActorSpawnManager

// ActorSpawnManager.Tick (the world actor's ITick, before LuaScript)
void SimWorld::SpawnManagerTick()
{
    SpawnManager& m = spawnManager_;
    if (!m.present || !m.enabled)
        return;
    if (--m.initialDelay > 0)
        return;
    if (m.maximum < 1 || m.actorsPresent >= m.maximum)
        return;
    if (--m.spawnCountdown > 0 && m.actorsPresent >= m.minimum)
        return;

    // GetRandomSpawnPoint: ActorsWithTrait<ActorSpawner> (actor order), enabled, matching types.
    struct Pick
    {
        static int Point(SimWorld& w)
        {
            std::vector<int> points;
            for (size_t i = 0; i < w.actors_.size(); ++i)
            {
                const Actor& a = w.actors_[i];
                if (Disposed(a) || a.eco < 0 || !w.CreepOf(a).spawner)
                    continue;
                const std::vector<std::string>& t = w.CreepOf(a).spawnerTypes;
                bool match = t.empty();
                for (size_t k = 0; k < t.size() && !match; ++k)
                    for (size_t j = 0; j < w.spawnManager_.types.size(); ++j)
                        if (t[k] == w.spawnManager_.types[j])
                            match = true;
                if (match)
                    points.push_back(int(i));
            }
            return points.empty() ? -1 : points[size_t(w.sharedRandom_.Next(int(points.size())))];
        }
    };
    int point = Pick::Point(*this);
    if (point < 0)
        return;
    m.spawnCountdown = RandomInRange(sharedRandom_, m.interval);
    do
    {
        QueueFrameTask(FT_SPAWN_CREEP, point, 0); // SpawnActor
        m.actorsPresent++;
        point = Pick::Point(*this);
    } while (m.actorsPresent < m.minimum && point >= 0);
    // shortcut: C# would throw on a null spawn point inside the loop (Minimum > 1 with no spawner left)
}

// Sandworm.Disposing
void SimWorld::WormDisposing(Actor& a)
{
    if (a.eco < 0 || !CreepOf(a).worm || a.wormDisposed)
        return;
    spawnManager_.actorsPresent--;
    a.wormDisposed = true;
}

// ------------------------------------------------------------------ Wanders + Sandworm

// WorldExtensions.WithPathFrom: PathExistsForLocomotor (terrain only) from the actor's cell.
bool SimWorld::WormPathExists(const Actor& a, CPos to) const
{
    const HierarchicalPathFinder* hpf = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)].hpfNone;
    return hpf && hpf->PathExists(CellContaining(a.pos), to);
}

// INotifyBecomingIdle: Wanders.OnBecomingIdle
void SimWorld::WormBecomingIdle(Actor& a)
{
    const CreepInfo& c = CreepOf(a);
    a.wanderCountdown = sharedRandom_.Next(c.minMoveDelay, c.maxMoveDelay);
}

// Wanders.TickIdle -> PickTargetLocation -> Sandworm.DoAction
void SimWorld::WandersTickIdle(Actor& a)
{
    const CreepInfo& c = CreepOf(a);
    if (--a.wanderCountdown > 0)
        return;
    const WAngle yaw = WAngle::FromFacing(sharedRandom_.Next(255));
    const WPos target = WPos::Add(a.pos, RotateYaw(WVec::Make(0, -1024 * a.effectiveMoveRadius, 0), yaw));
    const CPos cell = CellContaining(target);
    if (!CanStayInCell(cell))
    {
        if (++a.ticksIdle % c.reduceDelay == 0)
            a.effectiveMoveRadius--;
        return;
    }
    a.ticksIdle = 0;
    a.effectiveMoveRadius = c.wanderRadius;

    // Sandworm.DoAction
    a.wormMovingToTarget = false;
    RescanForTargets(a);
    if (a.wormMovingToTarget)
        return;
    // mobile.MoveWithinRange(Target.FromCell(cell, SubCell.Any), WDist.FromCells(1))
    const SimTarget t = SimTarget::FromPos(CenterOfCell(cell));
    QueueActivity(a, true, Own(a, new MoveWithinRangeActivity(*this, a, t, 0, 1024, CenterOfCell(cell))));
}

// Sandworm.Tick
void SimWorld::SandwormTick(Actor& a)
{
    if (--a.wormCountdown > 0 || a.wormAttacking || !a.inWorld)
        return;
    RescanForTargets(a);
}

// AttackBase.HasAnyValidWeapons(Target.FromActor(target), reloadingIsInvalid) for AttackSwallow.
bool SimWorld::AttackHasAnyValidWeapons(Actor& a, int target, bool reloadingIsInvalid)
{
    if (CombatOf(a).swallow && !CanEnterCell(a, actors_[size_t(target)].cell, BLOCK_NONE))
        return false;
    return HasAnyValidWeapons(a, ActorTarget(target), reloadingIsInvalid);
}

bool SimWorld::SwallowCanEnter(const Actor& self, int target)
{
    return CanEnterCell(self, actors_[size_t(target)].cell, BLOCK_NONE);
}

// Sandworm.RescanForTargets (FindActorsInCircle in ActorMap bin order, spatial.cpp).
void SimWorld::RescanForTargets(Actor& a)
{
    const CreepInfo& c = CreepOf(a);
    a.wormCountdown = c.rescan;

    // If close enough, we don't care about other actors (C#).
    std::vector<int> found;
    FindActorsInCircle(a.pos, c.ignoreNoise, &found);
    for (size_t n = 0; n < found.size(); ++n)
    {
        const size_t i = size_t(found[n]);
        const Actor& t = actors_[i];
        if (!WormPathExists(a, CellContaining(t.pos)))
            continue;
        if (!AttackHasAnyValidWeapons(a, int(i), false))
            continue;
        // AttackBase.AttackTarget(target, AutoTarget, queued: false, allowMove: true)
        const SimTarget target = ActorTarget(int(i));
        if (!TargetValidFor(target, a.index))
            return;
        QueueActivity(a, false, Own(a, new AttackActivity(*this, a, target, true, false)));
        return;
    }

    // The noise of the AttractsWorms actors in range.
    WVec noise = WVec::Make(0, 0, 0);
    FindActorsInCircle(a.pos, c.maxSearch, &found);
    for (size_t n = 0; n < found.size(); ++n)
    {
        const size_t i = size_t(found[n]);
        const Actor& t = actors_[i];
        if (t.eco < 0)
            continue;
        if (!WormPathExists(a, CellContaining(t.pos)))
            continue;
        const CreepInfo& tc = CreepOf(t);
        if (!tc.attracts || !CanEnterCell(a, t.cell, BLOCK_NONE))
            continue;
        // AttractsWorms.AttractionAtPosition
        const WVec d = WPos::Diff(t.pos, a.pos);
        const int length = d.Length();
        if (length > tc.awRange.back() || length == 0)
            continue;
        const WVec direction = DivV(WVec::Make(1024 * d.x, 1024 * d.y, 1024 * d.z), length);
        int percentage = 0;
        int inner = tc.awRange[0];
        for (size_t k = 1; k < tc.awRange.size(); ++k)
        {
            const int outer = tc.awRange[k];
            if (outer > length)
            {
                percentage = Lerp(tc.awFalloff[k - 1], tc.awFalloff[k], length - inner, outer - inner);
                break;
            }
            inner = outer;
        }
        const WVec v = DivV(WVec::Make(direction.x * tc.intensity * percentage, direction.y * tc.intensity * percentage,
                                       direction.z * tc.intensity * percentage), 100);
        noise = WVec::Make(noise.x + v.x, noise.y + v.y, noise.z + v.z);
    }
    if (noise.x == 0 && noise.y == 0 && noise.z == 0)
        return;

    CPos moveTo = CellContaining(WPos::Add(a.pos, noise));
    while (!CanStayInCell(moveTo) || !CanEnterCell(a, moveTo, BLOCK_NONE))
    {
        if (moveTo.bits == a.cell.bits)
        {
            if (a.current)
                a.current->Cancel(*this, a);
            a.current = Activity::SkipDoneActivities(a.current); // Actor.CurrentActivity
            return;
        }
        noise = DivV(noise, 2);
        moveTo = CellContaining(WPos::Add(a.pos, noise));
    }
    if (moveTo.bits == a.cell.bits)
    {
        if (a.current)
            a.current->Cancel(*this, a);
        a.current = Activity::SkipDoneActivities(a.current); // Actor.CurrentActivity
        return;
    }
    QueueActivity(a, false, Own(a, new MoveActivity2(moveTo, 3, false))); // mobile.MoveTo(moveTo, 3)
    a.wormMovingToTarget = true;
}

// AttackSwallow.DoAttack
void SimWorld::SwallowDoAttack(Actor& self, const SimTarget& t)
{
    // AttackFrontal.CanAttack: AttackBase.CanAttack + TargetInFiringArc
    bool can = t.type == SimTarget::ACTOR && self.inWorld && TargetValidFor(t, self.index);
    if (can)
        can = AttackHasAnyValidWeapons(self, t.actor, true) && TargetInFiringArc(self, t);
    if (!can)
    {
        if (self.current)
            self.current->Cancel(*this, self); // self.CancelActivity()
        self.current = Activity::SkipDoneActivities(self.current); // Actor.CurrentActivity
        return;
    }
    if (!ArmamentValidFor(self, t, true)) // ChooseArmamentsForTarget(target, true).FirstOrDefault()
        return;
    if (!TargetInRange(t, self.pos, ArmamentMaxRange(self)))
        return;
    QueueActivity(self, false, Own(self, new SwallowActorActivity(t.actor)));
}

bool SwallowActorActivity::Tick(SimWorld& w, SimActor& self)
{
    return w.SwallowTick(self, this, target_, &stance_, &countdown_, &burrow_);
}

// SwallowActor.Tick (the "attacking" condition is cosmetic here: idle animation, sound, trails)
bool SimWorld::SwallowTick(Actor& self, Activity* act, int target, int* stance, int* countdown, CPos* burrow)
{
    (void)act;
    const CombatInfo& cb = CombatOf(self);
    if (*stance == 0)
    {
        *stance = 1;
        *countdown = cb.attackDelay;
        *burrow = self.cell;
        return false;
    }
    if (*stance == 1)
    {
        if (--*countdown > 0)
            return false;
        const CPos targetLocation = actors_[size_t(target)].cell;
        const CVec d = CPosDiff(*burrow, targetLocation);
        if (d.Length() > 1) // the target has moved too far away
            return true;
        if (!CanEnterCell(self, targetLocation, BLOCK_NONE)) // the target reached solid ground
            return true;

        // ActorMap.GetActorsAt(targetLocation), valid for the weapon
        std::vector<uint32_t> ids;
        std::vector<int> subs;
        map_.GetInfluenceAt(targetLocation, &ids, &subs);
        std::vector<int> victims;
        const Weapon* w = ActorWeapon(self);
        for (size_t i = 0; i < ids.size(); ++i)
        {
            const int v = int(ids[i]) - 1; // ActorMap slots follow the actor list
            if (v == self.index || v < 0 || v >= int(actors_.size()))
                continue;
            bool dup = false;
            for (size_t k = 0; k < victims.size(); ++k)
                dup = dup || victims[k] == v;
            if (!dup && w && WeaponValidAgainstTarget(self, *w, ActorTarget(v)))
                victims.push_back(v);
        }
        if (victims.empty())
            return true;

        *stance = 2;
        *countdown = cb.returnDelay;
        self.wormAttacking = true;

        // AttackTargets
        for (size_t i = 0; i < victims.size(); ++i)
            QueueFrameTask(FT_SWALLOW, victims[i], 0);
        SetPosition(self, targetLocation, SUBCELL_ANY);
        CheckFire(self, ActorTarget(target), false, false);
        return false;
    }
    if (--*countdown > 0)
        return false;
    self.wormAttacking = false;
    // There is a chance that the worm would just go away after attacking (C#).
    if (sharedRandom_.Next(100) <= CreepOf(self).chanceToDisappear)
    {
        if (self.current)
            self.current->Cancel(*this, self);
        self.current = Activity::SkipDoneActivities(self.current); // Actor.CurrentActivity
        QueueFrameTask(FT_DISPOSE_ACTOR, self.index, 0); // AddFrameEndTask(w => self.Dispose())
    }
    return true;
}

// RevealOnFire.Attacking: the attacker is revealed to the target's owner (and its allies).
void SimWorld::RevealOnFire(Actor& a, const SimTarget& t)
{
    if (CombatOf(a).cloak)
        CloakUncloak(a, 1); // Cloak.Attacking (INotifyAttack, as RevealOnFire)
    const Reveal& v = reveal_[size_t(a.index)];
    if (!v.onFire)
        return;
    int player = -1;
    if (t.type == SimTarget::ACTOR)
        player = actors_[size_t(t.actor)].ownerIndex;
    else if (t.type == SimTarget::FROZEN && !actors_[size_t(t.actor)].isDead)
        player = actors_[size_t(t.actor)].ownerIndex;
    if (player < 0 || (script_ && script_->WinState(player) != MissionScript::WIN_UNDEFINED))
        return;
    FrameTask f;
    f.kind = FT_REVEAL;
    f.actor = a.index;
    f.arg = player;
    f.cell = a.cell;
    f.pos = a.pos;
    frameTasks_.push_back(f);
}

} // namespace openra_port
