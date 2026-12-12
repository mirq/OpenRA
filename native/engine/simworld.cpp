// engine/simworld.cpp -- see simworld.h. Functions cite their C# source.
#include "simworld.h"
#include "ecoact.h"

#include <algorithm>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "movestep.h"
#include "../script/mission.h"

namespace openra_port {

namespace {
struct DelayedDone
{
    bool operator()(const SimActor::DelayedFire& d) const { return d.ticks <= 0; }
};
} // namespace

namespace {

struct Reader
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
};

bool ReadEntry(const PackFile& pack, const char* name, uint32_t type, std::vector<uint8_t>* buf)
{
    const int idx = pack.FindEntry(name);
    if (idx < 0 || pack.EntryType(idx) != type)
        return false;
    buf->resize(pack.EntrySize(idx));
    return !buf->empty() && pack.ReadEntryConst(idx, &(*buf)[0], buf->size());
}

inline int32_t WMul(int32_t a, int32_t b) { return int32_t(uint32_t(a) * uint32_t(b)); }
inline int32_t WAdd(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }
WVec AddV(const WVec& a, const WVec& b) { return WVec::Make(WAdd(a.x, b.x), WAdd(a.y, b.y), WAdd(a.z, b.z)); }

// int2.Lerp(int a, int b, int mul, int div)
int LerpInt(int a, int b, int mul, int div) { return a + (b - a) * mul / div; }

// Util.QuantizeFacing / IndexFacing
WAngle QuantizeFacing(WAngle facing, int facings)
{
    if (facings == 0)
        return facing;
    const int step = 1024 / facings;
    const int a = (facing.angle + step / 2) & 1023;
    return WAngle::Make(a / step * step);
}

// Exts.ISqrt(n, Ceiling)
int ISqrtCeiling(int n)
{
    int r = int(ISqrt64(uint64_t(n)));
    if (r * r < n)
        ++r;
    return r;
}

} // namespace

// Util.ApplyPercentageModifiers: decimal arithmetic is exact here, so (int)(n * prod(p) / 100^k)
// with truncation toward zero. shortcut: 64-bit intermediate, enough for the handful of
// modifiers the supported rules apply (asserted).
int ApplyPercentageModifiers(int number, const int* percentages, int count)
{
    int64_t num = number, den = 1;
    for (int i = 0; i < count; ++i)
    {
        num *= percentages[i];
        den *= 100;
        if (num > (int64_t(1) << 50) || num < -(int64_t(1) << 50) || den > (int64_t(1) << 50))
        {
            LogLine("simworld: ApplyPercentageModifiers overflow (%d modifiers)", count);
            SimAbort();
        }
    }
    return int(num / den);
}

SimWorld::SimWorld()
    : mapW_(0), mapH_(0), heuristicWeight_(100), subCellCount_(0), defaultSubCell_(0), largestActorRadius_(0),
      worldTick_(0), sharedRandom_(0), effectSeq_(0), conditionTokens_(0), botRandom_(0)
{
    script_ = NULL;
    nextTriggerId_ = 0;
    memset(&world_, 0, sizeof(world_));
    memset(bounds_, 0, sizeof(bounds_));
}

SimWorld::~SimWorld()
{
    delete script_; // first: closing the Lua state releases nothing of the world
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        for (size_t k = 0; k < actors_[i].activities.size(); ++k)
            delete actors_[i].activities[k];
        delete actors_[i].ctx;
    }
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        delete locomotors_[l].hpfNone;
        delete locomotors_[l].hpfImmovable;
    }
}

// ------------------------------------------------------------------ loading

// "pathing" PTH1, big-endian: u16 PathFinderInfo.HeuristicWeightPercentage (Math.Max(100, ..)),
// u8 Grid.SubCellOffsets.Length, u8 locomotorCount (world entry order); per locomotor
// i16 min TerrainSpeeds cost, u8 SharesCell.
bool SimWorld::LoadPathing(const PackFile& pack, char* err, size_t errLen)
{
    std::vector<uint8_t> buf;
    if (!ReadEntry(pack, "pathing", PACK_TYPE_PTH1, &buf))
    {
        snprintf(err, errLen, "pathing entry missing (rebuild the mission pack)");
        return false;
    }
    Reader r = { &buf[0], &buf[0] + buf.size(), true };
    heuristicWeight_ = r.U16();
    subCellCount_ = r.U8();
    if (r.U8() != int(locomotors_.size()))
        r.ok = false;
    for (size_t l = 0; l < locomotors_.size() && r.ok; ++l)
    {
        locomotors_[l].cheapestCost = int16_t(r.S16());
        locomotors_[l].sharesCell = r.U8() != 0;
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "pathing entry inconsistent");
        return false;
    }
    return true;
}

// "combat" CMB4: the layout is documented in PackBuilder/D2kCombat.cs. The map actors' records,
// then the templates' (actor types the world may create, see economy.cpp).
bool SimWorld::LoadCombat(const PackFile& pack, char* err, size_t errLen)
{
    std::vector<uint8_t> buf;
    if (!ReadEntry(pack, "combat", PACK_TYPE_CMBC, &buf))
    {
        snprintf(err, errLen, "combat entry missing (rebuild the mission pack)");
        return false;
    }
    Reader r = { &buf[0], &buf[0] + buf.size(), true };
    const int subCells = r.U8();
    if (subCells != subCellCount_)
        r.ok = false;
    for (int i = 0; i < subCells && r.ok; ++i)
        subCellOffsets_.push_back(r.Vec());
    defaultSubCell_ = r.U8();
    largestActorRadius_ = r.S32();
    largestBlockingRadius_ = r.S32(); // CMB6
    const int32_t seed = r.S32();
    const int32_t preTickDraws = r.S32();
    const int nameCount = r.U8();
    for (int i = 0; i < nameCount; ++i)
        combatNames_.push_back(r.Str());

    weapons_.resize(size_t(r.U8()));
    for (size_t i = 0; i < weapons_.size() && r.ok; ++i)
    {
        Weapon& w = weapons_[i];
        w.name = r.Str();
        w.range = r.S32();
        w.minRange = r.S32();
        w.reloadDelay = r.S32();
        w.burst = r.S32();
        const int nd = r.U8();
        for (int k = 0; k < nd; ++k)
            w.burstDelays.push_back(r.S32());
        w.validTargets = uint32_t(r.S32());
        w.invalidTargets = uint32_t(r.S32());
        w.canTargetSelf = r.U8() != 0;
        w.projectile = r.U8();
        w.inaccuracy = w.inaccuracyType = 0;
        w.speedMin = w.speedMax = w.angleMin = w.angleMax = 0;
        w.blockable = false;
        if (w.projectile == 1)
        {
            w.inaccuracy = r.S32();
            w.inaccuracyType = r.U8();
        }
        else if (w.projectile == 2)
        {
            w.speedMin = r.S32();
            w.speedMax = r.S32();
            w.angleMin = r.S32();
            w.angleMax = r.S32();
            w.inaccuracy = r.S32();
            w.inaccuracyType = r.U8();
            w.bounceCount = r.S32();
            w.bounceRangeModifier = r.S32();
            w.width = r.S32();
            w.bounceRelationships = r.U8();
            w.blockable = r.U8() != 0; // CMB6
        }
        else if (w.projectile == 3)
        {
            // Missile (CMB7)
            w.mSpeed = r.S32();
            w.mMinLaunchSpeed = r.S32();
            w.mMaxLaunchSpeed = r.S32();
            w.mMinLaunchAngle = r.S32();
            w.mMaxLaunchAngle = r.S32();
            w.mAcceleration = r.S32();
            w.mArm = r.S32();
            w.blockable = r.U8() != 0;
            w.width = r.S32();
            w.inaccuracy = r.S32();
            w.inaccuracyType = r.U8();
            w.mLockOnInaccuracy = r.S32();
            w.mLockOnProbability = r.S32();
            w.mHRot = r.S32();
            w.mVRot = r.S32();
            w.mGravity = r.S32();
            w.mRangeLimit = r.S32();
            w.mExplodeWhenEmpty = r.U8() != 0;
            w.mCruiseAltitude = r.S32();
            w.mHomingDelay = r.S32();
            w.mAllowSnapping = r.U8() != 0;
            w.mCloseEnough = r.S32();
        }
        else if (w.projectile == 4)
        {
            w.sSpeedCount = r.U8();
            w.speedMin = r.S32();
            w.speedMax = r.S32();
            w.sDamageInterval = r.S32();
            w.sMinDistance = r.S32();
            w.width = r.S32();
            w.inaccuracy = r.S32();
            w.inaccuracyType = r.U8();
            w.blockable = r.U8() != 0;
            const int steps = r.U8();
            for (int k = 0; k < steps && r.ok; ++k)
            {
                w.sFalloff.push_back(r.S32());
                w.sRange.push_back(r.S32());
            }
            if (w.sDamageInterval <= 0 || steps < 1)
                r.ok = false;
        }
        else if (w.projectile == 5)
        {
            w.gVelocity = r.Vec(); // GravityBomb (CMB11)
            w.gAcceleration = r.Vec();
        }
        else if (w.projectile != 0)
            r.ok = false;
        w.warheads.resize(size_t(r.U8()));
        for (size_t k = 0; k < w.warheads.size() && r.ok; ++k)
        {
            Warhead& wh = w.warheads[k];
            wh.kind = r.U8();
            if (wh.kind == 2)
                continue;
            if (wh.kind == 8)
            {
                // CreateEffect with an Inaccuracy: the checks before its SharedRandom draw
                wh.inaccuracy = r.S32();
                wh.impactActors = r.U8() != 0;
                wh.validTargets = uint32_t(r.S32());
                wh.invalidTargets = uint32_t(r.S32());
                wh.validRelationships = r.U8();
                wh.affectsParent = r.U8() != 0;
                wh.airThreshold = r.S32();
                continue;
            }
            if (wh.kind == 9)
            {
                // DestroyResource: Size outer, inner, AirThreshold
                wh.sizeOuter = r.S32();
                wh.sizeInner = r.S32();
                wh.airThreshold = r.S32();
                continue;
            }
            if (wh.kind == 4)
            {
                wh.damage = r.S32(); // DamagesConcrete
                continue;
            }
            if (wh.kind == 3)
            {
                // CreateResource (plan P9): Size outer, inner; the resource type
                wh.sizeOuter = r.S32();
                wh.sizeInner = r.S32();
                wh.resource = r.Str();
                continue;
            }
            if (wh.kind == 7)
            {
                // FireCluster: weapon, RandomClusterCount, Dimensions, footprint ('X' always, 'x' random)
                wh.clusterWeapon = r.U8();
                wh.clusterCount = r.S32();
                wh.clusterW = r.S32();
                wh.clusterH = r.S32();
                wh.resource = r.Str();
                if (int(wh.resource.size()) != wh.clusterW * wh.clusterH)
                    r.ok = false;
                continue;
            }
            if (wh.kind == 5 || wh.kind == 6)
            {
                if (wh.kind == 6)
                    wh.resource = r.Str();
                wh.ownerRange = r.S32();
                wh.duration = r.S32();
                wh.validTargets = uint32_t(r.S32());
                wh.invalidTargets = uint32_t(r.S32());
                wh.validRelationships = r.U8();
                continue;
            }
            if (wh.kind != 1)
            {
                r.ok = false;
                break;
            }
            wh.damage = r.S32();
            const int n = r.U8();
            for (int j = 0; j < n; ++j)
                wh.range.push_back(r.S32());
            for (int j = 0; j < n; ++j)
                wh.falloff.push_back(r.S32());
            wh.damageTypes = uint32_t(r.S32());
            wh.calcType = r.U8();
            wh.validTargets = uint32_t(r.S32());
            wh.invalidTargets = uint32_t(r.S32());
            wh.validRelationships = r.U8();
            wh.affectsParent = r.U8() != 0;
            const int nv = r.U8();
            for (int j = 0; j < nv; ++j)
            {
                wh.versusArmor.push_back(r.U8());
                wh.versusPercent.push_back(r.S32());
            }
            if (n == 0)
                r.ok = false;
        }
    }

    if (r.U16() != int(actors_.size()))
        r.ok = false;
    const size_t mapActors = actors_.size();
    size_t records = mapActors;
    combat_.resize(records);
    for (size_t i = 0; r.ok; ++i)
    {
        if (i == mapActors)
        {
            templateCombatBase_ = int(mapActors);
            records = mapActors + size_t(r.U8());
            combat_.resize(records);
        }
        if (i >= records)
            break;
        CombatInfo& c = combat_[i];
        c.initHp = r.S32();
        c.maxHp = r.S32();
        c.hitShape = r.U8();
        c.hitRadius = r.S32();
        const int np = r.U8();
        for (int k = 0; k < np; ++k)
        {
            const int32_t x = r.S32(), y = r.S32(), z = r.S32();
            c.targetablePositions.push_back(WPos::Make(x, y, z));
        }
        c.armor = r.S16();
        c.targetTypes = uint32_t(r.S32());
        c.landedTargetTypes = c.targetTypes; // an aircraft switches between these and its airborne ones
        c.alwaysTurnInPlace = r.U8() != 0;
        c.quantizedFacings = r.S16();
        c.cameraPitch = r.S16();
        c.classicFudge = r.U8() != 0;

        c.hasAutoTarget = r.U8() != 0;
        c.initStance = 0;
        if (c.hasAutoTarget)
        {
            c.initStance = r.U8();
            c.atAllowMovement = r.U8() != 0;
            c.atAllowTurning = r.U8() != 0;
            c.atScanOnIdle = r.U8() != 0;
            c.atScanRadius = r.S32();
            c.atMinScan = r.S32();
            c.atMaxScan = r.S32();
            const int n = r.U8();
            for (int k = 0; k < n; ++k)
            {
                c.prioPriority.push_back(r.S32());
                c.prioValid.push_back(uint32_t(r.S32()));
                c.prioInvalid.push_back(uint32_t(r.S32()));
                c.prioRelationships.push_back(r.U8());
                c.prioAttackMoveOff.push_back(uint8_t(r.U8()));
            }
        }

        const int attackKind = r.U8();
        c.hasAttack = attackKind != 0;
        c.swallow = attackKind == 2;
        c.attackFollow = attackKind == 3; // AttackTurreted (CMB6)
        c.bomber = attackKind == 4;       // AttackBomber (CMB11)
        if (attackKind > 4)
            r.ok = false;
        c.attackDelay = c.returnDelay = 0;
        c.weapon = -1;
        c.targetRelationships = 0;
        c.turretIsTakeCover = false;
        c.opportunityFire = c.persistentTargeting = c.pausedByMake = c.pausedByLowPower = false;
        c.targetFrozenActors = c.forceFireIgnoresActors = false;
        c.rangeMargin = 0;
        c.hasTurret = false;
        c.turretTurnSpeed = c.turretInitialFacing = c.realignDelay = c.turretFacings = c.turretInitLocal = 0;
        c.turretOffset = WVec::Make(0, 0, 0);
        if (c.hasAttack)
        {
            c.facingTolerance = r.S16();
            const int flags = r.U8(); // CMB7
            c.targetFrozenActors = (flags & 1) != 0;
            c.forceFireIgnoresActors = (flags & 2) != 0;
            if (c.swallow)
            {
                c.attackDelay = r.S32(); // AttackSwallow
                c.returnDelay = r.S32();
            }
            if (c.attackFollow)
            {
                c.opportunityFire = r.U8() != 0;
                c.persistentTargeting = r.U8() != 0;
                c.rangeMargin = r.S32();
                const int pause = r.U8(); // bit 0 build-incomplete, bit 1 low power (CMB7)
                c.pausedByMake = (pause & 1) != 0;
                c.pausedByLowPower = (pause & 2) != 0;
            }
            const int arms = r.U8();
            for (int k = 0; k < arms && r.ok; ++k)
            {
                CombatInfo::Arm arm;
                arm.weapon = r.U8();
                const int nb = r.U8();
                for (int b = 0; b < nb; ++b)
                    arm.barrels.push_back(r.Vec());
                if (arm.barrels.empty())
                    arm.barrels.push_back(WVec::Make(0, 0, 0));
                arm.targetRelationships = r.U8();
                const int fireDelay = r.S32();
                arm.turret = r.U8();
                arm.recoil = r.S32();
                arm.recoilRecovery = r.S32();
                arm.fireDelay = fireDelay;
                if (arm.turret == 2)
                {
                    if (c.hasTurret)
                        r.ok = false; // one Turreted per actor
                    c.hasTurret = true;
                    c.turretTurnSpeed = r.S32();
                    c.turretInitialFacing = r.S32();
                    c.realignDelay = r.S32();
                    c.turretOffset = r.Vec();
                    c.turretFacings = r.S32();
                    c.turretInitLocal = r.S32();
                }
                if (arm.weapon >= int(weapons_.size()) || fireDelay < 0 || arm.turret > 2)
                    r.ok = false;
                c.targetRelationships |= arm.targetRelationships;
                if (k == 0)
                {
                    c.weapon = arm.weapon;
                    c.turretIsTakeCover = arm.turret == 1;
                }
                c.arms.push_back(arm);
            }
            if (c.attackFollow && !c.hasTurret)
                r.ok = false; // a Turreted without an AttackTurreted (siege_tank, CMB7) never turns
        }

        c.hasTakeCover = r.U8() != 0;
        if (c.hasTakeCover)
        {
            c.tcDuration = r.S32();
            c.tcSpeedModifier = r.S32();
            c.tcDamageTriggers = uint32_t(r.S32());
            const int n = r.U8();
            for (int k = 0; k < n; ++k)
            {
                c.tcModTypes.push_back(uint32_t(r.S32()));
                c.tcModPercent.push_back(r.S32());
            }
            c.tcProneOffset = r.Vec();
            c.tcTurretOffset = r.Vec();
        }

        const int nt = r.U8();
        for (int k = 0; k < nt; ++k)
        {
            c.terrainModIndex.push_back(r.U8());
            c.terrainModPercent.push_back(r.S16());
        }

        c.hasInfantryBody = r.U8() != 0;
        if (c.hasInfantryBody)
        {
            c.minIdleDelay = r.S32();
            c.maxIdleDelay = r.S32();
            const int n = r.U8();
            for (int k = 0; k < n; ++k)
            {
                c.idleLength.push_back(r.S32());
                c.idleTick.push_back(r.S32());
            }
            for (int k = 0; k < 2; ++k)
            {
                c.attackSeqExists[k] = r.U8() != 0;
                c.attackSeqLength[k] = r.S32();
                c.attackSeqTick[k] = r.S32();
            }
        }

        // SpiceBloom and FireWarheadsOnDeath (plan P9)
        c.bloomWeapon = -1;
        if (r.U8() != 0)
        {
            c.bloomWeapon = r.U8();
            c.bursts[0] = r.S32();
            c.bursts[1] = r.S32();
            c.bloomRange[0] = r.S32();
            c.bloomRange[1] = r.S32();
            c.burstInterval = r.S32();
            if (c.bloomWeapon >= int(weapons_.size()))
                r.ok = false;
        }
        const int nf = r.U8();
        for (int k = 0; k < nf && r.ok; ++k)
        {
            DeathWeapon d;
            d.table = r.U8();
            d.weapon = r.U8();
            d.emptyWeapon = r.U8();
            d.chance = r.S32();
            d.loadedChance = r.S32();
            d.footprint = r.U8() != 0;
            d.killer = r.U8() != 0;
            if ((d.weapon != 255 && d.weapon >= int(weapons_.size())) || (d.emptyWeapon != 255 && d.emptyWeapon >= int(weapons_.size())))
                r.ok = false;
            c.deathWeapons.push_back(d);
        }

        // HitShapes, WithDamageOverlays, FireProjectilesOnDeath, SpawnActorOnDeath count (plan P9)
        const int ns = r.U8();
        for (int k = 0; k < ns && r.ok; ++k)
        {
            Shape h;
            h.type = r.U8();
            h.radius = h.cx = h.cy = h.qx = h.qy = 0;
            if (h.type == 1)
                h.radius = r.S32();
            else if (h.type == 2)
            {
                h.cx = r.S32();
                h.cy = r.S32();
                h.qx = r.S32();
                h.qy = r.S32();
            }
            else
                r.ok = false;
            h.top = r.S32();
            h.bottom = r.S32();
            c.shapes.push_back(h);
        }
        const int no = r.U8();
        for (int k = 0; k < no && r.ok; ++k)
        {
            Overlay o;
            o.minState = r.U8();
            o.maxState = r.U8();
            const int nd = r.U8();
            for (int j = 0; j < nd; ++j)
                o.initialDelay.push_back(r.S32());
            const int nl = r.U8();
            for (int j = 0; j < nl; ++j)
                o.loopCount.push_back(r.S32());
            for (int j = 0; j < 3; ++j)
            {
                o.seqExists[j] = r.U8() != 0;
                o.seqLength[j] = r.S32();
                o.seqTick[j] = r.S32();
            }
            c.overlays.push_back(o);
        }
        const int np2 = r.U8();
        for (int k = 0; k < np2 && r.ok; ++k)
        {
            DeathProjectiles d;
            d.table = r.U8();
            const int nw = r.U8();
            for (int j = 0; j < nw; ++j)
            {
                d.weapons.push_back(r.U8());
                if (d.weapons.back() >= int(weapons_.size()))
                    r.ok = false;
            }
            const int npc = r.U8();
            for (int j = 0; j < npc; ++j)
                d.pieces.push_back(r.S32());
            d.range[0] = r.S32();
            d.range[1] = r.S32();
            d.minDamage = r.S32();
            d.maxDamage = r.S32();
            c.deathProjectiles.push_back(d);
        }
        c.crate = r.U8() != 0; // CMB5
        const int nca = r.U8();
        for (int k = 0; k < nca && r.ok; ++k)
        {
            CrateAction ca;
            ca.kind = r.U8();
            ca.enabled = r.U8() != 0;
            ca.shares = r.S32();
            ca.timeDelay = r.S32();
            for (int list = 0; list < 2; ++list)
            {
                const int n = r.U8();
                for (int j = 0; j < n; ++j)
                {
                    const int len = r.U8();
                    std::string str;
                    for (int q = 0; q < len; ++q)
                        str += char(r.U8());
                    (list == 0 ? ca.prerequisites : ca.excluded).push_back(str);
                }
            }
            ca.amount = ca.weapon = ca.levels = ca.range = ca.maxExtra = ca.noBaseShares = 0;
            ca.factionPlayers = 0;
            ca.includeAllies = false;
            if (ca.kind == 1)
                ca.amount = r.S32();
            else if (ca.kind == 6 || ca.kind == 7)
                ca.includeAllies = r.U8() != 0; // RevealMapCrateAction (CMB7), HideMapCrateAction (skirmish)
            else if (ca.kind == 2)
            {
                ca.weapon = r.U8();
                if (ca.weapon >= int(weapons_.size()))
                    r.ok = false;
            }
            else if (ca.kind == 3)
            {
                ca.levels = r.S32();
                ca.range = r.S32();
                ca.maxExtra = r.S32();
            }
            else if (ca.kind == 4 || ca.kind == 5)
            {
                const int n = r.U8();
                for (int j = 0; j < n; ++j)
                {
                    ca.units.push_back(r.U8());
                    ca.unitLocomotors.push_back(r.S16());
                }
                ca.factionPlayers = uint32_t(r.S32());
                if (ca.kind == 5)
                    ca.noBaseShares = r.S32();
            }
            else
                r.ok = false;
            c.crateActions.push_back(ca);
        }
        c.baseBuilding = r.U8() != 0;
        c.blocksProjectiles = r.U8() != 0; // CMB6: BlocksProjectiles, the largest HitShape OuterRadius
        c.blockHeight = c.blockRelationships = 0;
        if (c.blocksProjectiles)
        {
            c.blockHeight = r.S32();
            c.blockRelationships = r.U8();
        }
        c.outerRadius = r.S32();
        c.hasGuard = r.U8() != 0;    // CMB6: Guard (the script's actor.Guard)
        c.guardableRange = r.S32(); // Guardable.Range (-1: none)
        c.nuke = r.U8() != 0; // CMB8: NukePower
        if (c.nuke)
        {
            c.nukeWeapon = r.U8();
            c.nukeMissileDelay = r.S32();
            c.nukeFlightDelay = r.S32();
            c.nukeVelocity = r.S32();
            const int ox = r.S32(), oy = r.S32(), oz = r.S32();
            c.nukeLaunchOffset = WVec::Make(ox, oy, oz);
            c.nukeSkipAscent = r.U8() != 0;
            c.nukeDetonationAltitude = r.S32();
            c.nukeRemoveOnDetonation = r.U8() != 0;
            c.nukeTrailCount = r.U8();
            c.nukeTrailDelay = r.S32();
            c.nukeTrailInterval = r.S32();
            c.nukeCameraRange = r.S32();
            c.nukeCameraSpawnAdvance = r.S32();
            c.nukeCameraRemoveDelay = r.S32();
            c.nukeCameraRelationships = r.U8();
        }
        c.airstrike = r.U8() != 0; // CMB11: AirstrikePower
        c.asUnit = c.asCamera = -1;
        if (c.airstrike)
        {
            c.asUnit = r.U8();
            c.asCamera = r.U8();
            if (c.asCamera == 255)
                c.asCamera = -1;
            c.asSquad = r.S32();
            c.asOffset = r.Vec();
            c.asFacings = r.S32();
            c.asCordon = r.S32();
            c.asCameraDelay = r.S32();
            c.asAltitude = r.S32();
            if (c.asFacings <= 0)
                r.ok = false;
        }
        c.tempOwner = r.U8() != 0; // CMB9
        c.externals.resize(size_t(r.U8()));
        for (size_t k = 0; k < c.externals.size(); ++k)
            c.externals[k] = r.Str();
        c.captureCondition.clear();
        c.freeTargetTypes = c.capturedTargetTypes = c.targetTypes;
        if (r.U8() != 0)
        {
            c.captureCondition = r.Str();
            c.capturedTargetTypes = uint32_t(r.S32());
        }
        c.cloak = r.U8() != 0; // CMB10
        c.cloakInitialDelay = c.cloakDelay = c.cloakUncloakOn = c.cloakPauseStates = 0;
        if (c.cloak)
        {
            c.cloakInitialDelay = r.S32();
            c.cloakDelay = r.S32();
            c.cloakUncloakOn = r.S32();
            c.cloakPauseStates = r.U8();
        }
        c.detects = r.U8() != 0;
        c.detectRange = 0;
        c.detectGated = false;
        if (c.detects)
        {
            c.detectRange = r.S32();
            c.detectGated = r.U8() != 0;
        }
        c.falls = r.U8() != 0;
        c.fallsMoves = false;
        c.fallsExplosion = c.fallsMaxSpin = -1;
        c.fallsVelocity = 0;
        if (c.falls)
        {
            const int ex = r.U8();
            c.fallsExplosion = ex == 255 ? -1 : ex;
            c.fallsMaxSpin = r.S32();
            c.fallsMoves = r.U8() != 0;
            c.fallsVelocity = r.S32();
            if (c.fallsExplosion >= int(weapons_.size()))
                r.ok = false;
        }
        c.demolishFlags = r.U8();
        c.demolition = r.U8() != 0;
        c.demoDelay = c.demoEnter = c.demoRelationships = 0;
        c.demoDamageTypes = 0;
        if (c.demolition)
        {
            c.demoDelay = r.S32();
            c.demoEnter = r.U8();
            c.demoDamageTypes = uint32_t(r.S32());
            c.demoRelationships = r.U8();
            if (c.demoEnter > 2)
                r.ok = false;
        }
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "combat entry inconsistent");
        return false;
    }
    for (size_t i = 0; i < mapActors; ++i)
    {
        actors_[i].hp = combat_[i].initHp;
        actors_[i].stance = combat_[i].initStance;
        actors_[i].cloakRemaining = combat_[i].cloakInitialDelay; // Cloak's constructor
        actors_[i].demolishPausesMobile = (combat_[i].demolishFlags & 2) != 0;
        InitArms(actors_[i]);
    }

    // World.SharedRandom = new MersenneTwister(RandomSeed), then the draws made while the actors were
    // created (WithInfantryBody.Created idle delays etc.). shortcut: their values are not reproduced,
    // only consumed: every consumer re-draws before using them in the supported rules.
    sharedRandom_ = MersenneTwister(seed);
    for (int32_t i = 0; i < preTickDraws; ++i)
        sharedRandom_.NextUint();
    return true;
}

bool SimWorld::Load(const PackFile& pack, char* err, size_t errLen)
{
    std::vector<uint8_t> buf;
    if (!ReadEntry(pack, "world", PACK_TYPE_WLD2, &buf))
    {
        snprintf(err, errLen, "world entry missing");
        return false;
    }
    Reader r = { &buf[0], &buf[0] + buf.size(), true };
    mapW_ = r.U16();
    mapH_ = r.U16();
    for (int i = 0; i < 4; ++i)
        bounds_[i] = r.S16(); // Map.Bounds: Map.Contains
    const size_t cells = size_t(mapW_) * mapH_;
    if (!r.Need(cells))
    {
        snprintf(err, errLen, "world: terrain truncated");
        return false;
    }
    terrain_.assign(r.p, r.p + cells);
    r.p += cells;

    locomotors_.resize(size_t(r.U8()));
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        Locomotor& loco = locomotors_[l];
        loco.name = r.Str();
        loco.hpfNone = NULL;
        loco.hpfImmovable = NULL;
        loco.cost.resize(cells);
        loco.speed.resize(cells);
        for (size_t c = 0; c < cells; ++c)
            loco.cost[c] = int16_t(r.S16());
        for (size_t c = 0; c < cells; ++c)
            loco.speed[c] = uint16_t(r.U16());
    }
    mobileTypes_.resize(size_t(r.U8()));
    for (size_t m = 0; m < mobileTypes_.size(); ++m)
    {
        MobileType& t = mobileTypes_[m];
        t.name = r.Str();
        t.locomotor = r.U8();
        t.speed = r.S32();
        t.turnSpeed = r.S16();
        if (t.locomotor >= int(locomotors_.size()))
            r.ok = false;
    }

    const int players = r.U8();
    if (players > 32)
        r.ok = false;
    std::vector<std::string> playerNames;
    for (int i = 0; i < players && r.ok; ++i)
    {
        playerNames.push_back(r.Str());
        world_.players[i].mask = uint64_t(1) << i;
        world_.players[i].allied = uint32_t(r.S32());
        world_.players[i].enemy = uint32_t(r.S32());
        world_.allPlayersMask |= uint64_t(1) << i;
    }
    shroud_.resize(playerNames.size());
    for (size_t i = 0; i < playerNames.size(); ++i)
        shroud_[i].name = playerNames[i];
    // Locomotor Crushes and Crushable come with the "units" entry (LoadUnits: one World per locomotor).
    world_.locomotorCrushesEmpty = true;

    actors_.resize(size_t(r.U16()));
    for (size_t i = 0; i < actors_.size() && r.ok; ++i)
    {
        Actor& a = actors_[i];
        a.id = uint32_t(r.S32());
        a.type = r.Str();
        a.owner = r.Str();
        a.name = r.Str();
        const int32_t x = r.S32(), y = r.S32(), z = r.S32();
        a.pos = WPos::Make(x, y, z);
        a.facing = r.S16();
        const int cx = r.S16(), cy = r.S16();
        a.cell = CPos::Make(cx, cy, 0);
        a.subCell = r.U8();
        a.mobileType = r.S16();
        a.ctx = NULL;
        a.ownerIndex = -1;
        a.inWorld = true;
        a.index = int(i);
        a.info = int(i);
        if (a.mobileType >= int(mobileTypes_.size()))
            r.ok = false;
        const int occupied = r.U8();
        for (int c = 0; c < occupied; ++c)
        {
            const int ox = r.S16(), oy = r.S16();
            a.occupiedSubCell.push_back(r.U8());
            a.occupied.push_back(CPos::Make(ox, oy, 0));
        }
        a.inWorld = r.U8() != 0; // WLD2: 0 for a map refinery's load delivery (carrier, cargo)

        // Mobile's constructor (no CenterPositionInit: oldPos is WPos.Zero until the first tick).
        a.fromCell = a.toCell = a.cell;
        a.fromSub = a.toSub = a.subCell;
        a.oldPos = WPos::Make(0, 0, 0);
        a.oldFacing = a.facing;
        a.movementTypes = 0;
        a.turnToMove = false;
        a.moveResult = MOVE_INPROGRESS;
        a.isBlocking = false;
        a.hp = -1;
        a.isDead = false;
        a.inWorldHist = 0;
        a.deathTypes = 0;
        a.disposing = false;
        a.stance = 0;
        a.nextScanTime = 0;
        a.turretLocal = -1; // InitArms after LoadCombat
        a.isAiming = a.wasAiming = false;
        a.remainingDuration = 0;
        a.isProne = false;
        a.wibState = 3; // AnimationState.Waiting (PlayStandAnimation in the constructor)
        a.idleDelay = 0;
        a.idleSequence = 0;
        a.wibDirty = a.wasModifying = false;
        memset(&a.anim, 0, sizeof(a.anim));
        a.anim.hasTickFunc = true; // PlayRepeating(stand)
        a.current = NULL;
        InitEcoFields(a);
        a.eco = int(i);
    }
    if (!r.ok || r.p != r.end)
    {
        snprintf(err, errLen, "world entry inconsistent");
        return false;
    }

    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        for (size_t p = 0; p < playerNames.size(); ++p)
            if (playerNames[p] == a.owner)
                a.ownerIndex = int(p);
        if (a.ownerIndex < 0)
        {
            snprintf(err, errLen, "world: actor %lu has an unknown owner", (unsigned long)a.id);
            return false;
        }
        ::openra_port::Actor blocker;
        memset(&blocker, 0, sizeof(blocker));
        blocker.owner = a.ownerIndex;
        blocker.kind = a.mobileType >= 0 ? MOBILE_STATIONARY : NOT_MOBILE;
        a.mapSlot = map_.Add(blocker);
        if (a.mapSlot != uint32_t(i) + 1)
        {
            snprintf(err, errLen, "world: actor map slots out of order");
            return false;
        }
        for (size_t c = 0; c < a.occupied.size() && a.inWorld; ++c)
            map_.AddInfluence(a.mapSlot, a.occupied[c], a.occupiedSubCell[c]);
    }

    playerNames_ = playerNames;
    if (!LoadPathing(pack, err, errLen) || !LoadCombat(pack, err, errLen) || !LoadShroud(pack, err, errLen) ||
        !LoadEconomy(pack, err, errLen) || !LoadCreeps(pack, err, errLen) || !LoadUnits(pack, err, errLen) ||
        !LoadBot(pack, err, errLen))
        return false;
    LoadImpactFilters(pack); // gaps-sim: additive entries (old packs: every impact counts, as before)

    // The map actors were added to the world (World.AddToMaps) and frozen (FrozenUnderFog.Created) in
    // ActorID order; the ActorMap has not ticked yet.
    InitSpatial();
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].inWorld)
            SupportPowersActorAdded(int(i)); // the map's actors joined the world while it loaded: ActorAdded
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        if (actors_[i].inWorld)
            MapsAddPosition(int(i));
        for (size_t p = 0; p < shroud_.size(); ++p)
            if (!frozen_[i * shroud_.size() + p].removed)
                FrozenPartitionAdd(int(p), int(i));
    }

    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        if (a.mobileType >= 0)
            InitCtx(a);
    }

    // The map refineries' deliveries (FreeActorWithDelivery in the constructor): carrier and cargo are
    // records of the actor list (ActorID order, not in the world); DoDelivery attaches them as it does
    // for runtime refineries. The carrier's World.Add is a load frame end task: it runs at the end of
    // the first tick (the carrier does not tick before it).
    if (!loadDeliveries_.empty() && !frameTasks_.empty())
    {
        snprintf(err, errLen, "economy: load delivery after other load tasks (order not modelled)");
        return false;
    }
    for (size_t i = 0; i < loadDeliveries_.size(); ++i)
    {
        const LoadDelivery& d = loadDeliveries_[i];
        const int carrier = FindActorById(d.carrierId), cargo = FindActorById(d.cargoId);
        if (carrier < 0 || cargo < 0 || actors_[size_t(carrier)].inWorld || actors_[size_t(cargo)].inWorld ||
            !EcoOf(actors_[size_t(carrier)]).aircraft ||
            EcoOf(actors_[size_t(d.refinery)]).faActor != TemplateIndex(actors_[size_t(cargo)].type.c_str()))
        {
            snprintf(err, errLen, "economy: load delivery %lu / %lu inconsistent", (unsigned long)d.carrierId, (unsigned long)d.cargoId);
            return false;
        }
        const size_t tasks = frameTasks_.size();
        DoDelivery(d.refinery, &d.edge, carrier, cargo);
        if (frameTasks_.size() != tasks + 1 || frameTasks_.back().kind != FT_ADD_ACTOR)
        {
            snprintf(err, errLen, "economy: load delivery queued unexpected tasks");
            return false;
        }
    }

    BuildPathFinders();
    return true;
}

// HierarchicalPathFinder.ActorIsBlocking && ActorCellIsBlocking for any actor in the ActorMap at
// `cell` (ids: scratch). Blocking: actors that are not Mobile; crushable ones (the spice bloom) do not
// block a locomotor that crushes them; transit-only cells (repair pad) do not block. No temporary blockers are exported
// (PackBuilder). Every such actor holds SubCell.FullCell, so a Mobile entering or leaving the cell
// (ActorMap.CellUpdated in C#) cannot change the answer: only immovable influence changes notify.
bool SimWorld::CellBlocksPath(const Locomotor& loco, CPos cell, std::vector<uint32_t>* ids) const
{
    ids->clear();
    map_.GetActorsAt(cell, ids);
    for (size_t k = 0; k < ids->size(); ++k)
    {
        const Actor& a = actors_[size_t((*ids)[k] - 1)];
        // ActorIsBlocking: a Mobile that is not paused (disabled / immovable: never here) moves out of the way
        if ((a.mobileType < 0 || MobilePaused(a)) && (unitInfo_.empty() || a.eco < 0 || CrushablePlayers(a, loco.crushes) == 0) &&
            !map_.IsTransit(a.mapSlot, cell)) // ActorCellIsBlocking: transit-only cells (repair pad) do not block
            return !(loco.sharesCell && map_.HasFreeSubCell(cell, subCellCount_));
    }
    return false;
}

// HierarchicalPathFinder.RequireBlockingRefreshInCell of every locomotor's Immovable finder.
void SimWorld::PathCellUpdated(CPos cell)
{
    if (!InMap(cell))
        return;
    std::vector<uint32_t> ids;
    for (size_t l = 0; l < locomotors_.size(); ++l)
        if (locomotors_[l].hpfImmovable)
            locomotors_[l].hpfImmovable->SetCellBlocking(cell, CellBlocksPath(locomotors_[l], cell, &ids));
}

// PathFinder.WorldLoaded: per locomotor a HierarchicalPathFinder for BlockedByActor.None and one
// for Immovable (cellsWithBlockingActor: CellBlocksPath). Afterwards they update incrementally:
// PathCellUpdated for immovable influence, SetCustomTerrain for costs.
void SimWorld::BuildPathFinders()
{
    std::vector<uint32_t> ids;
    for (size_t l = 0; l < locomotors_.size(); ++l)
    {
        Locomotor& loco = locomotors_[l];
        std::vector<CPos> blocking;
        for (int y = 0; y < mapH_; ++y)
            for (int x = 0; x < mapW_; ++x)
                if (CellBlocksPath(loco, CPos::Make(x, y, 0), &ids))
                    blocking.push_back(CPos::Make(x, y, 0));
        PathMapInfo m = { mapW_, mapH_, bounds_[0], bounds_[1], bounds_[2], bounds_[3], &loco.cost[0], loco.cheapestCost };
        loco.pathMap = m;
        delete loco.hpfNone;
        loco.hpfNone = new HierarchicalPathFinder(loco.pathMap, NULL);
        delete loco.hpfImmovable;
        loco.hpfImmovable = new HierarchicalPathFinder(loco.pathMap, &blocking);
    }
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].ctx)
        {
            const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(actors_[i].mobileType)].locomotor)];
            actors_[i].ctx->hpfNone = l.hpfNone;
            actors_[i].ctx->hpfImmovable = l.hpfImmovable;
        }
}

void SimWorld::InitCtx(Actor& a)
{
    const MobileType& t = mobileTypes_[size_t(a.mobileType)];
    const Locomotor& l = locomotors_[size_t(t.locomotor)];
    delete a.ctx;
    a.ctx = new MoveWorldCtx();
    a.ctx->actors = &map_;
    a.ctx->world = &l.world;
    a.ctx->moverId = a.mapSlot;
    a.ctx->costs = &l.cost[0];
    a.ctx->cols = mapW_;
    a.ctx->rows = mapH_;
    a.ctx->waitAverage = WaitAverage(a);
    a.ctx->nearCells = 8; // Mobile.ResolveOrder: WDist.FromCells(8)
    a.ctx->sharedRandom = &sharedRandom_;
    a.ctx->terrainSpeed = &l.speed[0];
    a.ctx->baseSpeed = t.speed;
    a.ctx->sharesCell = l.sharesCell;
    a.ctx->subCellCount = subCellCount_;
    a.ctx->hpfNone = l.hpfNone;
    a.ctx->hpfImmovable = l.hpfImmovable;
    a.ctx->heuristicWeight = heuristicWeight_;
}

// ------------------------------------------------------------------ orders and queries

void SimWorld::QueueActivity(Actor& a, bool queued, Activity* act)
{
    a.current = Activity::SkipDoneActivities(a.current); // Actor.CurrentActivity
    if (!queued && a.current != NULL)
        a.current->Cancel(*this, a); // Actor.CancelActivity
    a.current = Activity::SkipDoneActivities(a.current); // Actor.CurrentActivity
    if (a.current == NULL)
        a.current = act;
    else
        a.current->Queue(act);
}

bool SimWorld::IssueMove(const char* mapName, CPos cell)
{
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].name == mapName && actors_[i].mobileType >= 0 && actors_[i].inWorld)
            return IssueMoveAt(int(i), cell);
    return false;
}

bool SimWorld::IssueMoveAt(int index, CPos cell, bool queued)
{
    if (index < 0 || index >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(index)];
    if (a.mobileType < 0 || !a.inWorld)
        return false;
    // Mobile.ResolveOrder "Move": Map.Clamp(cell), new Move(self, cell, WDist.FromCells(8), null, true).
    // shortcut: Map.Clamp is not modelled (orders target the map). MoveIntoShroud is true for
    // every locomotor (PackBuilder D2kShroud refuses others), so moves into shroud are accepted.
    QueueActivity(a, queued, Own(a, new MoveActivity2(cell, 8, true)));
    return true;
}

int SimWorld::MaxHp(const Actor& a) const
{
    return a.hp < 0 ? 0 : CombatOf(a).maxHp;
}

// AttackBase.ResolveOrder (OpenRA.Mods.Common/Traits/Attack/AttackBase.cs): "Attack"/"ForceAttack"
// with a valid target -> AttackTarget(target, AttackSource.Default, queued, allowMove: true, force).
// Actors without an attack trait ignore the order (no IResolveOrder handles it).
bool SimWorld::IssueAttack(const char* mapName, int target, bool forceAttack)
{
    const int index = FindMapActor(mapName);
    return index >= 0 && IssueAttackAt(index, target, forceAttack);
}

bool SimWorld::IssueAttackAt(int index, int target, bool forceAttack)
{
    if (index < 0 || index >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(index)];
    // (ForceFireIgnoresActors only concerns the targeter, i.e. the UI: its Ctrl-click on such an actor issues
    // IssueAttackGround on the actor's cell instead; a "ForceAttack" order on an actor is resolved as it is.)
    if (target < 0 || target >= int(actors_.size()))
        return true;
    const SimTarget t = ActorTarget(target);
    // AttackBase.ResolveOrder: a valid target (an air actor no weapon fits is one: its Attack activity cancels at its
    // first tick, which also ends the unit's previous activity -- AttackActivity::Tick)
    if (a.inWorld && HasAttack(a) && TargetValidFor(t, index))
        AttackTarget(a, t, false, true, forceAttack);
    return true;
}

int SimWorld::FindMapActor(const char* name) const
{
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].name == name)
            return int(i);
    return -1;
}

bool SimWorld::InWorldAtIssue(int index, long issued) const
{
    const Actor& a = actors_[size_t(index)];
    const long ago = long(worldTick_) - 1 - issued; // Tick() ran for issue time `issued` this many ticks before the last one
    if (ago < 0)
        return a.inWorld;
    return ago < 8 && ((a.inWorldHist >> ago) & 1) != 0;
}

int SimWorld::FindActorById(uint32_t id) const
{
    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].id == id)
            return int(i);
    return -1;
}

bool SimWorld::FindPath(uint32_t actorId, CPos target, BlockedByActor check, CPos* source, std::vector<CPos>* path)
{
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        Actor& a = actors_[i];
        if (a.id != actorId || a.mobileType < 0)
            continue;
        *source = a.toCell;
        *path = openra_port::FindPathToTargetCell(*a.ctx, a.toCell, target, check, true);
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ Mobile

WVec SimWorld::OffsetOfSubCell(int sub) const
{
    if (sub >= 0 && sub < int(subCellOffsets_.size()))
        return subCellOffsets_[size_t(sub)];
    return WVec::Make(0, 0, 0);
}

WAngle SimWorld::TurnSpeed(const Actor& a) const
{
    if (a.eco >= 0 && EcoOf(a).aircraft)
        return AircraftTurnSpeed(a); // IFacing.TurnSpeed of an Aircraft
    return WAngle::Make(a.mobileType >= 0 ? mobileTypes_[size_t(a.mobileType)].turnSpeed : 512);
}

bool SimWorld::AlwaysTurnInPlace(const Actor& a) const { return CombatOf(a).alwaysTurnInPlace; }
// shortcut: LocomotorInfo.WaitAverage default, not exported yet
int SimWorld::WaitAverage(const Actor& a) const { (void)a; return 40; }

// Mobile.OccupiedCells: one cell when not moving between cells; sharing locomotors only hold ToCell.
void SimWorld::AddInfluence(Actor& a)
{
    // ActorMap.AddInfluence -> CellUpdated: the Locomotor's cell cache reads Mobile.IsTraitPaused now (a carryable
    // locked by its carryall in this tick's actor phase is immovable for the actors that tick after it).
    if (MobilePaused(a))
        map_.SetKind(a.mapSlot, NOT_MOBILE);
    const bool shares = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)].sharesCell;
    a.occupied.clear();
    a.occupiedSubCell.clear();
    if (a.fromCell.bits == a.toCell.bits)
    {
        a.occupied.push_back(a.fromCell);
        a.occupiedSubCell.push_back(a.fromSub);
    }
    else if (shares)
    {
        a.occupied.push_back(a.toCell);
        a.occupiedSubCell.push_back(a.toSub);
    }
    else
    {
        a.occupied.push_back(a.fromCell);
        a.occupiedSubCell.push_back(a.fromSub);
        a.occupied.push_back(a.toCell);
        a.occupiedSubCell.push_back(a.toSub);
    }
    if (!a.inWorld)
        return; // Mobile.AddInfluence: only while IsInWorld (OccupiedCells still follow the location)
    for (size_t c = 0; c < a.occupied.size(); ++c)
        if (a.occupied[c].X() >= 0 && a.occupied[c].Y() >= 0 && a.occupied[c].X() < mapW_ && a.occupied[c].Y() < mapH_)
        {
            map_.AddInfluence(a.mapSlot, a.occupied[c], a.occupiedSubCell[c]);
            PathCellUpdated(a.occupied[c]); // ActorMap.CellUpdated -> RequireBlockingRefreshInCell
        }
}

void SimWorld::RemoveInfluence(Actor& a)
{
    for (size_t c = 0; c < a.occupied.size(); ++c)
    {
        map_.RemoveInfluence(a.mapSlot, a.occupied[c]);
        PathCellUpdated(a.occupied[c]);
    }
}

// Mobile.TraitPaused / TraitResumed -> ActorMap.UpdateOccupiedCells -> CellUpdated
void SimWorld::MobilePauseChanged(Actor& a)
{
    if (a.mobileType >= 0 && a.inWorld)
        for (size_t c = 0; c < a.occupied.size(); ++c)
            PathCellUpdated(a.occupied[c]);
}

// Mobile.SetLocation
void SimWorld::SetLocation(Actor& a, CPos from, int fromSub, CPos to, int toSub)
{
    if (a.fromCell.bits == from.bits && a.toCell.bits == to.bits && a.fromSub == fromSub && a.toSub == toSub)
        return;
    if (a.inWorld) // Mobile.RemoveInfluence / AddInfluence: only while IsInWorld (AddToWorld adds it)
        RemoveInfluence(a);
    a.fromCell = from;
    a.toCell = to;
    a.fromSub = fromSub;
    a.toSub = toSub;
    a.cell = to;
    a.subCell = fromSub;
    AddInfluence(a);
    a.isBlocking = false;
}

// Mobile.SetCenterPosition (World.UpdateMaps: the ActorMap position bins, spatial.cpp),
// then INotifyCenterPositionChanged: RevealsShroud.
void SimWorld::SetCenterPosition(Actor& a, WPos pos)
{
    a.pos = pos;
    MapsUpdatePosition(a);
    ShroudCenterPositionChanged(a);
}

// Mobile.SetPosition(self, cell, subCell) with GetValidSubCell.
void SimWorld::SetPosition(Actor& a, CPos cell, int sub)
{
    const bool shares = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)].sharesCell;
    if (sub == SUBCELL_ANY)
        sub = a.fromSub;
    if (shares)
    {
        if (sub == SUBCELL_FULL)
            sub = defaultSubCell_;
    }
    else if (sub != SUBCELL_FULL)
        sub = SUBCELL_FULL;
    SetLocation(a, cell, sub, cell, sub);
    SetCenterPosition(a, WPos::Add(CenterOfCell(cell), OffsetOfSubCell(sub)));
    MobileCrush(a, true); // FinishedMoving (no INotifyFinishedMoving in the supported rules)
}

// Locomotor.GetAvailableSubCell(self, cell, check, preferred, ignoreActor null)
int SimWorld::GetAvailableSubCell(const Actor& a, CPos cell, int preferred, BlockedByActor check)
{
    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)];
    const bool inMap = cell.X() >= 0 && cell.Y() >= 0 && cell.X() < mapW_ && cell.Y() < mapH_;
    if (!inMap || l.cost[size_t(cell.Y()) * mapW_ + cell.X()] == kUnreachableCellCost)
        return SUBCELL_INVALID;

    const ::openra_port::Actor& self = map_.Get(a.mapSlot);
    const CellCache cache = UpdateCellBlocking(l.world, map_, cell, l.sharesCell, subCellCount_);
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(cell, &ids, &subs);

    // AnyActorsAt(node, sub, checkIfBlocker)
    struct Any
    {
        static bool At(const SimWorld& w, const World& lw, const ::openra_port::Actor& self, const std::vector<uint32_t>& ids,
                       const std::vector<int>& subs, int sub, BlockedByActor check, uint8_t flag, CPos cell)
        {
            const bool always = sub == SUBCELL_FULL || sub == SUBCELL_ANY;
            for (size_t i = 0; i < ids.size(); ++i)
                if ((always || subs[i] == sub || subs[i] == SUBCELL_FULL) &&
                    (check == BLOCK_NONE || IsBlockedByActor(lw, self, w.map_.Get(ids[i]), 0, check, flag, &w.map_, cell)))
                    return true;
            return false;
        }
    };

    if (!l.sharesCell)
        return Any::At(*this, l.world, self, ids, subs, SUBCELL_FULL, check, cache.cellFlag, cell) ? SUBCELL_INVALID : SUBCELL_FULL;

    // ActorMap.FreeSubCell(cell, preferred, checkIfBlocker)
    if (preferred != SUBCELL_ANY && !Any::At(*this, l.world, self, ids, subs, preferred, check, cache.cellFlag, cell))
        return preferred;
    if (ids.empty())
        return defaultSubCell_;
    for (int i = 1; i < subCellCount_; ++i)
        if (i != preferred && !Any::At(*this, l.world, self, ids, subs, i, check, cache.cellFlag, cell))
            return i;
    return SUBCELL_INVALID;
}

// MobileInfo.CanEnterCell(world, self, cell, ToSubCell, null, check)
bool SimWorld::CanEnterCell(const Actor& a, CPos cell, BlockedByActor check)
{
    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)];
    if (cell.X() < 0 || cell.Y() < 0 || cell.X() >= mapW_ || cell.Y() >= mapH_ ||
        l.cost[size_t(cell.Y()) * mapW_ + cell.X()] == kUnreachableCellCost)
        return false;
    if (check == BLOCK_NONE)
        return true;
    const CellCache cache = UpdateCellBlocking(l.world, map_, cell, l.sharesCell, subCellCount_);
    return !IsBlockedForEntrySub(l.world, map_, cache, cell, map_.Get(a.mapSlot), check, 0, a.toSub, false);
}

// Locomotor.CanStayInCell: Map.Contains (no transit-only actors here).
bool SimWorld::CanStayInCell(CPos cell) const
{
    return cell.X() >= bounds_[0] && cell.X() < bounds_[0] + bounds_[2] && cell.Y() >= bounds_[1] &&
        cell.Y() < bounds_[1] + bounds_[3];
}

// Mobile.CanStayInCell -> Locomotor.CanStayInCell: in the map and no transit-only building cell (the repair pad).
bool SimWorld::MobileCanStayInCell(CPos cell) const
{
    if (!CanStayInCell(cell))
        return false;
    if (!map_.HasTransit())
        return true;
    std::vector<uint32_t> ids;
    map_.GetActorsAt(cell, &ids);
    for (size_t i = 0; i < ids.size(); ++i)
        if (map_.IsTransit(ids[i], cell))
            return false;
    return true;
}

// Mobile.MovementSpeedForCell: ApplyPercentageModifiers(Speed, speed modifiers + terrain speed).
int SimWorld::MovementSpeedForCell(const Actor& a, CPos cell) const
{
    const MobileType& t = mobileTypes_[size_t(a.mobileType)];
    const Locomotor& l = locomotors_[size_t(t.locomotor)];
    int mods[2];
    int n = 0;
    if (CombatOf(a).hasTakeCover)
        mods[n++] = a.isProne ? CombatOf(a).tcSpeedModifier : 100; // TakeCover (other ISpeedModifiers: 100, PackBuilder)
    if (a.eco >= 0 && EcoOf(a).harvester)
    {
        // Harvester.GetSpeedModifier: 100 - (100 - FullyLoadedSpeed) * Fullness / 100
        const EcoInfo& e = EcoOf(a);
        mods[n++] = 100 - (100 - e.fullyLoadedSpeed) * (a.harvContents * 100 / e.harvCapacity) / 100;
    }
    // SpeedMultipliers of the rank and damage state (units.cpp), then the terrain speed
    const std::vector<int>& sm = UnitModifiers(a, MOD_SPEED);
    int all[16];
    int m = 0;
    for (int k = 0; k < n; ++k)
        all[m++] = mods[k];
    for (size_t k = 0; k < sm.size() && m < 15; ++k)
        all[m++] = sm[k];
    all[m++] = l.speed[size_t(cell.Y()) * mapW_ + cell.X()];
    return ApplyPercentageModifiers(t.speed, all, m);
}

// Mobile.NearestMoveableCell(target, 1, 10)
CPos SimWorld::NearestMoveableCell(Actor& a, CPos target)
{
    if (target.bits == a.cell.bits && MobileCanStayInCell(target))
        return target;
    if (CanEnterCell(a, target, BLOCK_IMMOVABLE) && MobileCanStayInCell(target))
        return target;
    std::vector<CPos> tiles;
    FindTilesInAnnulus(target, 1, 10, &tiles);
    for (size_t i = 0; i < tiles.size(); ++i)
        if (CanEnterCell(a, tiles[i], BLOCK_IMMOVABLE) && MobileCanStayInCell(tiles[i]))
            return tiles[i];
    return target;
}

// Mobile.GetAdjacentEnterableCell (no preferToAvoid)
bool SimWorld::GetAdjacentEnterableCell(Actor& a, CPos* out)
{
    std::vector<CPos> avail;
    for (int i = 0; i < 8; ++i)
    {
        const CPos p = a.toCell + kCVecDirections[i];
        // Mobile.CanEnterCell(p) with ToSubCell
        if (CanEnterCell(a, p, BLOCK_ALL) && MobileCanStayInCell(p))
            avail.push_back(p);
    }
    if (avail.empty())
        return false;
    *out = avail[size_t(sharedRandom_.Next(int(avail.size())))];
    return true;
}

// Mobile.GetAdjacentCell(nextCell): an enterable neighbour, else a random neighbour cell (not
// nextCell) holding an idle movable unit (ActorMap.GetActorsAt order: newest influence first).
bool SimWorld::GetAdjacentCell(Actor& a, CPos nextCell, CPos* out)
{
    if (GetAdjacentEnterableCell(a, out))
        return true;
    std::vector<CPos> cells;
    for (int i = 0; i < 8; ++i)
    {
        const CPos p = a.toCell + kCVecDirections[i];
        if (p.bits != nextCell.bits && p.bits != a.toCell.bits)
        {
            if (!InMap(p))
                continue;
            std::vector<uint32_t> ids;
            std::vector<int> subs;
            map_.GetInfluenceAt(p, &ids, &subs);
            for (size_t k = 0; k < ids.size(); ++k)
            {
                const Actor& o = actors_[size_t(ids[k] - 1)];
                if (o.current == NULL && o.mobileType >= 0) // IsMovable: idle, Mobile enabled
                    cells.push_back(p);
            }
        }
    }
    if (cells.empty())
        return false;
    *out = cells[size_t(sharedRandom_.Next(int(cells.size())))]; // RandomOrDefault(SharedRandom)
    return true;
}

// ActorExts.NotifyBlocker(self, cell) -> Mobile.OnNotifyBlockingMove of every actor at the cell
// (ActorMap order): a friendly idle blocker is nudged, a busy one marks itself IsBlocking.
void SimWorld::NotifyBlocker(Actor& self, CPos cell)
{
    if (!InMap(cell))
        return;
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(cell, &ids, &subs);
    for (size_t k = 0; k < ids.size(); ++k)
    {
        Actor& b = actors_[size_t(ids[k] - 1)];
        if (b.mobileType < 0 || Relationship(self.ownerIndex, b.ownerIndex) != 4) // !self.AppearsFriendlyTo(blocking)
            continue;
        if (b.current == NULL)
            QueueActivity(b, false, Own(b, new NudgeActivity(self.index)));
        else
            b.isBlocking = true;
    }
}

// Move.CellIsEvacuating: every actor at the cell is a Mobile that is leaving it.
bool SimWorld::CellIsEvacuating(CPos cell) const
{
    std::vector<uint32_t> ids;
    std::vector<int> subs;
    map_.GetInfluenceAt(cell, &ids, &subs);
    for (size_t k = 0; k < ids.size(); ++k)
    {
        const Actor& o = actors_[size_t(ids[k] - 1)];
        if (o.mobileType < 0)
            return false;
        // Mobile.IsLeaving
        if (o.movementTypes & MT_HORIZONTAL)
            continue;
        if ((o.movementTypes & MT_TURN) && o.turnToMove)
            continue;
        return false;
    }
    return true;
}

std::vector<CPos> SimWorld::FindPathToTargetCell(Actor& a, CPos source, CPos target, BlockedByActor check, bool laneBias)
{
    return openra_port::FindPathToTargetCell(*a.ctx, source, target, check, laneBias);
}

// PathFinder.FindPathToTargetCells(self, source, targets, check) (customCost / ignoreActor null).
std::vector<CPos> SimWorld::FindPathToTargetCells(Actor& a, CPos source, const std::vector<CPos>& targets, BlockedByActor check,
                                                   PathCellCallback* custom)
{
    std::vector<CPos> noPath;
    if (targets.empty())
        return noPath;
    const Locomotor& l = locomotors_[size_t(mobileTypes_[size_t(a.mobileType)].locomotor)];
    const PathMapInfo& pm = l.pathMap;
    const ::openra_port::Actor& self = map_.Get(a.mapSlot);

    // CellAllowsMovement && MovementCostToEnterCell(self, cell, check, null, ignoreSelf: true)
    struct Accessible
    {
        static bool Is(SimWorld& w, const Locomotor& l, const ::openra_port::Actor& self, CPos c, BlockedByActor check)
        {
            if (!l.pathMap.Contains(c) || l.pathMap.CostForCell(c) == kUnreachableCellCost)
                return false;
            if (check == BLOCK_NONE)
                return true;
            const CellCache cache = UpdateCellBlocking(l.world, w.map_, c, l.sharesCell, w.subCellCount_);
            return !IsBlockedForEntrySub(l.world, w.map_, cache, c, self, check, 0, 0, true);
        }
    };

    bool anyAccessible = false;
    for (size_t i = 0; i < targets.size() && !anyAccessible; ++i)
        anyAccessible = Accessible::Is(*this, l, self, targets[i], check);
    if (!anyAccessible)
        return noPath;

    if (!Accessible::Is(*this, l, self, source, check))
    {
        // shortcut: the inaccessible-source branch (a reversed PathSearch.ToTargetCell over the whole
        // map) is not ported; it needs the mover standing in a cell it could not enter.
        LogLine("simworld: FindPathToTargetCells from an inaccessible source (not ported)");
        return noPath;
    }

    // FindPathToTarget(self, targets as sources, source as target, check, inReverse: true, laneBias)
    std::vector<CPos> path;
    const HierarchicalPathFinder* hpf = check == BLOCK_NONE ? l.hpfNone : l.hpfImmovable;
    if (targets.size() == 1)
    {
        const CPos s = targets[0];
        const int dx = s.X() - source.X(), dy = s.Y() - source.Y();
        if (dx * dx + dy * dy < 3)
        {
            if (!pm.Contains(s))
                return noPath;
            path.push_back(source);
            path.push_back(s);
        }
        else
            path = hpf->FindPath(*a.ctx, s, source, check, heuristicWeight_, true, true);
    }
    else
        path = hpf->FindPath(*a.ctx, targets, source, check, heuristicWeight_, true, true, custom);

    // Since we swapped the positions, we need to reverse the path to swap it back.
    std::vector<CPos> reversed(path.rbegin(), path.rend());
    return reversed;
}

// Map.FindTilesInAnnulus with MapGrid.TilesByDistance (CreateTilesByDistance ordering).
void SimWorld::FindTilesInAnnulus(CPos center, int minRange, int maxRange, std::vector<CPos>* out) const
{
    out->clear();
    for (int ring = minRange; ring <= maxRange; ++ring)
    {
        std::vector<CVec> list;
        for (int j = -ring; j <= ring; ++j)
            for (int i = -ring; i <= ring; ++i)
                if (ISqrtCeiling(i * i + j * j) == ring)
                    list.push_back(CVec::Make(i, j));
        // Sort by LengthSquared, then CVec.GetHashCode (X ^ Y), then X, then Y.
        for (size_t s = 1; s < list.size(); ++s)
            for (size_t k = s; k > 0; --k)
            {
                const CVec& p = list[k - 1];
                const CVec& q = list[k];
                const int lp = p.x * p.x + p.y * p.y, lq = q.x * q.x + q.y * q.y;
                const int hp = p.x ^ p.y, hq = q.x ^ q.y;
                const bool greater = lp != lq ? lp > lq : hp != hq ? hp > hq : p.x != q.x ? p.x > q.x : p.y > q.y;
                if (!greater)
                    break;
                const CVec t = list[k - 1];
                list[k - 1] = list[k];
                list[k] = t;
            }
        for (size_t k = 0; k < list.size(); ++k)
        {
            const CPos t = center + list[k];
            if (CanStayInCell(t)) // Map.Contains
                out->push_back(t);
        }
    }
}

// ------------------------------------------------------------------ targets

int SimWorld::Relationship(int a, int b) const
{
    if (a == b)
        return 4;
    if (skAnySpectating_ && skSpectating_[size_t(b)]) // Player.RelationshipWith: a spectating (defeated / victorious) player
        return skCombatant_[size_t(a)] ? 4 : 2;      // is an ally of every combatant, neutral to the others
    if ((world_.players[a].allied & world_.players[b].mask) != 0)
        return 4;
    if ((world_.players[a].enemy & world_.players[b].mask) != 0)
        return 1;
    return 2;
}

bool SimWorld::TargetValid(const SimTarget& t) const
{
    if (t.type == SimTarget::ACTOR)
        return actors_[size_t(t.actor)].inWorld && !actors_[size_t(t.actor)].isDead && actors_[size_t(t.actor)].generation == t.gen;
    return t.type != SimTarget::INVALID;
}

// Target.IsValidFor: an actor is targetable while it has an enabled Targetable (target types).
// Target.IsValidFor(targeter): an actor target also needs Targetable.TargetableBy -- a cloaked actor only for a viewer
// whose owner sees it, unless the viewer IgnoresCloak (the sandworm: PackBuilder ties it to AttackSwallow).
bool SimWorld::TargetValidFor(const SimTarget& t, int viewer) const
{
    if (viewer < 0 || !TargetValid(t)) // targeter == null
        return false;
    if (t.type == SimTarget::ACTOR)
    {
        const Actor& a = actors_[size_t(t.actor)];
        if (CombatOf(a).targetTypes == 0)
            return false;
        const Actor& v = actors_[size_t(viewer)];
        return (!v.isDead && CombatOf(v).swallow) || CloakVisible(a, v.ownerIndex);
    }
    if (t.type == SimTarget::FROZEN)
        return FrozenAt(t).owner >= 0 && FrozenAt(t).visible; // IsValid && Visible && !Hidden
    return true;
}

WPos SimWorld::TargetCenter(const SimTarget& t) const
{
    if (t.type == SimTarget::FROZEN)
        return FrozenAt(t).center;
    return t.type == SimTarget::ACTOR ? actors_[size_t(t.actor)].pos : t.pos;
}

const std::vector<WPos>* SimWorld::TargetPositions(const SimTarget& t) const
{
    if (t.type == SimTarget::FROZEN)
        return &FrozenAt(t).positions; // empty until the actor was seen
    if (t.type == SimTarget::ACTOR && !CombatOf(actors_[size_t(t.actor)]).targetablePositions.empty())
        return &CombatOf(actors_[size_t(t.actor)]).targetablePositions;
    return NULL;
}

// Target.IsInRange: any targetable position within range (2D).
bool SimWorld::TargetInRange(const SimTarget& t, WPos origin, int range) const
{
    if (!TargetValid(t))
        return false;
    const int64_t r2 = int64_t(range) * range;
    if (TargetPositions(t))
    {
        const std::vector<WPos>& ps = *TargetPositions(t);
        for (size_t i = 0; i < ps.size(); ++i)
            if (WPos::Diff(ps[i], origin).HorizontalLengthSquared() <= r2)
                return true;
        return false;
    }
    return WPos::Diff(TargetCenter(t), origin).HorizontalLengthSquared() <= r2;
}

// ------------------------------------------------------------------ AttackBase / Armament

const SimWorld::Weapon* SimWorld::ActorWeapon(const Actor& a) const
{
    const int w = CombatOf(a).weapon;
    return w >= 0 ? &weapons_[size_t(w)] : NULL;
}

bool SimWorld::HasAttack(const Actor& a) const { return CombatOf(a).hasAttack && ActorWeapon(a) != NULL; }

const SimWorld::Weapon& SimWorld::ArmWeapon(const Actor& a, int k) const { return weapons_[size_t(CombatOf(a).arms[size_t(k)].weapon)]; }

bool SimWorld::WeaponValidAgainstTarget(const Actor& a, const Weapon& w, const SimTarget& t) const
{
    if (t.type == SimTarget::FROZEN)
    {
        const Frozen& f = FrozenAt(t); // IsValidAgainst(FrozenActor, firedBy)
        if (f.owner < 0)
            return false;
        if (!w.canTargetSelf && t.actor == a.index && !actors_[size_t(t.actor)].isDead)
            return false;
        return TargetTypesValid(f.targetTypes, w.validTargets, w.invalidTargets);
    }
    if (t.type == SimTarget::TERRAIN)
    {
        // WeaponInfo.IsValidAgainst(Terrain target): above AirThreshold (128, never changed in d2k) "Air"; else in
        // the map and the terrain's TargetTypes (every d2k terrain type's are "Ground", PackBuilder asserts)
        const char* type = t.pos.z > 128 ? "Air" : "Ground";
        if (t.pos.z <= 128 && !CanStayInCell(CellContaining(t.pos)))
            return false;
        uint32_t mask = 0;
        for (size_t i = 0; i < combatNames_.size(); ++i)
            if (combatNames_[i] == type)
                mask = uint32_t(1) << i;
        return (w.validTargets & mask) != 0 && (w.invalidTargets & mask) == 0;
    }
    if (t.type != SimTarget::ACTOR || !TargetValid(t))
        return false;
    if (!w.canTargetSelf && t.actor == a.index)
        return false;
    return TargetTypesValid(CombatOf(actors_[size_t(t.actor)]).targetTypes, w.validTargets, w.invalidTargets);
}

// WeaponInfo.IsValidAgainst(target, world, firedBy) for actor and terrain targets.
static bool WeaponValidAgainst(const SimWorld& w, uint32_t targetTypes, bool isSelf, bool canTargetSelf,
                               uint32_t valid, uint32_t invalid)
{
    (void)w;
    if (!canTargetSelf && isSelf)
        return false;
    return (valid & targetTypes) != 0 && (invalid & targetTypes) == 0;
}

// AttackBase.ChooseArmamentsForTarget(t, forceAttack): armament k is one of them
bool SimWorld::ArmValidFor(const Actor& a, int k, const SimTarget& t, bool forceAttack) const
{
    const CombatInfo& c = CombatOf(a);
    if (!c.hasAttack)
        return false;
    if (!forceAttack && (t.type == SimTarget::TERRAIN || !TargetValid(t)))
        return false; // TargetTerrainWithoutForceFire is false (no d2k rule sets it)
    // Target.RequiresForceFire (husks, the spice bloom): only a force attack
    if (!forceAttack && t.type == SimTarget::ACTOR && actors_[size_t(t.actor)].eco >= 0 && UnitOf(actors_[size_t(t.actor)]).requiresForceFire)
        return false;
    if (t.type == SimTarget::TERRAIN)
        return WeaponValidAgainstTarget(a, ArmWeapon(a, k), t); // force-fire on terrain (owner == null: no relationship check)
    if (t.type != SimTarget::ACTOR && t.type != SimTarget::FROZEN)
        return false;
    // owner: the frozen actor's (null while it was never seen: no relationship check)
    const int owner = t.type == SimTarget::FROZEN ? FrozenAt(t).owner : actors_[size_t(t.actor)].ownerIndex;
    const int rels = forceAttack ? (1 | 2 | 4) : c.arms[size_t(k)].targetRelationships; // ForceTargetRelationships: all
    if (owner >= 0 && (rels & Relationship(a.ownerIndex, owner)) == 0)
        return false;
    return WeaponValidAgainstTarget(a, ArmWeapon(a, k), t);
}

// AttackBase.ChooseArmamentsForTarget(t, forceAttack).Any()
bool SimWorld::ArmamentValidFor(const Actor& a, const SimTarget& t, bool forceAttack) const
{
    for (int k = 0; k < ArmCount(a); ++k)
        if (ArmValidFor(a, k, t, forceAttack))
            return true;
    return false;
}

// AttackBase.GetMaximumRange (range modifiers are 100%: PackBuilder)
int SimWorld::ArmamentMaxRange(const Actor& a) const
{
    int max = 0;
    for (int k = 0; k < ArmCount(a); ++k)
        if (ArmWeapon(a, k).range > max)
            max = ArmWeapon(a, k).range;
    return max;
}

// AttackBase.GetMinimumRange
int SimWorld::ArmamentMinRange(const Actor& a) const
{
    int min = -1;
    for (int k = 0; k < ArmCount(a); ++k)
        if (min < 0 || ArmWeapon(a, k).minRange < min)
            min = ArmWeapon(a, k).minRange;
    return min < 0 ? 0 : min;
}

// AttackBase.GetMaximumRangeVersusTarget (no paused armaments)
int SimWorld::MaxRangeVersusTarget(const Actor& a, const SimTarget& t) const
{
    int max = 0;
    for (int k = 0; k < ArmCount(a) && CombatOf(a).hasAttack; ++k)
        if (WeaponValidAgainstTarget(a, ArmWeapon(a, k), t) && ArmWeapon(a, k).range > max)
            max = ArmWeapon(a, k).range;
    return max;
}

// AttackBase.GetMinimumRangeVersusTarget
int SimWorld::MinRangeVersusTarget(const Actor& a, const SimTarget& t) const
{
    int min = -1;
    for (int k = 0; k < ArmCount(a) && CombatOf(a).hasAttack; ++k)
        if (WeaponValidAgainstTarget(a, ArmWeapon(a, k), t) && (min < 0 || ArmWeapon(a, k).minRange < min))
            min = ArmWeapon(a, k).minRange;
    return min < 0 ? 0 : min;
}

// AttackBase.HasAnyValidWeapons(t, checkForCenterTargetingWeapons: false, reloadingIsInvalid)
bool SimWorld::HasAnyValidWeapons(const Actor& a, const SimTarget& t, bool reloadingIsInvalid) const
{
    for (int k = 0; k < ArmCount(a); ++k)
        if ((!reloadingIsInvalid || a.arms[size_t(k)].fireDelay <= 0) && WeaponValidAgainstTarget(a, ArmWeapon(a, k), t))
            return true;
    return false;
}

// Attack.TickAttack's ranges over the chosen armaments: the largest MinRange, the smallest MaxRange.
void SimWorld::ChosenRanges(const Actor& a, const SimTarget& t, bool forceAttack, int* minRange, int* maxRange) const
{
    *minRange = 0;
    *maxRange = -1;
    for (int k = 0; k < ArmCount(a); ++k)
    {
        if (!ArmValidFor(a, k, t, forceAttack))
            continue;
        if (ArmWeapon(a, k).minRange > *minRange)
            *minRange = ArmWeapon(a, k).minRange;
        if (*maxRange < 0 || ArmWeapon(a, k).range < *maxRange)
            *maxRange = ArmWeapon(a, k).range;
    }
    if (*maxRange < 0)
        *maxRange = 0;
}

WAngle SimWorld::FacingTolerance(const Actor& a) const { return WAngle::Make(CombatOf(a).facingTolerance); }

// AttackBase.GetTargetPosition: HasAnyValidWeapons(target, checkForCenterTargetingWeapons) is false
// (no TargetActorCenter weapons), so Positions.ClosestToIgnoringPath(pos).
WPos SimWorld::AttackTargetPosition(const Actor& a, const SimTarget& t) const { return AttackTargetPositionFrom(a.pos, t); }

WPos SimWorld::AttackTargetPositionFrom(WPos pos, const SimTarget& t) const
{
    if (TargetPositions(t) && !TargetPositions(t)->empty())
    {
        const std::vector<WPos>& ps = *TargetPositions(t);
        size_t best = 0;
        for (size_t i = 1; i < ps.size(); ++i)
            if (WPos::Diff(ps[i], pos).LengthSquared() < WPos::Diff(ps[best], pos).LengthSquared())
                best = i;
        return ps[best];
    }
    return TargetCenter(t);
}

// AttackBase.TargetInFiringArc
bool SimWorld::TargetInFiringArc(const Actor& a, const SimTarget& t) const
{
    if (a.facing < 0)
        return true;
    const WVec delta = WPos::Diff(AttackTargetPosition(a, t), a.pos);
    if (delta.HorizontalLengthSquared() == 0)
        return true;
    // Util.FacingWithinTolerance
    const WAngle facing = WAngle::Make(a.facing), desired = delta.Yaw(), tol = FacingTolerance(a);
    if (tol.angle == 0 && facing.angle == desired.angle)
        return true;
    const int d = (desired - facing).angle;
    return d <= tol.angle || d >= 1024 - tol.angle;
}

// BodyOrientation.LocalToWorld
static WVec LocalToWorld(const WVec& v, bool fudge, int cameraPitch)
{
    if (!fudge)
        return WVec::Make(v.y, -v.x, v.z);
    return WVec::Make(v.y, -WAngle::Make(cameraPitch).Sin() * v.x / 1024, v.z);
}

// Turreted.WorldOrientation's yaw: LocalOrientation rotated by the body (Mobile.Orientation), quantized to
// the turret's QuantizedFacings (WithSpriteTurret's sequence facings; 0: none).
int SimWorld::TurretWorldYaw(const Actor& a) const
{
    const WAngle world = ComposeYaw(WAngle::Make(a.turretLocal), WAngle::Make(a.facing < 0 ? 0 : a.facing));
    return QuantizeFacing(world, CombatOf(a).turretFacings).angle;
}

// Turreted.Position: body.LocalToWorld(Offset.Rotate(body.QuantizeOrientation(self.Orientation)))
WVec SimWorld::TurretPosition(const Actor& a) const
{
    const CombatInfo& c = CombatOf(a);
    const WAngle body = QuantizeFacing(WAngle::Make(a.facing < 0 ? 0 : a.facing), c.quantizedFacings);
    return LocalToWorld(RotateYaw(c.turretOffset, body), c.classicFudge, c.cameraPitch);
}

// Armament.CalculateMuzzleOffset (no Hovers) of armament k
WVec SimWorld::MuzzleOffset(const Actor& a, int k, const WVec& barrel) const
{
    const CombatInfo& c = CombatOf(a);
    const CombatInfo::Arm& arm = c.arms[size_t(k)];
    const WAngle body = QuantizeFacing(WAngle::Make(a.facing < 0 ? 0 : a.facing), c.quantizedFacings);
    // b.Offset + new WVec(-Recoil, 0, 0)
    const WVec offset = AddV(barrel, WVec::Make(-a.arms[size_t(k)].recoil, 0, 0));
    WVec local;
    if (arm.turret == 1)
    {
        // Turreted.WorldOrientation: the TakeCover turret keeps LocalOrientation 0 (no AttackTurreted).
        const WVec tc = AddV(c.tcTurretOffset, a.isProne ? c.tcProneOffset : WVec::Make(0, 0, 0));
        local = AddV(RotateYaw(offset, WAngle::Make(a.facing < 0 ? 0 : a.facing)), RotateYaw(tc, body));
    }
    else if (arm.turret == 2)
        local = AddV(RotateYaw(offset, WAngle::Make(TurretWorldYaw(a))), RotateYaw(c.turretOffset, body));
    else
        local = RotateYaw(offset, body);
    return LocalToWorld(local, c.classicFudge, c.cameraPitch);
}

// AttackBase.DoAttack's loop (AttackFrontal: over the armaments chosen for the target; AttackTurreted: all)
void SimWorld::CheckFire(Actor& a, const SimTarget& t, bool forceAttack, bool chosenOnly)
{
    for (int k = 0; k < ArmCount(a); ++k)
        if (!chosenOnly || ArmValidFor(a, k, t, forceAttack))
            CheckFireArm(a, k, t);
}

// Armament.CanFire (TakeCover.HasAchievedDesiredFacing is always true; Turreted's is checked)
bool SimWorld::ArmCanFire(const Actor& a, int k, const SimTarget& t) const
{
    const Weapon& w = ArmWeapon(a, k);
    if (a.arms[size_t(k)].fireDelay > 0)
        return false;
    if (CombatOf(a).arms[size_t(k)].turret == 2 && !TurretReady(a))
        return false;
    if (!TargetInRange(t, a.pos, w.range) || (w.minRange != 0 && TargetInRange(t, a.pos, w.minRange)))
        return false;
    return WeaponValidAgainstTarget(a, w, t);
}

// Armament.CheckFire
void SimWorld::CheckFireArm(Actor& a, int k, const SimTarget& t)
{
    const Weapon* w = &ArmWeapon(a, k);
    if (!ArmCanFire(a, k, t))
        return;

    SimActor::ArmState& s = a.arms[size_t(k)];
    if (s.ticksSinceLastShot >= w->reloadDelay)
        s.burst = w->burst;
    s.ticksSinceLastShot = 0;

    const std::vector<WVec>& barrels = CombatOf(a).arms[size_t(k)].barrels;
    do
    {
        s.currentBarrel %= int(barrels.size());
        const WVec barrel = w->burst == 1 ? barrels[size_t(s.currentBarrel)] : barrels[size_t(s.burst % int(barrels.size()))];
        s.currentBarrel++;

        FireBarrel(a, k, t, barrel);

        // Armament.UpdateBurst
        if (--s.burst > 0)
            s.fireDelay = w->burstDelays.size() == 1 ? w->burstDelays[0] : w->burstDelays[size_t(w->burst - (s.burst + 1))];
        else
        {
            const std::vector<int>& rm = UnitModifiers(a, MOD_RELOAD); // ReloadDelayMultiplier (rank)
            s.fireDelay = rm.empty() ? w->reloadDelay : ApplyPercentageModifiers(w->reloadDelay, &rm[0], int(rm.size()));
            if (s.fireDelay <= 0)
                s.fireDelay = 1;
            s.burst = w->burst;
        }
    } while (s.fireDelay == 0 && ArmCanFire(a, k, t));
}

// Armament.FireBarrel with Info.FireDelay 0: the InstantHit projectile is created at once.
void SimWorld::FireBarrel(Actor& a, int k, const SimTarget& t, const WVec& barrel)
{
    // INotifyAttack.PreparingAttack: WithInfantryBody plays its attack animation at the frame end.
    if (CombatOf(a).hasInfantryBody)
        QueueFrameTask(FT_ATTACKING, a.index, 0);

    const Weapon& w = ArmWeapon(a, k);
    if (w.projectile == 0)
    {
        // No projectile (WormJaw): only INotifyAttack.Attacking -> RevealOnFire.
        RevealOnFire(a, t);
        return;
    }
    const WPos source = WPos::Add(a.pos, MuzzleOffset(a, k, barrel));
    WPos passiveTarget = TargetCenter(t);
    if (TargetPositions(t) && !TargetPositions(t)->empty())
    {
        // Target.Positions.ClosestToIgnoringPath(muzzle)
        const std::vector<WPos>& ps = *TargetPositions(t);
        passiveTarget = ps[0];
        for (size_t i = 1; i < ps.size(); ++i)
            if (WPos::Diff(ps[i], source).LengthSquared() < WPos::Diff(passiveTarget, source).LengthSquared())
                passiveTarget = ps[i];
    }
    // Armament.ScheduleDelayedAction(Info.FireDelay, ...): a delay makes the projectile (and the report, the recoil and
    // INotifyAttack.Attacking) follow in Armament.Tick; the args (muzzle position, passive target) are those of the shot.
    if (CombatOf(a).arms[size_t(k)].fireDelay > 0)
    {
        SimActor::DelayedFire d;
        d.ticks = CombatOf(a).arms[size_t(k)].fireDelay;
        d.t = t;
        d.source = source;
        d.passive = passiveTarget;
        a.arms[size_t(k)].delayed.push_back(d);
        return;
    }
    FireProjectile(a, k, t, source, passiveTarget);
}

// The tail of Armament.FireBarrel's delayed action: Projectile.Create(args), World.Add, the report, Recoil, INotifyAttack.Attacking.
void SimWorld::FireProjectile(Actor& a, int k, const SimTarget& t, const WPos& source, const WPos& passiveTarget)
{
    const Weapon& w = ArmWeapon(a, k);
    const int weaponIndex = CombatOf(a).arms[size_t(k)].weapon;
    // Game.Sound.Play(World, Weapon.Report, self.CenterPosition) once the projectile exists
    // (cosmetic event; StartBurstReport is not used by d2k's weapons).
    EmitSound(SOUND_FIRED, weaponIndex, a.pos);
    a.arms[size_t(k)].recoil = CombatOf(a).arms[size_t(k)].recoil; // after Projectile.Create: Recoil = Info.Recoil
    if (w.projectile == 2)
    {
        // Bullet (the rockets): Projectile.Create (its constructor's draws), World.Add -- ticks in this
        // tick's effect pass (Bullet.Tick: no impact on its first tick), with the armament's modifiers.
        CreepEffect b = MakeBullet(weaponIndex, a.index, source, passiveTarget, &UnitModifiers(a, MOD_INACCURACY));
        b.damageModifiers = UnitModifiers(a, MOD_FIREPOWER);
        b.seq = ++effectSeq_;
        creepEffects_.push_back(b);
        RevealOnFire(a, t);
        return;
    }
    if (w.projectile == 3)
    {
        // Missile (missile.cpp): ProjectileArgs.Facing = MuzzleOrientation's yaw (LocalYaw 0: the turret's
        // WorldOrientation, else the body's), GuidedTarget = the target.
        if (CombatOf(a).arms[size_t(k)].turret == 1)
        {
            LogLine("simworld: a Missile from a TakeCover turret (not ported)");
            SimAbort();
        }
        const int yaw = CombatOf(a).arms[size_t(k)].turret == 2 ? TurretWorldYaw(a) : (a.facing < 0 ? 0 : a.facing);
        CreepEffect m = MakeMissile(weaponIndex, a.index, source, passiveTarget, t, WAngle::Make(yaw).Facing(),
                                    &UnitModifiers(a, MOD_INACCURACY));
        m.damageModifiers = UnitModifiers(a, MOD_FIREPOWER);
        m.seq = ++effectSeq_;
        creepEffects_.push_back(m);
        RevealOnFire(a, t);
        return;
    }
    if (w.projectile == 4)
    {
        // SonicBlast: Projectile.Create (its constructor's draws), World.Add -- ticks in this tick's effect pass
        CreepEffect b = MakeSonicBlast(weaponIndex, a.index, source, passiveTarget, &UnitModifiers(a, MOD_INACCURACY));
        b.damageModifiers = UnitModifiers(a, MOD_FIREPOWER);
        b.seq = ++effectSeq_;
        creepEffects_.push_back(b);
        RevealOnFire(a, t);
        return;
    }
    if (w.projectile == 5)
    {
        // GravityBomb: ProjectileArgs.Facing = the body's facing (no turret); Velocity converted (Y, -X, Z) and
        // rotated by it, Acceleration only converted. Added now, ticks in this tick's effect pass.
        const int yaw = a.facing < 0 ? 0 : a.facing;
        CreepEffect b;
        b.kind = 5;
        b.removed = false;
        b.firedBy = a.index;
        b.weapon = weaponIndex;
        b.source = b.pos = b.lastPos = source;
        b.target = passiveTarget;
        b.velocity = RotateYaw(WVec::Make(w.gVelocity.y, -w.gVelocity.x, w.gVelocity.z), WAngle::Make(yaw));
        b.damageModifiers = UnitModifiers(a, MOD_FIREPOWER);
        b.seq = ++effectSeq_;
        creepEffects_.push_back(b);
        RevealOnFire(a, t);
        return;
    }
    if (w.projectile != 1)
    {
        LogLine("simworld: an armament firing a %s (not ported)", w.name.c_str());
        SimAbort();
    }


    // InstantHit constructor
    InstantHit p;
    p.firedBy = a.index;
    p.weapon = weaponIndex;
    p.source = source;
    p.facing = a.facing;
    p.removed = false;
    p.damageModifiers = UnitModifiers(a, MOD_FIREPOWER); // Armament: IFirepowerModifier (rank)
    if (w.inaccuracy > 0)
    {
        // Util.GetProjectileInaccuracy (InaccuracyMultiplier of the rank; range modifiers are 100%)
        const std::vector<int>& im = UnitModifiers(a, MOD_INACCURACY);
        const int inaccuracy = im.empty() ? w.inaccuracy : ApplyPercentageModifiers(w.inaccuracy, &im[0], int(im.size()));
        const int length = WPos::Diff(passiveTarget, source).Length();
        int maxOffset = inaccuracy;
        if (w.inaccuracyType == 0)
            maxOffset = inaccuracy * length / w.range;
        else if (w.inaccuracyType == 1)
            maxOffset = inaccuracy * length / 1024;
        // WVec.FromPDF(SharedRandom, 2): WDist.FromPDF for X, then for Y
        const int x0 = sharedRandom_.Next(-1024, 1024);
        const int x1 = sharedRandom_.Next(-1024, 1024);
        const int y0 = sharedRandom_.Next(-1024, 1024);
        const int y1 = sharedRandom_.Next(-1024, 1024);
        const int px = (x0 + x1) / 2, py = (y0 + y1) / 2;
        const WVec offset = WVec::Make(px * maxOffset / 1024, py * maxOffset / 1024, 0);
        p.target = SimTarget::FromPos(WPos::Add(passiveTarget, offset));
    }
    else
        p.target = SimTarget::FromPos(passiveTarget);
    p.seq = ++effectSeq_;
    effects_.push_back(p); // World.Add: ticks in this tick's effect pass
    RevealOnFire(a, t);
}

// InstantHit.Tick -> WeaponInfo.Impact -> warheads
void SimWorld::TickInstantHit(InstantHit& p)
{
    const Weapon& w = weapons_[size_t(p.weapon)];
    const WPos pos = p.target.pos; // terrain target (InstantHit always targets a position here)
    const std::vector<int> modifiers = p.damageModifiers; // copy: the impact may add effects
    const size_t soundIndex = soundEvents_.size(), fxIndex = impactFx_.size(); // gaps-sim
    uint32_t effectMask = 0;
    EmitSound(SOUND_IMPACT, p.weapon, pos); // WeaponInfo.Impact (cosmetic: the warheads' ImpactSounds)
    EmitImpactFx(p.weapon, pos, p.firedBy); // package B
    for (size_t i = 0; i < w.warheads.size(); ++i)
    {
        ImpactEffectNote(w, i, pos, p.firedBy, &effectMask); // gaps-sim
        if (w.warheads[i].kind == 1)
            SpreadDamage(w, w.warheads[i], pos, p.firedBy, modifiers);
        else if (w.warheads[i].kind == 8)
            CreateEffectImpact(w.warheads[i], pos, p.firedBy);
        else if (w.warheads[i].kind == 4)
            HitTile(pos, w.warheads[i].damage); // DamagesConcreteWarhead
    }
    ImpactEffectPatch(w, soundIndex, fxIndex, effectMask); // gaps-sim
    p.removed = true; // world.AddFrameEndTask(w => w.Remove(this))
}

// HitShape.DistanceFromEdge of the closest of the actor's HitShapes (all enabled in d2k): SpreadDamage
// (DamageCalculationType HitShape), CreateEffect's ActorTypeAtImpact.
int SimWorld::HitShapeDistance(const Actor& victim, WPos pos)
{
    const CombatInfo& vc = CombatOf(victim);
    // HitShape: the closest of the actor's HitShapes (all enabled in d2k), DistanceFromEdge(pos, origin,
    // orientation): above VerticalTopOffset / below VerticalBottomOffset measured from that edge's plane
    if (vc.shapes.empty())
    {
        LogLine("simworld: HitShape damage without the shapes (not ported)");
        SimAbort();
    }
    int closest = 0x7FFFFFFF;
    for (size_t k = 0; k < vc.shapes.size(); ++k)
    {
        const Shape& h = vc.shapes[k];
        int dz = 0;
        if (pos.z > victim.pos.z + h.top)
            dz = pos.z - (victim.pos.z + h.top);
        else if (pos.z < victim.pos.z + h.bottom)
            dz = pos.z - (victim.pos.z + h.bottom);
        const WVec d = WVec::Make(pos.x - victim.pos.x, pos.y - victim.pos.y, dz);
        int dist;
        if (h.type == 1)
            dist = d.Length() - h.radius > 0 ? d.Length() - h.radius : 0; // Circle
        else
        {
            // Rectangle (LocalYaw 0, PackBuilder): rotated by -Orientation (none without a facing)
            if (victim.facing > 0)
            {
                LogLine("simworld: rectangle HitShape damage on a rotated actor (not ported)");
                SimAbort();
            }
            const int ex = (d.x - h.cx < 0 ? h.cx - d.x : d.x - h.cx) - h.qx;
            const int ey = (d.y - h.cy < 0 ? h.cy - d.y : d.y - h.cy) - h.qy;
            dist = WVec::Make(ex > 0 ? ex : 0, ey > 0 ? ey : 0, 0).HorizontalLength();
        }
        if (dist < closest)
            closest = dist;
    }
    return closest;
}

// CreateEffectWarhead.DoImpact with an Inaccuracy: the explosion's position draws WVec.FromPDF(SharedRandom, 2)
// when the impact counts -- a valid actor whose HitShape holds the position (ImpactActors), else no invalid one and
// valid terrain (AirThreshold: "Air", else the cell's "Ground" in the map).
void SimWorld::CreateEffectImpact(const Warhead& wh, WPos pos, int firedBy)
{
    const int owner = SourceOwner(firedBy);
    int atImpact = 0; // ImpactActorType: 0 None, 1 Valid, 2 Invalid
    if (wh.impactActors)
    {
        std::vector<int> found;
        FindActorsInCircle(pos, largestActorRadius_, &found); // FindActorsOnCircle(pos, WDist.Zero)
        for (size_t n = 0; n < found.size() && atImpact != 1; ++n)
        {
            const Actor& v = actors_[size_t(found[n])];
            if (!wh.affectsParent && found[n] == firedBy)
                continue;
            if (CombatOf(v).shapes.empty() || CombatOf(v).hitShape == 0 || HitShapeDistance(v, pos) > 0)
                continue;
            if ((wh.validRelationships & Relationship(owner, v.ownerIndex)) != 0 &&
                TargetTypesValid(CombatOf(v).targetTypes, wh.validTargets, wh.invalidTargets))
                atImpact = 1;
            else
                atImpact = 2;
        }
    }
    if (atImpact == 2)
        return;
    if (atImpact == 0)
    {
        const CPos cell = CellContaining(pos);
        if (!CanStayInCell(cell)) // Map.Contains
            return;
        const char* type = pos.z > wh.airThreshold ? "Air" : "Ground";
        uint32_t mask = 0;
        for (size_t i = 0; i < combatNames_.size(); ++i)
            if (combatNames_[i] == type)
                mask = uint32_t(1) << i;
        if (!TargetTypesValid(mask, wh.validTargets, wh.invalidTargets))
            return;
    }
    for (int k = 0; k < 4; ++k)
        sharedRandom_.Next(-1024, 1024); // WDist.FromPDF(r, 2) for X, then Y: only the (cosmetic) position
}

// SpreadDamageWarhead.DoImpact(pos, firedBy, args)
void SimWorld::SpreadDamage(const Weapon& w, const Warhead& wh, WPos pos, int firedBy, const std::vector<int>& modifiers)
{
    (void)w;
    const int attackerOwner = SourceOwner(firedBy); // a player actor (the Death Hand) has no Actor here
    const int outer = wh.range.back();
    // World.FindActorsOnCircle(pos, outer): FindActorsInCircle(pos, outer + LargestActorRadius), in
    // ActorMap bin order (spatial.cpp).
    std::vector<int> found;
    FindActorsInCircle(pos, outer + largestActorRadius_, &found);
    for (size_t n = 0; n < found.size(); ++n)
    {
        const size_t i = size_t(found[n]);
        Actor& victim = actors_[i];

        // DamageWarhead.IsValidAgainst
        const CombatInfo& vc = CombatOf(victim);
        if (vc.maxHp < 0)
            continue;
        if (!wh.affectsParent && int(i) == firedBy)
            continue;
        if ((wh.validRelationships & Relationship(attackerOwner, victim.ownerIndex)) == 0)
            continue;
        if (!TargetTypesValid(vc.targetTypes, wh.validTargets, wh.invalidTargets))
            continue;
        if (vc.hitShape == 0)
            continue; // Cannot be damaged without an active HitShape.

        int falloffDistance = 0;
        if (wh.calcType == 0)
        {
            falloffDistance = HitShapeDistance(victim, pos);
        }
        else if (wh.calcType == 1)
        {
            if (vc.targetablePositions.empty())
                falloffDistance = WPos::Diff(victim.pos, pos).Length();
            else
            {
                falloffDistance = WPos::Diff(vc.targetablePositions[0], pos).Length();
                for (size_t k = 1; k < vc.targetablePositions.size(); ++k)
                {
                    const int d = WPos::Diff(vc.targetablePositions[k], pos).Length();
                    if (d < falloffDistance)
                        falloffDistance = d;
                }
            }
        }
        else
            falloffDistance = WPos::Diff(victim.pos, pos).Length();

        if (falloffDistance > outer)
            continue;

        // GetDamageFalloff
        int falloff = 0;
        int inner = wh.range[0];
        for (size_t k = 1; k < wh.range.size(); ++k)
        {
            const int o = wh.range[k];
            if (o > falloffDistance)
            {
                falloff = LerpInt(wh.falloff[k - 1], wh.falloff[k], falloffDistance - inner, o - inner);
                break;
            }
            inner = o;
        }

        // DamageWarhead.InflictDamage: modifiers + falloff + DamageVersus
        std::vector<int> mods(modifiers);
        mods.push_back(falloff);
        if (!wh.versusArmor.empty())
        {
            int versus = 100;
            for (size_t k = 0; k < wh.versusArmor.size(); ++k)
                if (wh.versusArmor[k] == vc.armor)
                {
                    const int pct = wh.versusPercent[k];
                    versus = ApplyPercentageModifiers(100, &pct, 1);
                }
            mods.push_back(versus);
        }
        const int damage = ApplyPercentageModifiers(wh.damage, &mods[0], int(mods.size()));
        InflictDamage(victim, firedBy, damage, wh.damageTypes);
    }
}

// Health.InflictDamage (+ INotifyDamage: TakeCover, AutoTarget; INotifyKilled; Dispose)
void SimWorld::InflictDamage(Actor& victim, int attacker, int damage, uint32_t damageTypes, bool ignoreModifiers)
{
    if (victim.hp <= 0)
        return; // IsDead: overkill

    const int oldDamageState = DamageStateOf(victim);
    const CombatInfo& vc = CombatOf(victim);
    if (damage > 0 && !ignoreModifiers)
    {
        int mods[16];
        int n = 0;
        // TerrainModifiesDamage (the attacker is never an ally healing here: damage > 0)
        const CPos c = CellContaining(victim.pos);
        const int terrain = terrain_[size_t(c.Y()) * mapW_ + c.X()];
        for (size_t k = 0; k < vc.terrainModIndex.size(); ++k)
            if (vc.terrainModIndex[k] == terrain)
                mods[n++] = vc.terrainModPercent[k];
        // TakeCover.GetDamageModifier
        if (vc.hasTakeCover && victim.isProne && damageTypes != 0)
        {
            int pcts[8];
            int m = 0;
            for (size_t k = 0; k < vc.tcModTypes.size() && m < 8; ++k)
                if (vc.tcModTypes[k] & damageTypes)
                    pcts[m++] = vc.tcModPercent[k];
            mods[n++] = ApplyPercentageModifiers(100, pcts, m);
        }
        // DamageMultiplier of the rank (units.cpp)
        if (victim.eco >= 0)
        {
            const std::vector<int>& dm = UnitModifiers(victim, MOD_DAMAGE);
            for (size_t k = 0; k < dm.size() && n < 16; ++k)
                mods[n++] = dm[k];
        }
        damage = ApplyPercentageModifiers(damage, mods, n);
    }

    victim.hp -= damage;
    if (victim.hp < 0)
        victim.hp = 0;
    if (victim.hp > vc.maxHp)
        victim.hp = vc.maxHp;

    // Cloak.Damaged (its place among the INotifyDamage traits changes nothing: only remainingTime)
    if (vc.cloak && damage != 0)
        CloakUncloak(victim, damage < 0 ? (attacker == victim.index ? 256 : 128) : 64); // SelfHeal / Heal / Damage

    // INotifyDamage, in the actor's trait order: ScriptTriggers first (every exported actor type), then
    // TakeCover before AutoTarget (PackBuilder).
    if (script_)
    {
        const int vi = victim.index;
        script_->OnDamaged(vi, attacker, damage);
        if (&victim != &actors_[size_t(vi)])
            SimAbort(); // shortcut: a Lua OnDamaged callback must not reallocate the actor list
    }
    if (vc.hasTakeCover && damage > 0 && (damageTypes & vc.tcDamageTriggers) != 0)
    {
        if (!victim.isProne)
            victim.isProne = true; // SetProneState(true): ProneOffset via MuzzleOffset
        victim.remainingDuration = vc.tcDuration;
    }

    // ScalePowerWithHealth.Damaged (PowerManager.UpdateActor), WithDamageOverlay.Damaged (buildings;
    // units have no AutoTarget overlap); ChangesHealth.Damaged
    if (victim.eco >= 0 && EcoOf(victim).scalePower)
        PowerUpdateActor(victim);
    OverlaysDamaged(victim, damage);
    ChangesHealthDamaged(victim, damage);

    // AutoTarget.Damaged
    SimTarget overridden;
    if (vc.hasAutoTarget && victim.current == NULL && victim.stance >= 1 && damage >= 0 &&
        !AutoTargetOverride(victim, &overridden)) // a target overriding auto-targeting (AttackFollow)
    {
        // a player actor (attacker < -1) is never in the world: no retaliation
        Actor& att = actors_[size_t(attacker >= 0 ? attacker : victim.index)];
        // ActiveAttackBases.Any(a => a.HasAnyValidWeapons(attackerAsTarget)); AppearsFriendlyTo
        bool validWeapon = false;
        // (Target.Type: a dead attacker -- killed earlier in the frame, still in the world until its frame end task -- is Invalid)
        for (int k = 0; k < ArmCount(victim) && HasAttack(victim) && attacker >= 0 && att.inWorld && !att.isDead && !validWeapon; ++k)
        {
            const Weapon& w = ArmWeapon(victim, k);
            validWeapon = WeaponValidAgainst(*this, CombatOf(actors_[size_t(attacker)]).targetTypes, attacker == victim.index,
                                             w.canTargetSelf, w.validTargets, w.invalidTargets);
        }
        // Don't fire at an invisible enemy when we can't move to reveal it (C#)
        const bool seen = AllowMove(victim) || CanBeViewedByPlayer(att, victim.ownerIndex);
        if (attacker >= 0 && att.inWorld && seen && validWeapon && Relationship(victim.ownerIndex, att.ownerIndex) != 4)
        {
            int aggressor = attacker;
            if (victim.stance > 1)
            {
                const SimTarget t = ScanForTarget(victim, AllowMove(victim), true);
                if (t.type == SimTarget::ACTOR)
                    aggressor = t.actor;
            }
            AutoTargetAttack(victim, ActorTarget(aggressor), AllowMove(victim));
        }
    }

    // the owner's player actor's INotifyDamage (Health.InflictDamage: after the victim's own): ModularBot -> IBotRespondToAttack
    if (!botMods_.empty())
        BotRespondToAttack(victim, attacker, damage, oldDamageState, DamageStateOf(victim));

    if (victim.hp == 0 && victim.eco >= 0 && EcoOf(victim).bloom)
    {
        // a spice bloom killed by damage (a shell's spread, Atreides 04): SpiceBloom.Killed bursts as at its end
        victim.deathTypes = damageTypes;
        BloomKill(victim, attacker);
        return;
    }
    if (victim.hp == 0)
    {
        victim.isDead = true;
        victim.deathTypes = damageTypes;
        OnKilled(victim, attacker, damage); // FireProjectilesOnDeath, FireWarheadsOnDeath (plan P9)
        // INotifyKilled: FireProjectilesOnDeath / FireWarheadsOnDeath above (OnKilled); the rest has no
        // simulation effect (WithDeathAnimation: one-element list). Actor.Dispose: removed at the frame end.
        QueueFrameTask(FT_DISPOSE, victim.index, 0);
    }
}

// ------------------------------------------------------------------ AutoTarget

bool SimWorld::AllowMove(const Actor& a) const { return CombatOf(a).atAllowMovement && a.stance > 2; }

// AutoTarget.ScanForTarget(self, allowMove, allowTurn, ignoreScanInterval: false)
SimTarget SimWorld::ScanForTarget(Actor& a, bool allowMove, bool allowTurn, bool ignoreScanInterval)
{
    if ((ignoreScanInterval || a.nextScanTime <= 0) && HasAttack(a))
    {
        const CombatInfo& c = CombatOf(a);
        SimTarget existing;
        if (AutoTargetOverride(a, &existing)) // IOverrideAutoTarget (AttackFollow)
            return existing;
        if (!ignoreScanInterval)
            a.nextScanTime = sharedRandom_.Next(c.atMinScan, c.atMaxScan);
        if (c.targetRelationships != 0) // UnforcedAttackTargetStances
        {
            const SimTarget t = ChooseTarget(a, allowMove, allowTurn);
            if (t.type != SimTarget::INVALID)
                return t;
        }
    }
    return SimTarget::Invalid();
}

// AutoTarget.ChooseTarget: the actors in range the owner can see (FindActorsInCircle), then (when the
// unit may move or its attack TargetFrozenActors) the owner's visible frozen actors in range (FrozenActorsInCircle), in OpenRA's bin
// order (spatial.cpp).
SimTarget SimWorld::ChooseTarget(Actor& a, bool allowMove, bool allowTurn)
{
    const CombatInfo& c = CombatOf(a);
    SimTarget chosen = SimTarget::Invalid();
    int chosenPriority = -2147483647 - 1;
    int chosenRange = 0;
    if (c.prioPriority.empty())
        return chosen;

    const int range = c.atScanRadius > 0 ? c.atScanRadius * 1024 : ArmamentMaxRange(a);
    std::vector<int> inRange, frozenInRange;
    FindActorsInCircle(a.pos, range, &inRange);
    if (allowMove || c.targetFrozenActors)
        FrozenActorsInCircle(a.ownerIndex, a.pos, range, &frozenInRange);
    for (size_t n = 0; n < inRange.size() + frozenInRange.size(); ++n)
    {
        const size_t i = size_t(n < inRange.size() ? inRange[n] : frozenInRange[n - inRange.size()]);
        const Actor& t = actors_[i];
        SimTarget target;
        int owner;
        uint32_t types;
        if (n < inRange.size())
        {
            target = ActorTarget(int(i));
            if (!TargetValid(target))
                continue;
            // attackStances == Enemy && !target.AppearsHostileTo(self)
            if (c.targetRelationships == 1 && Relationship(a.ownerIndex, t.ownerIndex) != 1)
                continue;
            if (PreventsAutoTarget(a, t) || !CanBeViewedByPlayer(t, a.ownerIndex))
                continue;
            owner = t.ownerIndex;
            types = CombatOf(actors_[i]).targetTypes;
        }
        else
        {
            // FrozenActorLayer.FrozenActorsInCircle(world, self.CenterPosition, scanRange)
            const Frozen* f = FrozenOf(a.ownerIndex, int(i));
            if (c.targetRelationships == 1 && Relationship(a.ownerIndex, f->owner) == 4)
                continue;
            if (shroud_[size_t(a.ownerIndex)].isBot && t.isDead)
                continue;
            target = SimTarget::FromFrozen(int(i), a.ownerIndex);
            owner = f->owner;
            types = f->targetTypes;
        }

        std::vector<int> valid;
        for (size_t k = 0; k < c.prioPriority.size(); ++k)
        {
            if (c.prioPriority[k] < chosenPriority)
                continue;
            if (!PriorityActive(a, k)) // stance-attackanything / AttackMoveCondition -> ignore-creeps (simgaps.cpp)
                continue;
            if ((c.prioRelationships[k] & Relationship(a.ownerIndex, owner)) == 0)
                continue;
            if (!TargetTypesValid(types, c.prioValid[k], c.prioInvalid[k]))
                continue;
            valid.push_back(int(k));
        }
        if (valid.empty())
            continue;

        // ChooseArmamentsForTarget(target, false), range-filtered when the unit may not move.
        bool armed = false;
        for (int k = 0; k < ArmCount(a) && !armed; ++k)
            armed = ArmValidFor(a, k, target, false) &&
                (allowMove || (TargetInRange(target, a.pos, ArmWeapon(a, k).range) && !TargetInRange(target, a.pos, ArmWeapon(a, k).minRange)));
        if (!armed)
            continue;
        if (!allowTurn && !TargetInFiringArc(a, target))
            continue;

        const int targetRange = WPos::Diff(TargetCenter(target), a.pos).Length();
        for (size_t k = 0; k < valid.size(); ++k)
        {
            const int prio = c.prioPriority[size_t(valid[k])];
            if (chosen.type == SimTarget::INVALID || chosenPriority < prio || (chosenPriority == prio && targetRange < chosenRange))
            {
                chosen = target;
                chosenPriority = prio;
                chosenRange = targetRange;
            }
        }
    }
    return chosen;
}

// AutoTarget.Attack -> AttackBase.AttackTarget(target, AutoTarget, queued: false, allowMove)
void SimWorld::AutoTargetAttack(Actor& a, const SimTarget& t, bool allowMove)
{
    if (!HasAttack(a) || !TargetValidFor(t, a.index))
        return;
    AttackTarget(a, t, false, allowMove, false); // AttackSource.AutoTarget, not queued
}

// ------------------------------------------------------------------ WithInfantryBody

// WithInfantryBody.PlayStandAnimation (the stand sequence exists for every supported infantry)
void SimWorld::PlayStandAnimation(Actor& a)
{
    a.wibState = 3; // Waiting
    a.anim.hasTickFunc = true;
    a.anim.then = false; // PlayRepeating: no callback ever
}

// RenderSprites.Tick -> Animation.Tick(40) for the body animation.
void SimWorld::AnimTick(Actor& a)
{
    SimAnimation& an = a.anim;
    if (!an.then || !an.hasTickFunc)
        return; // repeating animations never call back
    an.timeUntilNextFrame -= 40;
    while (an.timeUntilNextFrame <= 0)
    {
        ++an.frame;
        if (an.frame >= an.length)
        {
            an.frame = an.length - 1;
            an.hasTickFunc = false;
            if (an.callback == ANIM_STAND)
                PlayStandAnimation(a);
            return; // the rest of the loop only advances a repeating animation
        }
        an.timeUntilNextFrame += an.tick;
    }
}

// WithInfantryBody.Attacking (frame end task queued by PreparingAttack)
void SimWorld::InfantryAttacking(Actor& a)
{
    const CombatInfo& c = CombatOf(a);
    const int k = IsModifyingSequence(a) ? 1 : 0;
    if (!c.attackSeqExists[k])
        return;
    a.wibState = 1; // Attacking
    a.anim.hasTickFunc = true;
    a.anim.then = true;
    a.anim.callback = ANIM_STAND;
    a.anim.frame = 0;
    a.anim.length = c.attackSeqLength[k];
    a.anim.tick = c.attackSeqTick[k];
    a.anim.timeUntilNextFrame = a.anim.tick;
}

// ------------------------------------------------------------------ ticking

// Actor.Tick, then INotifyIdle.TickIdle for actors that were idle.
void SimWorld::ActorTick(Actor& a)
{
    const bool wasIdle = a.current == NULL;
    a.current = RunActivity(*this, a, a.current);

    if (!wasIdle && a.current == NULL)
    {
        // INotifyBecomingIdle: Mobile.OnBecomingIdle queues a move out of a transit-only cell (the repair pad);
        // Wanders.OnBecomingIdle (the sandworm) draws its countdown; Aircraft + AutoCarryall (engine/carryall.cpp).
        if (a.mobileType >= 0 && a.inWorld && !MobileCanStayInCell(a.cell))
        {
            // Mobile.OnBecomingIdle: QueueActivity(MoveTo(self.Location, evaluateNearestMovableCell: true))
            QueueActivity(a, true, Own(a, new MoveActivity2(a.cell, 0, true)));
        }
        if (a.eco >= 0 && CreepOf(a).worm)
            WormBecomingIdle(a);
        if (a.eco >= 0 && EcoOf(a).aircraft && a.inWorld)
            AircraftBecomingIdle(a);
        a.current = RunActivity(*this, a, a.current);
    }
    else if (wasIdle)
        TickIdle(a);
    SweepActivities(a);
}

void SimWorld::TickIdle(Actor& a)
{
    // ScriptTriggers.TickIdle: the first INotifyIdle of every actor that has it (plan P7)
    if (script_)
        script_->OnIdle(a.index);
    const CombatInfo& c = CombatOf(a);
    // WithInfantryBody.TickIdle
    if (c.hasInfantryBody && !c.idleLength.empty() && !IsModifyingSequence(a))
    {
        if (a.wibState == 3) // Waiting
        {
            a.wibState = 0; // Idle
            a.idleSequence = sharedRandom_.Next(int(c.idleLength.size()));
            a.idleDelay = sharedRandom_.Next(c.minIdleDelay, c.maxIdleDelay);
        }
        else if (a.wibState == 0 && a.idleDelay > 0 && --a.idleDelay == 0)
        {
            a.wibState = 4; // IdleAnimating
            a.anim.hasTickFunc = true;
            a.anim.then = true;
            a.anim.callback = ANIM_STAND;
            a.anim.frame = 0;
            a.anim.length = c.idleLength[size_t(a.idleSequence)];
            a.anim.tick = c.idleTick[size_t(a.idleSequence)];
            a.anim.timeUntilNextFrame = a.anim.tick;
        }
    }

    // AutoTarget.TickIdle
    if (c.hasAutoTarget && c.atScanOnIdle && a.stance >= 2)
    {
        const bool allowTurn = c.atAllowTurning && a.stance > 0;
        const SimTarget t = ScanForTarget(a, AllowMove(a), allowTurn);
        if (t.type != SimTarget::INVALID)
            AutoTargetAttack(a, t, AllowMove(a));
    }

    // Wanders.TickIdle (Sandworm, plan P9)
    if (a.eco >= 0 && CreepOf(a).worm)
        WandersTickIdle(a);
}

// The ITick traits of one actor, in their trait order (PackBuilder checks it): RenderSprites,
// Mobile, WithInfantryBody, TakeCover, AttackBase, AutoTarget, Armament; the P6 actors' traits
// (D2kBuilding, KillsSelf, Aircraft, SpiceBloom, the body animation) come first: their trait lists
// (PackBuilder PACKBUILDER_TRAITS) have no other simulation trait before them.
void SimWorld::TraitTicks(Actor& a)
{
    const CombatInfo& c = CombatOf(a);
    const EcoInfo& e = EcoOf(a);

    // Crate.Tick: Duration (skirmish: from the "skirmish" entry): removed after that many ticks in the world
    if (skActive_ && c.crate && sk_.crateDuration != 0 && a.inWorld && ++a.crateTicks >= sk_.crateDuration)
        DisposeActor(a);
    if (e.harvester || e.makePause || e.makeBuilding)
        BodyAnimTick(a); // RenderSprites
    if (!a.overlays.empty())
        OverlaysAnimTick(a); // RenderSprites (the overlays' animations)
    if (e.d2k)
        BuildingTick(a);
    if (!a.demolitions.empty())
        DemolishableTick(a); // after D2kBuilding / Mobile, before TemporaryOwnerManager and Health (PACKBUILDER_TRAITS)
    if (c.tempOwner || !a.capturedExpiries.empty())
        DeviatorTraitsTick(a);
    if (c.cloak)
        CloakTick(a);
    ShroudRevealTick(a); // AffectsShroud.Tick (a RevealsShroud pair switched by "disabled")
    if (e.killsSelf)
        KillsSelfTick(a);
    if (c.bomber)
        AttackBomberTick(a); // before Health, Aircraft, Armament (PACKBUILDER_TRAITS)
    if (e.aircraft)
        AircraftTick(a);
    if (e.bloom)
        BloomTick(a);
    if (a.eco >= 0 && EcoOf(a).repairable && a.inWorld)
        RepairTick(a); // RepairableBuilding (after D2kBuilding, before WithDamageOverlay)
    if (!a.overlays.empty())
        OverlaysTick(a); // WithDamageOverlay (after D2kBuilding in the buildings' trait order)
    if (!a.inWorld && Disposed(a))
        return;

    if (c.hasInfantryBody)
        AnimTick(a);

    if (a.mobileType >= 0)
    {
        // Mobile.UpdateMovement
        int types = 0;
        if (WVec::Make(a.oldPos.x - a.pos.x, a.oldPos.y - a.pos.y, 0).HorizontalLengthSquared() != 0)
            types |= MT_HORIZONTAL;
        if (a.oldPos.z != a.pos.z)
            types |= MT_VERTICAL;
        if (a.oldFacing != a.facing)
            types |= MT_TURN;
        // CurrentMovementTypes setter: INotifyMoving (RevealsShroud recalculates at the stop).
        const bool stopped = types != a.movementTypes && types == 0;
        a.movementTypes = types;
        if (stopped)
            ShroudMovementStopped(a);
        // Locomotor.UpdateCellBlocking: a paused Mobile ("notmobile": locked or carried) is not movable.
        map_.SetKind(a.mapSlot, MobilePaused(a) ? NOT_MOBILE : (types & MT_HORIZONTAL) ? MOBILE_MOVING : MOBILE_STATIONARY);
        a.oldPos = a.pos;
        a.oldFacing = a.facing;
    }

    // ChangesHealth.Tick (after Mobile, before WithInfantryBody / AttackFrontal in every trait list)
    if (!a.healTicks.empty())
        ChangesHealthTick(a);

    if (c.hasInfantryBody)
    {
        // WithInfantryBody.Tick (rsm = TakeCover)
        if (c.hasTakeCover)
        {
            if (a.wasModifying != IsModifyingSequence(a))
                a.wibDirty = true;
            a.wasModifying = IsModifyingSequence(a);
        }
        const bool moving = (a.movementTypes & MT_HORIZONTAL) != 0;
        if ((a.wibState != 2 || a.wibDirty) && moving)
        {
            a.wibState = 2; // Moving: PlayRepeating(run)
            a.anim.hasTickFunc = true;
            a.anim.then = false;
        }
        else if (((a.wibState == 2 || a.wibDirty) && !moving) || ((a.wibState == 0 || a.wibState == 4) && a.current != NULL))
            PlayStandAnimation(a);
        a.wibDirty = false;
    }

    if (c.hasTakeCover && c.tcDuration >= 0)
    {
        // TakeCover.Tick (the Turreted base never turns: no AttackTurreted)
        if (a.remainingDuration > 0)
            a.remainingDuration--;
        if (a.isProne && a.remainingDuration == 0)
            a.isProne = false;
    }

    // Turreted.Tick, then AttackTurreted (AttackFollow.Tick) -- the trait order PackBuilder checks
    if (c.hasTurret)
        TurretTick(a);
    if (c.attackFollow)
        AttackFollowTick(a);
    else
        a.wasAiming = a.isAiming; // AttackBase.Tick: aiming notifications only (no INotifyAiming in the supported rules).

    if (c.hasAutoTarget && a.nextScanTime > 0)
        --a.nextScanTime;

    for (size_t k = 0; k < a.arms.size(); ++k)
    {
        // Armament.Tick, per armament in trait order
        SimActor::ArmState& s = a.arms[k];
        if (s.ticksSinceLastShot < ArmWeapon(a, int(k)).reloadDelay)
            ++s.ticksSinceLastShot;
        if (s.fireDelay > 0)
            --s.fireDelay;
        const int recovery = c.arms[k].recoilRecovery;
        s.recoil = s.recoil - recovery > 0 ? s.recoil - recovery : 0;
        // delayedActions: --Ticks <= 0 runs the action (this tick's), then removed
        for (size_t d = 0; d < s.delayed.size(); ++d)
            if (--s.delayed[d].ticks <= 0)
            {
                const SimActor::DelayedFire due = s.delayed[d];
                FireProjectile(a, int(k), due.t, due.source, due.passive);
            }
        s.delayed.erase(std::remove_if(s.delayed.begin(), s.delayed.end(), DelayedDone()), s.delayed.end());
    }

    // Sandworm.Tick (its last ITick trait, PackBuilder PACKBUILDER_TRAITS)
    if (a.eco >= 0 && CreepOf(a).worm)
        SandwormTick(a);
}

// Frees the activities no longer reachable from the current one (C# leaves them to the GC).
void SimWorld::SweepActivities(Actor& a)
{
    if (a.activities.empty())
        return;
    for (size_t i = 0; i < a.activities.size(); ++i)
        a.activities[i]->mark = false;
    std::vector<Activity*> stack;
    if (a.current)
        stack.push_back(a.current);
    if (a.requestedPreset) // AttackFollow compares against it: keep it alive while referenced
        stack.push_back(a.requestedPreset);
    while (!stack.empty())
    {
        Activity* act = stack.back();
        stack.pop_back();
        if (act->mark)
            continue;
        act->mark = true;
        if (act->RawChild())
            stack.push_back(act->RawChild());
        if (act->RawNext())
            stack.push_back(act->RawNext());
    }
    size_t keep = 0;
    for (size_t i = 0; i < a.activities.size(); ++i)
    {
        if (a.activities[i]->mark)
            a.activities[keep++] = a.activities[i];
        else
            delete a.activities[i];
    }
    a.activities.resize(keep);
}

// Cosmetic only (SoundEvents): no random draw, no state the simulation reads. Capped; the vector is reserved
// on first use so a tick never reallocates it.
void SimWorld::EmitSound(int kind, int weapon, WPos pos)
{
    enum { kMaxSoundEvents = 256 };
    if (soundEvents_.capacity() < size_t(kMaxSoundEvents))
        soundEvents_.reserve(size_t(kMaxSoundEvents));
    if (soundEvents_.size() >= size_t(kMaxSoundEvents))
        return;
    SoundEvent e;
    e.kind = kind;
    e.weapon = weapon;
    e.pos = pos;
    e.effectMask = 0xFFFFFFFFu;
    soundEvents_.push_back(e);
}

// World.Tick
void SimWorld::Tick()
{
    impactPreExplosions_ = ImpactExplosionCount(impactEnd_); // gaps-sim: the explosions the orders applied just before this tick made (trace "I")
    soundEvents_.clear();
    impactFx_.clear(); // package B
    for (size_t i = 0; i < actors_.size(); ++i) // the state at the start of this tick = what an order issued now sees
        actors_[i].inWorldHist = uint8_t((actors_[i].inWorldHist << 1) | (actors_[i].inWorld ? 1 : 0));
    ApplyBotOrders(worldTick_, 0x7FFFFFFFL); // the bot's orders not run by OrderFile::Apply (the game)
    if (script_)
        ReserveScriptActors();
    ++worldTick_;

    for (size_t i = 0; i < actors_.size(); ++i)
        if (actors_[i].inWorld)
            ActorTick(actors_[i]);

    // TraitContainer.ApplyToAllTimed iterates a span taken before the trait phase: actors created from
    // here on (the world actor's ActorMap proximity triggers, LuaScript, any trait) tick next tick.
    const size_t tickable = actors_.size();

    // The world actor's ITick traits come before the player actors': ActorMap, ActorSpawnManager
    // (plan P9), then LuaScript (plan P7).
    ActorMapTick();
    SpawnManagerTick();
    SkCrateSpawnerTick(); // CrateSpawner follows the ActorSpawnManager (the world's trait order)
    if (script_)
        script_->Tick();
    ShroudTick();
    // The player actors' ITick traits: Shroud (above) and ClassicProductionQueue (no interplay).
    PlayerTicks();

    // World.ApplyToActorsWithTrait<ITick>: every actor not disposed, also one created but not yet in
    // the world (a Reinforcements actor waiting for its SpawnActorEffect, carried cargo).
    for (size_t i = 0; i < tickable; ++i)
        if (actors_[i].inWorld || !Disposed(actors_[i]))
            TraitTicks(actors_[i]);

    TickEffectPass();

    // Frame end tasks, in the order they were queued (orders, actor phase, trait phase, effects).
    effects_.clear(); // every InstantHit removes itself at the frame end of the tick it was created
    RunFrameTasks();
    pendingUnits_.clear();
    impactEnd_ = impactFx_.size(); // gaps-sim
}

namespace {
struct EffectRef
{
    uint32_t seq;
    int kind; // 0 script, 1 creeps, 2 InstantHit, 3 RevealShroudEffect
    size_t index;
};
struct BySeq
{
    bool operator()(const EffectRef& a, const EffectRef& b) const { return a.seq < b.seq; }
};
} // namespace

// World.Tick's effect pass: World.effects in the order they were added (World.Add), over the script's
// effects, the creeps' (FireProjectilesEffect, Bullet), InstantHits and RevealShroudEffects. Effects added
// during the pass do not tick in it (OpenRA adds them at a frame end), except InstantHits created by an
// impact here (none so far; kept as before: they tick at the end of the pass).
void SimWorld::TickEffectPass()
{
    std::vector<EffectRef> refs;
    if (script_)
        for (size_t i = 0; i < script_->EffectCount(); ++i)
            if (script_->EffectLive(i))
            {
                EffectRef r = { script_->EffectSeq(i), 0, i };
                refs.push_back(r);
            }
    for (size_t i = 0; i < creepEffects_.size(); ++i)
        if (!creepEffects_[i].removed)
        {
            EffectRef r = { creepEffects_[i].seq, 1, i };
            refs.push_back(r);
        }
    const size_t instantHits = effects_.size();
    for (size_t i = 0; i < instantHits; ++i)
        if (!effects_[i].removed)
        {
            EffectRef r = { effects_[i].seq, 2, i };
            refs.push_back(r);
        }
    for (size_t i = 0; i < revealEffects_.size(); ++i)
    {
        EffectRef r = { revealEffects_[i].seq, 3, i };
        refs.push_back(r);
    }
    std::sort(refs.begin(), refs.end(), BySeq());
    std::vector<uint8_t> revealDone(revealEffects_.size(), 0);
    for (size_t k = 0; k < refs.size(); ++k)
    {
        const EffectRef& r = refs[k];
        if (r.kind == 0)
            script_->TickEffect(r.index);
        else if (r.kind == 1)
            TickCreepEffect(r.index);
        else if (r.kind == 2)
        {
            if (!effects_[r.index].removed)
                TickInstantHit(effects_[r.index]);
        }
        else
            revealDone[r.index] = TickRevealEffect(r.index) ? 1 : 0;
    }
    for (size_t i = instantHits; i < effects_.size(); ++i)
        if (!effects_[i].removed)
            TickInstantHit(effects_[i]);
    if (script_)
        script_->CompactEffects();
    size_t keep = 0;
    for (size_t i = 0; i < revealEffects_.size(); ++i)
        if (i >= revealDone.size() || !revealDone[i])
            revealEffects_[keep++] = revealEffects_[i];
    revealEffects_.resize(keep);
}

void SimWorld::QueueFrameTask(int kind, int actor, int arg)
{
    FrameTask t;
    t.kind = kind;
    t.actor = actor;
    t.arg = arg;
    t.cell = CPos::Make(0, 0, 0);
    t.pos = WPos::Make(0, 0, 0);
    t.owner = t.facing = -1;
    t.speed = 0;
    frameTasks_.push_back(t);
}

// World.Tick's frame end: tasks may queue more tasks, which run in the same pass.
void SimWorld::RunFrameTasks()
{
    for (size_t i = 0; i < frameTasks_.size(); ++i)
        RunFrameTask(frameTasks_[i]); // by value: the task may grow frameTasks_
    frameTasks_.clear();
}

void SimWorld::RunFrameTask(FrameTask t)
{
    switch (t.kind)
    {
    case FT_ATTACKING:
        if (actors_[size_t(t.actor)].inWorld)
            InfantryAttacking(actors_[size_t(t.actor)]);
        break;
    case FT_DISPOSE:
        if (actors_[size_t(t.actor)].inWorld)
        {
            ShroudActorKilled(actors_[size_t(t.actor)]); // RevealOnDeath: its frame-end task was queued before Dispose's
            RemoveFromWorld(t.actor);
            QueueDeathSpawns(t.actor); // SpawnActorOnDeath.RemovedFromWorld (units.cpp)
        }
        WormDisposing(actors_[size_t(t.actor)]);
        CaptureDisposing(actors_[size_t(t.actor)]);
        BulkTransportDisposing(actors_[size_t(t.actor)]);
        break;
    case FT_REMOVE:
        if (actors_[size_t(t.actor)].inWorld)
            RemoveFromWorld(t.actor);
        WormDisposing(actors_[size_t(t.actor)]); // INotifyActorDisposing: Sandworm
        CaptureDisposing(actors_[size_t(t.actor)]); // CurrentActivity.OnActorDispose: CaptureActor's CancelCapture
        BulkTransportDisposing(actors_[size_t(t.actor)]); // ... and DeliverBulkOrder's DeliverFinished
        break;
    case FT_CAPTURE:
        CaptureTask(t.actor, t.arg, t.owner, t.facing);
        break;
    case FT_AIRSTRIKE_ADD:
    {
        // SendAirstrike's frame end task: per aircraft w.Add, Fly(target + offset), Fly(finishEdge + offset), RemoveSelf
        const Airstrike s = airstrikes_[size_t(t.arg)];
        for (size_t j = 0; j < s.aircraft.size(); ++j)
        {
            Actor& a = actors_[size_t(s.aircraft[j])];
            AddToWorld(a.index);
            QueueActivity(a, true, Own(a, new FlyActivity(WPos::Add(s.target, s.spawnOffsets[j]), 0, 0, 0)));
            QueueActivity(a, true, Own(a, new FlyActivity(WPos::Add(s.finishEdge, s.spawnOffsets[j]), 0, 0, 0)));
            QueueActivity(a, true, Own(a, new RemoveSelfActivity()));
        }
        break;
    }
    case FT_AIRSTRIKE_CAMERA:
    {
        // OnEnterRange's task: w.CreateActor(CameraActor, LocationInit(CellContaining(target)), OwnerInit(self.Owner))
        Airstrike& s = airstrikes_[size_t(t.arg)];
        const CombatInfo& c = CombatOf(actors_[size_t(s.source)]);
        const int idx = CreateActor(c.asCamera, actors_[size_t(s.source)].ownerIndex, CellContaining(s.target), false, WPos::Make(0, 0, 0), -1);
        AddToWorld(idx);
        airstrikes_[size_t(t.arg)].camera = idx;
        break;
    }
    case FT_NUKE_CAMERA:
    {
        // NukePower.Activate: RevealShroudEffect(target, CameraRange, Visibility, owner, CameraRelationships,
        // delay: FlightDelay - CameraSpawnAdvance, duration: CameraSpawnAdvance + CameraRemoveDelay)
        const CombatInfo& c = CombatOf(actors_[size_t(t.actor)]);
        RevealEffect e;
        e.pos = t.pos;
        e.owner = t.arg;
        e.radius = c.nukeCameraRange;
        e.relationships = c.nukeCameraRelationships;
        e.duration = c.nukeCameraSpawnAdvance + c.nukeCameraRemoveDelay;
        e.ticks = -(c.nukeFlightDelay - c.nukeCameraSpawnAdvance);
        e.addedTo = 0;
        e.seq = ++effectSeq_;
        revealEffects_.push_back(e);
        break;
    }
    case FT_CHANGE_OWNER:
        ChangeOwnerSync(t.actor, t.arg);
        break;
    case FT_PLAYER_ACTOR_OWNER:
        PlayerActorOwnerSync(t.actor, t.arg);
        break;
    case FT_CAPTURED_RESET:
        actors_[size_t(t.actor)].beingCaptured = false;
        break;
    case FT_BUILD_UNIT:
        BuildUnitTask(t.actor, t.owner, t.arg); // production.cpp
        break;
    case FT_PRODUCE:
        ProduceTask(t.arg);
        break;
    case FT_CRATE_CASH:
        players_[size_t(t.actor)].cash += t.arg; // PlayerResources.ChangeCash (GiveCash)
        break;
    case FT_CRATE_LEVEL:
    {
        Actor& r = actors_[size_t(t.actor)];
        if (!r.isDead && r.eco >= 0)
        {
            // GainsExperience.GiveLevels: up to MaxLevel, as the experience the level needs
            const UnitInfo& u = UnitOf(r);
            const int maxLevel = int(u.required.size());
            const int newLevel = r.level + t.arg < maxLevel ? r.level + t.arg : maxLevel;
            if (maxLevel > 0 && newLevel > 0)
                GiveExperience(r, u.required[size_t(newLevel - 1)] - r.experience);
        }
        break;
    }
    case FT_CRATE_UNITS:
        CrateGiveUnits(t.actor, t.arg);
        break;
    case FT_TRANSFORM:
        TransformTask(t.actor);
        break;
    case FT_MAKE_DONE:
        actors_[size_t(t.actor)].mobilePaused = false; // RevokeCondition (Mobile resumes: no ActorMap change)
        MobilePauseChanged(actors_[size_t(t.actor)]);
        actors_[size_t(t.actor)].buildIncomplete = false;
        break;
    case FT_SPAWN_SOLD:
        SpawnSoldTask(t.arg, t.owner, t.cell); // capture.cpp
        break;
    case FT_SELL_REVERSED:
        SellReversed(actors_[size_t(t.actor)]); // capture.cpp
        break;
    case FT_CARGO_INIT:
    {
        // Cargo.Created's task: initialised; per passenger Passenger.Transport, INotifyEnteredCargo
        // (Passenger: an idle passenger queues Mobile.ReturnToCell), INotifyPassengerEntered (no listener).
        Actor& tr = actors_[size_t(t.actor)];
        tr.cargoInitialised = true;
        for (size_t i = 0; i < tr.passengers.size(); ++i)
        {
            Actor& p = actors_[size_t(tr.passengers[i])];
            p.transport = t.actor;
            if (p.current == NULL && p.mobileType >= 0)
                QueueActivity(p, true, Own(p, new ReturnToCellActivity(0, false)));
        }
        break;
    }
    case FT_UNLOADED:
    {
        Actor& p = actors_[size_t(t.actor)];
        if (Disposed(p))
            break;
        SetPosition(p, t.cell, t.arg); // IPositionable.SetPosition(actor, cell, subCell)
        SetCenterPosition(p, t.pos);
        if (p.current) // Passenger.OnBeforeAddedToWorld: CancelActivity
            p.current->Cancel(*this, p);
        p.current = Activity::SkipDoneActivities(p.current); // Actor.CurrentActivity
        AddToWorld(t.actor);
        break;
    }
    case FT_PROJECTILE:
    {
        const PendingProjectile p = pendingProjectiles_[size_t(t.arg)];
        if (weapons_[size_t(p.weapon)].projectile == 3)
        {
            // A Missile (DebrisMissile): no GuidedTarget; the dead actor's inaccuracy / firepower modifiers
            const Actor& v = actors_[size_t(p.firedBy)];
            creepEffects_.push_back(MakeMissile(p.weapon, p.firedBy, p.source, p.target, SimTarget::Invalid(), p.facing,
                                                &UnitModifiers(v, MOD_INACCURACY)));
            creepEffects_.back().damageModifiers = UnitModifiers(v, MOD_FIREPOWER);
            creepEffects_.back().seq = ++effectSeq_;
        }
        else if (weapons_[size_t(p.weapon)].projectile != 0)
        {
            // Create + World.Add; FireProjectilesOnDeath's args carry the dead actor's (rank) inaccuracy / firepower modifiers
            const Actor& v = actors_[size_t(p.firedBy)];
            creepEffects_.push_back(MakeBullet(p.weapon, p.firedBy, p.source, p.target, &UnitModifiers(v, MOD_INACCURACY)));
            creepEffects_.back().damageModifiers = UnitModifiers(v, MOD_FIREPOWER);
            creepEffects_.back().seq = ++effectSeq_;
        }
        break;
    }
    case FT_ADD_EFFECT:
        creepEffects_.push_back(pendingEffects_[size_t(t.arg)]); // World.Add
        creepEffects_.back().seq = ++effectSeq_;
        break;
    case FT_BLOOM_REMOVE:
    {
        // Actor.Dispose's frame end task: World.Remove -> SpawnActorOnDeath.RemovedFromWorld queues
        // CreateActor(LocationInit, CenterPositionInit, owner: the victim).
        Actor& a = actors_[size_t(t.actor)];
        if (!a.inWorld)
            break;
        RemoveFromWorld(t.actor);
        if (t.arg != 0)
        {
            FrameTask s = t;
            s.kind = FT_SPAWN;
            s.arg = CreepOf(a).bloomSpawn;
            s.cell = a.cell;
            s.pos = a.pos;
            frameTasks_.push_back(s);
        }
        break;
    }
    case FT_SPAWN_CREEP:
    {
        // ActorSpawnManager.SpawnActor's task: w.CreateActor(Actors.Random(SharedRandom), Owner, LocationInit)
        const SpawnManager& m = spawnManager_;
        const int tmpl = m.actors[size_t(m.actors.size() > 1 ? sharedRandom_.Next(int(m.actors.size())) : 0)];
        const int idx = CreateActor(tmpl, m.owner, actors_[size_t(t.actor)].cell, false, WPos::Make(0, 0, 0), -1, true);
        AddToWorld(idx);
        break;
    }
    case FT_CRATE_SPAWN:
    {
        // CrateSpawner's AddFrameEndTask: w.CreateActor(crate, Owner = the world's owner, LocationInit)
        const CPos cell = CPos::Make(t.arg / 65536, t.arg % 65536, 0);
        const int idx = CreateActor(t.actor, sk_.worldOwner, cell, false, WPos::Make(0, 0, 0), -1, true);
        AddToWorld(idx);
        break;
    }
    case FT_SWALLOW:
    {
        // SwallowActor.AttackTargets' task: Dispose (no Kill), then HarvesterInsurance.TryActivate.
        Actor& v = actors_[size_t(t.actor)];
        DisposeActor(v);
        if (v.eco >= 0 && EcoOf(v).harvester && insurance_[size_t(v.ownerIndex)])
            QueueFrameTask(FT_INSURANCE, t.actor, v.ownerIndex);
        break;
    }
    case FT_DISPOSE_ACTOR:
        DisposeActor(actors_[size_t(t.actor)]); // a frame end task calling Actor.Dispose
        break;
    case FT_INSURANCE:
    {
        // HarvesterInsurance.TryActivate: no harvester left (ActorsHavingTrait: not disposed), the
        // first refinery with FreeActorWithDelivery delivers one.
        for (size_t i = 0; i < actors_.size(); ++i)
            if (!Disposed(actors_[i]) && actors_[i].ownerIndex == t.arg && actors_[i].eco >= 0 &&
                EcoOf(actors_[i]).harvester && (actors_[i].inWorld || actors_[i].carrier >= 0))
                return;
        for (size_t i = 0; i < actors_.size(); ++i)
            if (!Disposed(actors_[i]) && actors_[i].inWorld && actors_[i].ownerIndex == t.arg && actors_[i].eco >= 0 &&
                EcoOf(actors_[i]).refinery && EcoOf(actors_[i]).freeActor)
            {
                DoDelivery(int(i));
                break;
            }
        break;
    }
    case FT_REVEAL:
    {
        // RevealOnFire's World.Add(new RevealShroudEffect(CenterPosition, Radius, Visibility, target player, ...))
        const Reveal& v = reveal_[size_t(t.actor)];
        RevealEffect e;
        e.pos = t.pos;
        e.owner = t.arg;
        e.radius = v.fireRadius;
        e.relationships = v.fireRelationships;
        e.duration = v.fireDuration;
        e.ticks = 0;
        e.addedTo = 0;
        e.seq = ++effectSeq_;
        revealEffects_.push_back(e);
        break;
    }
    case FT_PLACE_BUILDING:
        DoPlaceBuilding(t.actor, t.arg, t.cell);
        break;
    case FT_ADD_ACTOR:
        AddToWorld(t.actor);
        break;
    case FT_FROZEN_REFRESH:
        ShroudRefreshFrozen(actors_[size_t(t.actor)]);
        break;
    case FT_SCRIPT:
        if (script_)
            script_->RunTask(t.arg);
        break;
    case FT_RELEASE_CARGO:
    {
        // DeliverUnit.ReleaseUnit's frame end task
        Actor& carrier = actors_[size_t(t.actor)];
        if (carrier.isDead || !carrier.carrying || carrier.cargo < 0)
            break;
        const int cargo = carrier.cargo;
        AddToWorld(cargo);
        Actor& c = actors_[size_t(t.actor)];
        // Carryall.DetachCarryable (UnreserveCarryable), then Carryable.UnReserve and Detached
        UnreserveCarryable(c);
        CarryableReleased(actors_[size_t(cargo)]);
        actors_[size_t(cargo)].carrier = -1;
        break;
    }
    case FT_ATTACH_UNIT:
    {
        // PickupUnit.AttachUnit: the cargo died or was already taken during this tick
        const Actor& cargo = actors_[size_t(t.arg)];
        if (cargo.isDead || !cargo.inWorld || actors_[size_t(t.actor)].cargo != t.arg)
        {
            LogLine("simworld: AttachUnit's cargo gone at the frame end (not ported): tick %d carrier %d cargo %d dead %d inWorld %d carrier.cargo %d arg %d attached %d", worldTick_, int(actors_[size_t(t.actor)].id), int(cargo.id), int(cargo.isDead), int(cargo.inWorld), actors_[size_t(t.actor)].cargo, t.arg, int(cargo.carryAttached));
            SimAbort();
        }
        AttachUnitTask(t.actor, t.arg);
        break;
    }
    case FT_KILL_SELF:
    {
        // KillsSelf.Kill: Actor.Kill (Health) -> INotifyKilled (SpawnActorOnDeath draws Next(100))
        // -> Dispose; SpawnActorOnDeath creates its actor once RemovedFromWorld has run.
        Actor& a = actors_[size_t(t.actor)];
        const EcoInfo& e = EcoOf(a);
        if (t.arg == 0)
        {
            if (a.isDead || !a.inWorld)
                break;
            // Kill / Dispose: World.Remove runs in a further frame end task, queued behind the ones already pending
            FrameTask d = t;
            d.arg = 1 + (e.spawnOnDeath && sharedRandom_.Next(100) <= e.spawnProbability ? 1 : 0);
            a.isDead = true;
            frameTasks_.push_back(d);
            break;
        }
        if (!a.inWorld)
            break;
        const bool spawn = t.arg == 2;
        if (!e.ksRemoveInstead && CombatOf(a).maxHp >= 0)
            ShroudActorKilled(a);
        RemoveFromWorld(t.actor);
        if (spawn)
        {
            FrameTask s = t;
            s.kind = FT_SPAWN;
            s.arg = e.spawnTemplate;
            s.cell = a.cell;
            s.pos = a.pos;
            frameTasks_.push_back(s);
        }
        break;
    }
    case FT_HUSK:
    {
        // SpawnActorOnDeath's World.CreateActor (LocationInit, CenterPositionInit, FacingInit, owner). Crate and
        // Immobile (frigate.debris' crates and debris) ignore CenterPositionInit: they sit at their cell's centre.
        const EcoInfo& te = ecoInfo_[size_t(templateEcoBase_ + t.arg)];
        const bool centerInit = te.locomotor >= 0 || te.aircraft || unitInfo_[size_t(templateEcoBase_ + t.arg)].husk;
        const int idx = CreateActor(t.arg, t.owner, t.cell, true, centerInit ? t.pos : CenterOfCell(t.cell), t.facing);
        // DragAndCrush's constructor queues a Drag to the cell's centre first (HuskSpeedInit > 0)
        Actor& h = actors_[size_t(idx)];
        const WPos final = CenterOfCell(t.cell);
        const int distance = WPos::Diff(final, h.pos).Length();
        if (UnitOf(h).husk && t.speed > 0 && distance > 0 && h.current != NULL)
        {
            Activity* crush = h.current;
            h.current = Own(h, new DragActivity(h.pos, final, distance / t.speed));
            h.current->Queue(crush);
        }
        AddToWorld(idx);
        break;
    }
    case FT_DEMOLISH:
        DemolishTask(t.actor, t.arg);
        break;
    case FT_BULK_DELIVER:
        BulkDeliverTask(t.actor, t.owner, t.arg);
        break;
    case FT_BULK_UNLOAD:
        BulkUnloadTask(t.actor, t.speed, t.owner, t.arg, t.facing);
        break;
    case FT_SPAWN:
    {
        const int owner = actors_[size_t(t.actor)].ownerIndex;
        const int idx = CreateActor(t.arg, owner, t.cell, true, t.pos, -1);
        AddToWorld(idx);
        break;
    }
    }
}

void SimWorld::WriteTrace(FILE* f, int tick) const
{
    fprintf(f, "T %d - %lu\n", tick, (unsigned long)sharedRandom_.TotalCount);
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (!a.inWorld || (a.eco >= 0 && EcoOf(a).noSpace))
            continue;
        std::string chain;

        for (const Activity* act = a.current; act != NULL; act = act->NextActivity())
        {
            if (!chain.empty())
                chain += '>';
            chain += act->Name();
        }
        fprintf(f, "A %lu %s %s %ld %ld %ld %d %s %d\n", (unsigned long)a.id, a.type.c_str(), a.owner.c_str(),
                (long)a.pos.x, (long)a.pos.y, (long)a.pos.z, a.facing, chain.c_str(), a.hp);
    }
    WriteTurretTrace(f);
    WriteShroudTrace(f);
    WriteEconomyTrace(f);
    WriteUnitsTrace(f);
    if (script_)
        script_->WriteTrace(f);
    if (skActive_)
        WriteSkirmishTrace(f);
}

} // namespace openra_port
