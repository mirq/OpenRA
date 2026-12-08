// engine/missile.cpp -- Atreides 06: the Missile projectile (the rocket turret's and the missile tank's weapons).
// Ported from OpenRA.Mods.Common/Projectiles/Missile.cs (each function names its C# member) for what PackBuilder
// D2kCombat exports (CMB7): no TerrainHeightAware (the incline lookahead and its manoeuvres never run: their heights
// are 0), no AirburstAltitude, no BoundToTerrainType, no JamsMissiles in the world, one Image / TrailImage sequence
// (Exts.Random of one draws nothing), no range modifiers. Trails, contrails and the render facing are not simulated.
#include "simworld.h"

#include "log.h"
#include "moveact.h"

namespace openra_port {

namespace {

enum { FREEFALL = 0, HOMING = 1, HITTING = 2 };

int ClampI(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; } // Exts.Clamp

// Missile.LoopRadius
int LoopRadius(int speed, int rot) { return speed * 6400 / (157 * rot); }

// Util.TickFacing(int, int, int)
int TickFacingI(int facing, int desired, int rot)
{
    const int leftTurn = (facing - desired) & 0xFF;
    if (leftTurn < rot)
        return desired & 0xFF;
    const int rightTurn = (desired - facing) & 0xFF;
    if (rightTurn < rot)
        return desired & 0xFF;
    if (rightTurn < leftTurn)
        return (facing + rot) & 0xFF;
    return (facing - rot) & 0xFF;
}

// Util.NormalizeFacing
int NormalizeFacing(int f)
{
    if (f >= 0)
        return f & 0xFF;
    const int negative = -f & 0xFF;
    return negative == 0 ? 0 : 256 - negative;
}

// (sbyte)x != 0 for the long HorizontalLengthSquared (its low byte)
bool LowByteNonZero(int64_t v) { return (v & 0xFF) != 0; }

int8_t SByte(int v) { return int8_t(uint8_t(v & 0xFF)); }

// new WVec(0, -len, 0).Rotate(new WRot(FromFacing(vFacing), 0, 0)).Rotate(new WRot(0, 0, FromFacing(hFacing)))
WVec Direction(int len, int vFacing, int hFacing)
{
    const WAngle zero = WAngle::Make(0);
    const WVec v = RotateEuler(WVec::Make(0, -len, 0), WAngle::FromFacing(vFacing), zero, zero);
    return RotateEuler(v, zero, zero, WAngle::FromFacing(hFacing));
}

} // namespace

// Missile.ChangeSpeed(sign): speed within 0..Speed by Acceleration, then the vertical loop radius
void SimWorld::MissileChangeSpeed(CreepEffect& m, int sign)
{
    const Weapon& w = weapons_[size_t(m.weapon)];
    m.speed = ClampI(m.speed + sign * w.mAcceleration, 0, w.mSpeed);
    m.loopRadius = LoopRadius(m.speed, WAngle::Make(w.mVRot).Facing());
}

// Target.Positions.ClosestToIgnoringPath(from): the target's positions (an actor's targetable positions, a frozen
// actor's, else its centre); the first of the smallest squared distance.
WPos SimWorld::ClosestTargetPosition(const SimTarget& t, WPos from) const
{
    const std::vector<WPos>* ps = TargetPositions(t);
    if (!ps || ps->empty())
        return TargetCenter(t);
    WPos best = (*ps)[0];
    for (size_t i = 1; i < ps->size(); ++i)
        if (WPos::Diff((*ps)[i], from).LengthSquared() < WPos::Diff(best, from).LengthSquared())
            best = (*ps)[i];
    return best;
}

// Missile's constructor (and DetermineLaunchSpeedAndAngle without TerrainHeightAware)
SimWorld::CreepEffect SimWorld::MakeMissile(int weapon, int firedBy, WPos source, WPos passiveTarget, const SimTarget& guided,
                                            int facing, const std::vector<int>* inaccuracyModifiers)
{
    const Weapon& w = weapons_[size_t(weapon)];
    CreepEffect m;
    m.kind = 2;
    m.removed = false;
    m.firedBy = firedBy;
    m.weapon = weapon;
    m.source = m.pos = m.lastPos = source;
    m.guided = guided;
    m.hFacing = facing;
    m.targetPosition = passiveTarget;
    m.target = passiveTarget;
    m.rangeLimit = w.mRangeLimit != 0 ? w.mRangeLimit : w.range; // RangeModifiers: none
    m.state = FREEFALL;
    m.targetPassedBy = m.allowPassBy = false;
    m.offset = m.tarVel = m.predVel = WVec::Make(0, 0, 0);
    m.distanceCovered = 0;
    m.ticks = 0;
    m.length = 0;
    m.angle = 0;
    m.remainingBounces = 0;
    m.delay = m.delayInfo = 0;

    m.lockOn = sharedRandom_.Next(100) <= w.mLockOnProbability;

    const int inaccuracy = m.lockOn && w.mLockOnInaccuracy > -1 ? w.mLockOnInaccuracy : w.inaccuracy;
    if (inaccuracy > 0)
    {
        // Util.GetProjectileInaccuracy
        const int inacc = inaccuracyModifiers && !inaccuracyModifiers->empty()
            ? ApplyPercentageModifiers(inaccuracy, &(*inaccuracyModifiers)[0], int(inaccuracyModifiers->size()))
            : inaccuracy;
        const int length = WPos::Diff(passiveTarget, source).Length();
        int maxOffset = inacc;
        if (w.inaccuracyType == 0)
            maxOffset = inacc * length / w.range;
        else if (w.inaccuracyType == 1)
            maxOffset = inacc * length / 1024;
        // WVec.FromPDF(SharedRandom, 2) * maxInaccuracyOffset / 1024
        const int x0 = sharedRandom_.Next(-1024, 1024);
        const int x1 = sharedRandom_.Next(-1024, 1024);
        const int y0 = sharedRandom_.Next(-1024, 1024);
        const int y1 = sharedRandom_.Next(-1024, 1024);
        const int px = (x0 + x1) / 2, py = (y0 + y1) / 2;
        m.offset = WVec::Make(px * maxOffset / 1024, py * maxOffset / 1024, 0);
    }

    // DetermineLaunchSpeedAndAngle (lastHt == 0: the missile faces its target)
    const int maxLaunchSpeed = w.mMaxLaunchSpeed > -1 ? w.mMaxLaunchSpeed : w.mSpeed;
    m.speed = maxLaunchSpeed;
    m.loopRadius = LoopRadius(m.speed, WAngle::Make(w.mVRot).Facing());
    const WVec tarDistVec = WPos::Diff(WPos::Add(m.targetPosition, m.offset), m.pos);
    const int relTarHorDist = tarDistVec.HorizontalLength();
    int vFacing = SByte(WVec::Make(-tarDistVec.z, -relTarHorDist, 0).Yaw().Facing());
    if (vFacing == -1)
        vFacing = 0; // usually a numerical error (C#)
    vFacing = ClampI(vFacing, SByte(w.mMinLaunchAngle >> 2), SByte(w.mMaxLaunchAngle >> 2));
    m.vFacing = vFacing;

    m.velocity = Direction(m.speed, m.vFacing, m.hFacing);
    return m;
}

// Missile.HomingInnerTick without TerrainHeightAware (predClfDist, lastHt, lastHtChg are 0)
int SimWorld::MissileHomingInner(CreepEffect& m, int relTarHorDist, int relTarHgt, int diffClfMslHgt)
{
    const Weapon& w = weapons_[size_t(m.weapon)];
    const int vRot = WAngle::Make(w.mVRot).Facing();
    const int lastHt = 0;
    int desiredVFacing;
    if (relTarHorDist <= 3 * m.loopRadius || m.state == HITTING)
    {
        // No longer travel at cruise altitude
        m.state = HITTING;

        if (lastHt >= m.targetPosition.z)
            m.allowPassBy = true;

        if (!m.allowPassBy && (lastHt < m.targetPosition.z || m.targetPassedBy))
        {
            // Aim for the target
            const WVec vDist = WVec::Make(-relTarHgt, -relTarHorDist, 0);
            desiredVFacing = LowByteNonZero(vDist.HorizontalLengthSquared()) ? vDist.Yaw().Facing() : m.vFacing;
            if (desiredVFacing == -1)
                desiredVFacing = 0;

            if (m.targetPassedBy)
                desiredVFacing = ClampI(desiredVFacing, -vRot, vRot);
            else
            {
                // lastHt == 0: before the target is passed by, the speed changes
                const int tarHgt = ClampI(m.loopRadius * WAngle::FromFacing(m.vFacing).Cos() / 1024 - (relTarHgt < 0 ? -relTarHgt : relTarHgt),
                                          0, m.loopRadius);
                const int tarDist = int(ISqrt64(uint64_t(uint32_t(m.loopRadius * m.loopRadius - tarHgt * tarHgt))));
                const int missDist = m.loopRadius * WAngle::FromFacing(m.vFacing).Sin() / 1024;
                const int sign = relTarHgt > 0 ? 1 : relTarHgt < 0 ? -1 : 0;
                if (relTarHorDist <= tarDist - sign * missDist)
                    MissileChangeSpeed(m, -1);
                else
                    MissileChangeSpeed(m, 1);
            }
        }
        else // allowPassBy (lastHt == 0: the cliff case never applies)
        {
            m.allowPassBy = true;
            if (!m.targetPassedBy)
            {
                if (relTarHorDist > 2 * m.loopRadius)
                {
                    // Target's distance from the cliff (lastHtChg 0) is above 2 * loopRadius
                    return 0;
                }
                // Aim for the target (no TerrainHeightAware cliff avoidance)
                const WVec vDist = WVec::Make(-relTarHgt, -relTarHorDist, 0);
                desiredVFacing = LowByteNonZero(vDist.HorizontalLengthSquared()) ? vDist.Yaw().Facing() : m.vFacing;
                if (desiredVFacing < 0 && vRot < SByte(m.vFacing))
                    desiredVFacing = 0;
            }
            else
            {
                const WVec vDist = WVec::Make(-relTarHgt, relTarHorDist, 0);
                desiredVFacing = LowByteNonZero(vDist.HorizontalLengthSquared()) ? vDist.Yaw().Facing() : m.vFacing;
                if (desiredVFacing < 0 && vRot < SByte(m.vFacing))
                    desiredVFacing = 0;
            }
        }
    }
    else
    {
        // Aim to attain cruise altitude as soon as possible, |vertical facing| bound by the vertical rate of turn
        const WVec vDist = WVec::Make(-diffClfMslHgt - w.mCruiseAltitude, -m.speed, 0);
        desiredVFacing = LowByteNonZero(vDist.HorizontalLengthSquared()) ? vDist.Yaw().Facing() : m.vFacing;

        // If the missile is launched above CruiseAltitude, it has to descend instead of climbing
        if (-diffClfMslHgt > w.mCruiseAltitude)
            desiredVFacing = -desiredVFacing;

        desiredVFacing = ClampI(desiredVFacing, -vRot, vRot);
        MissileChangeSpeed(m, 1);
    }
    return desiredVFacing;
}

// Missile.Tick (+ FreefallTick, HomingTick, Explode's condition); true: explode at *impact.
bool SimWorld::TickMissile(CreepEffect& m, WPos* impact)
{
    const Weapon& w = weapons_[size_t(m.weapon)];
    m.ticks++;

    // Switch from freefall mode to homing mode
    if (m.ticks == w.mHomingDelay + 1)
    {
        m.state = HOMING;
        m.speed = m.velocity.Length();
        m.loopRadius = LoopRadius(m.speed, WAngle::Make(w.mVRot).Facing());
    }

    // Switch from homing mode to freefall mode
    if (m.rangeLimit >= 0 && m.distanceCovered > m.rangeLimit)
    {
        m.state = FREEFALL;
        m.velocity = Direction(m.speed, m.vFacing, m.hFacing);
    }

    // Check if target position should be updated (actor visible & locked on)
    const bool guidedValid = TargetValidFor(m.guided, m.firedBy);
    WPos newTarPos = m.targetPosition;
    if (guidedValid && m.lockOn)
        newTarPos = ClosestTargetPosition(m.guided, m.source); // + AirburstAltitude (0)

    // Compute target's predicted velocity vector (assuming uniform circular motion)
    const WAngle yaw1 = m.tarVel.HorizontalLengthSquared() != 0 ? m.tarVel.Yaw() : WAngle::FromFacing(m.hFacing);
    m.tarVel = WPos::Diff(newTarPos, m.targetPosition);
    const WAngle yaw2 = m.tarVel.HorizontalLengthSquared() != 0 ? m.tarVel.Yaw() : WAngle::FromFacing(m.hFacing);
    m.predVel = RotateYaw(m.tarVel, yaw2 - yaw1);
    m.targetPosition = newTarPos;

    // Compute current distance from target position
    const WVec tarDistVec = WPos::Diff(WPos::Add(m.targetPosition, m.offset), m.pos);
    const int relTarDist = tarDistVec.Length();
    const int relTarHorDist = tarDistVec.HorizontalLength();

    WVec move;
    if (m.state == FREEFALL)
    {
        // FreefallTick
        const WVec gravity = WVec::Make(0, 0, -w.mGravity);
        move = WVec::Make(m.velocity.x + gravity.x / 2, m.velocity.y + gravity.y / 2, m.velocity.z + gravity.z / 2);
        m.velocity = WVec::Make(m.velocity.x + gravity.x, m.velocity.y + gravity.y, m.velocity.z + gravity.z);
        const int velRatio = w.mSpeed * 1024 / m.velocity.Length();
        if (velRatio < 1024)
            m.velocity = WVec::Make(m.velocity.x * velRatio / 1024, m.velocity.y * velRatio / 1024, m.velocity.z * velRatio / 1024);
    }
    else
    {
        // HomingTick (no incline lookahead: predClfHgt 0)
        const int diffClfMslHgt = 0 - m.pos.z;
        const int relTarHgt = tarDistVec.z;
        const WVec velVec = WVec::Make(tarDistVec.x + m.predVel.x, tarDistVec.y + m.predVel.y, tarDistVec.z + m.predVel.z);
        int desiredHFacing = velVec.HorizontalLengthSquared() != 0 ? velVec.Yaw().Facing() : m.hFacing;

        const int delta = NormalizeFacing(m.hFacing - desiredHFacing);
        if (m.allowPassBy && delta > 64 && delta < 192)
        {
            desiredHFacing = (desiredHFacing + 128) & 0xFF;
            m.targetPassedBy = true;
        }
        else
            m.targetPassedBy = false;

        const int desiredVFacing = MissileHomingInner(m, relTarHorDist, relTarHgt, diffClfMslHgt);

        // The target has been passed by
        if (tarDistVec.HorizontalLength() < m.speed * WAngle::FromFacing(m.vFacing).Cos() / 1024)
            m.targetPassedBy = true;

        // No JamsMissiles (PackBuilder)
        if (!guidedValid)
            desiredHFacing = m.hFacing;

        m.hFacing = TickFacingI(m.hFacing, desiredHFacing, WAngle::Make(w.mHRot).Facing());
        m.vFacing = TickFacingI(m.vFacing, desiredVFacing, WAngle::Make(w.mVRot).Facing());

        // The projectile's guided displacement
        const WVec d = Direction(1024 * m.speed, m.vFacing, m.hFacing);
        move = WVec::Make(d.x / 1024, d.y / 1024, d.z / 1024);
    }

    // Move the missile
    m.lastPos = m.pos;
    if (w.mAllowSnapping && m.state != FREEFALL && relTarDist < move.Length())
        m.pos = WPos::Add(m.targetPosition, m.offset);
    else
        m.pos = WPos::Add(m.pos, move);

    // Check for walls or other blocking obstacles
    bool shouldExplode = false;
    WPos blocked;
    if (w.blockable && AnyBlockingActorsBetween(actors_[size_t(m.firedBy)].ownerIndex, m.lastPos, m.pos, w.width, &blocked))
    {
        m.pos = blocked;
        shouldExplode = true;
    }

    m.distanceCovered += m.speed;
    const CPos cell = CellContaining(m.pos);
    const int height = m.pos.z; // DistanceAboveTerrain on a flat map
    shouldExplode = shouldExplode || height < 0 // Hit the ground
        || relTarDist < w.mCloseEnough // Within range
        || (w.mExplodeWhenEmpty && m.rangeLimit >= 0 && m.distanceCovered > m.rangeLimit) // Ran out of fuel
        || !CanStayInCell(cell); // Map.Contains
    *impact = m.pos;
    return shouldExplode;
}

} // namespace openra_port
