// engine/turret.cpp -- Atreides 04: turrets. Ported from (each function names its C# member):
//   OpenRA.Mods.Common/Traits/Turreted.cs
//   OpenRA.Mods.Common/Traits/Attack/AttackFollow.cs (+ its nested AttackActivity), AttackTurreted.cs
//   OpenRA.Mods.Common/Traits/Attack/AttackBase.cs (AttackTarget, GetAttackActivity, DoAttack / CanAttack)
//   OpenRA.Mods.Common/Traits/BlocksProjectiles.cs + WorldExtensions.FindActorsOnLine (walls stop Bullets)
// Single-player rules only: no owner changes, no stance orders, no Rearmable, no conditions on the
// turret or the attack (PackBuilder D2kCombat refuses them).
#include "simworld.h"

#include "log.h"
#include "movestep.h"
#include "sim.h"

namespace openra_port {

namespace {

bool SameTarget(const SimTarget& a, const SimTarget& b)
{
    if (a.type != b.type)
        return false;
    if (a.type == SimTarget::TERRAIN)
        return a.pos.x == b.pos.x && a.pos.y == b.pos.y && a.pos.z == b.pos.z;
    return a.actor == b.actor && a.viewer == b.viewer;
}

// WorldExtensions.MinimumPointLineProjection
WPos MinimumPointLineProjection(WPos lineStart, WPos lineEnd, WPos point)
{
    const int64_t squaredLength = WPos::Diff(lineEnd, lineStart).HorizontalLengthSquared();
    if (squaredLength == 0)
        return lineEnd;
    const int64_t xDiff = int64_t(point.x - lineEnd.x) * (lineStart.x - lineEnd.x);
    const int64_t yDiff = int64_t(point.y - lineEnd.y) * (lineStart.y - lineEnd.y);
    const int64_t t = xDiff + yDiff;
    if (t < 0)
        return lineEnd;
    if (t > squaredLength)
        return lineStart;
    return WPos::Lerp(lineEnd, lineStart, t, squaredLength);
}

} // namespace

// Armament's constructor (Burst = Weapon.Burst), Turreted's (LocalOrientation = TurretFacingInit or
// InitialFacing: the pack's tick-0 value), AttackFollow's (no targets).
void SimWorld::InitArms(Actor& a)
{
    const CombatInfo& c = CombatOf(a);
    SimActor::ArmState s = { 0, 0, 0, 0, 0, std::vector<SimActor::DelayedFire>() };
    a.arms.assign(c.arms.size(), s);
    for (size_t k = 0; k < a.arms.size(); ++k)
        a.arms[k].burst = ArmWeapon(a, int(k)).burst;
    a.turretLocal = c.hasTurret ? c.turretInitLocal : -1;
    a.turretDesired = WVec::Make(0, 0, 0);
    a.realignTick = 0;
    a.realignDesired = false;
    a.requestedTarget = a.opportunityTarget = SimTarget::Invalid();
    a.requestedForce = a.opportunityForce = a.opportunityPersistent = false;
    a.requestedPreset = NULL;
}

// ------------------------------------------------------------------ Turreted

// Turreted.DesiredLocalFacing (the body never pitches or rolls)
int SimWorld::DesiredLocalFacing(const Actor& a) const
{
    const WVec& d = a.turretDesired;
    if (d.x == 0 && d.y == 0 && d.z == 0)
        return a.turretLocal; // a target on top of us
    if (a.facing < 0)
        return d.Yaw().angle;
    return (d.Yaw() - WAngle::Make(a.facing)).angle;
}

// Turreted.MoveTurret
void SimWorld::MoveTurret(Actor& a)
{
    const CombatInfo& c = CombatOf(a);
    const int desired = a.realignDesired ? c.turretInitialFacing : DesiredLocalFacing(a);
    if (desired == a.turretLocal)
        return;
    a.turretLocal = TickFacing(WAngle::Make(a.turretLocal), WAngle::Make(desired), WAngle::Make(c.turretTurnSpeed)).angle;
    if (desired == a.turretLocal)
    {
        a.realignDesired = false;
        a.turretDesired = WVec::Make(0, 0, 0);
    }
}

// Turreted.HasAchievedDesiredFacing
bool SimWorld::TurretReady(const Actor& a) const
{
    const int desired = a.realignDesired ? CombatOf(a).turretInitialFacing : DesiredLocalFacing(a);
    return desired == a.turretLocal;
}

// Turreted.Tick
void SimWorld::TurretTick(Actor& a)
{
    const CombatInfo& c = CombatOf(a);
    if (!c.attackFollow)
    {
        // No AttackTurreted (siege_tank's AttackFrontal): nothing ever sets a desired direction.
        a.realignTick = 0;
        MoveTurret(a);
        return;
    }
    // Only realign while not attacking anything
    if (a.isAiming)
    {
        a.realignTick = 0;
        return;
    }
    if (a.realignTick < c.realignDelay)
        a.realignTick++;
    else if (c.realignDelay > -1)
    {
        a.realignDesired = true;
        a.turretDesired = WVec::Make(0, 0, 0);
    }
    MoveTurret(a);
}

// AttackBase.IsTraitPaused: PauseOnCondition "build-incomplete" (WithMakeAnimation) and / or "disabled"
// (^DisableOnLowPowerOrPowerDown: GrantConditionOnPowerState Low|Critical, or the PowerDown order's "powerdown"). The
// condition follows PowerManager.UpdatePowerState at once (INotifyPowerLevelChanged), so it equals the
// current power state.
bool SimWorld::AttackPaused(const Actor& a) const
{
    const CombatInfo& c = CombatOf(a);
    return (c.pausedByMake && a.buildIncomplete) || (c.pausedByLowPower && ActorDisabled(a));
}

// Turreted.FaceTarget (the Turreted itself has no conditions: PackBuilder; its AttackTurreted may be paused)
bool SimWorld::FaceTarget(Actor& a, const SimTarget& t)
{
    if (AttackPaused(a))
        return false;
    if (!TargetValid(t)) // target.Type == TargetType.Invalid
    {
        a.turretDesired = WVec::Make(0, 0, 0);
        return false;
    }
    const WPos turretPos = WPos::Add(a.pos, TurretPosition(a));
    const WPos targetPos = AttackTargetPositionFrom(turretPos, t);
    a.turretDesired = WPos::Diff(targetPos, turretPos);
    a.realignDesired = false;
    MoveTurret(a);
    return TurretReady(a);
}

// ------------------------------------------------------------------ AttackFollow / AttackTurreted

// AttackFollow.SetRequestedTarget
void SimWorld::SetRequestedTarget(Actor& a, const SimTarget& t, bool forceAttack, Activity* preset)
{
    a.requestedTarget = t;
    a.requestedForce = forceAttack;
    a.requestedPreset = preset;
}

// AttackFollow.ClearRequestedTarget
void SimWorld::ClearRequestedTarget(Actor& a)
{
    if (CombatOf(a).persistentTargeting)
    {
        a.opportunityTarget = a.requestedTarget;
        a.opportunityForce = a.requestedForce;
        a.opportunityPersistent = true;
    }
    a.requestedTarget = SimTarget::Invalid();
    a.requestedPreset = NULL;
}

// AttackFollow.IOverrideAutoTarget.TryGetAutoTargetOverride (Target.Type != Invalid)
bool SimWorld::AutoTargetOverride(const Actor& a, SimTarget* t) const
{
    if (!CombatOf(a).attackFollow)
        return false;
    if (TargetValid(a.requestedTarget))
    {
        *t = a.requestedTarget;
        return true;
    }
    if (a.opportunityPersistent && TargetValid(a.opportunityTarget))
    {
        *t = a.opportunityTarget;
        return true;
    }
    return false;
}

// AttackFollow.CanAimAtTarget
bool SimWorld::CanAimAtTarget(Actor& a, const SimTarget& t, bool forceAttack)
{
    if (t.type == SimTarget::ACTOR && !CanBeViewedByPlayer(actors_[size_t(t.actor)], a.ownerIndex))
        return false;
    if (t.type == SimTarget::FROZEN && FrozenAt(t).owner < 0) // !FrozenActor.IsValid
        return false;
    for (int k = 0; k < ArmCount(a); ++k)
    {
        if (!ArmValidFor(a, k, t, forceAttack))
            continue;
        const Weapon& w = ArmWeapon(a, k);
        if (TargetInRange(t, a.pos, w.range) && (w.minRange == 0 || !TargetInRange(t, a.pos, w.minRange)) &&
            TargetInFiringArc(a, t))
            return true;
    }
    return false;
}

// AttackTurreted.CanAttack (every turret faces the target first), then AttackBase.CanAttack and
// AttackBase.DoAttack: every armament's CheckFire.
void SimWorld::AttackFollowDoAttack(Actor& a, const SimTarget& t)
{
    if (!TargetValid(t))
        return;
    if (!FaceTarget(a, t))
        return;
    if (!a.inWorld || !TargetValidFor(t, a.index) || !HasAnyValidWeapons(a, t, true))
        return;
    CheckFire(a, t, false, false);
}

// AttackFollow.Tick, then AttackBase.Tick (no INotifyAiming in the supported rules)
void SimWorld::AttackFollowTick(Actor& a)
{
    const CombatInfo& c = CombatOf(a);
    if (a.requestedPreset != NULL)
    {
        // RequestedTarget was set by OnResolveAttackOrder for a queued activity; cleared once it is canceled
        const Activity* current = Activity::SkipDoneActivities(a.current);
        if (current != NULL && current->NextActivity() == a.requestedPreset)
        {
            bool hidden;
            a.requestedTarget = RecalculateTarget(a.requestedTarget, a.ownerIndex, &hidden);
        }
        else
            ClearRequestedTarget(a);
    }

    // Mobile.CanInteractWithGroundLayer: always (no custom movement layers)
    if (TargetValidFor(a.requestedTarget, a.index))
    {
        a.isAiming = CanAimAtTarget(a, a.requestedTarget, a.requestedForce);
        if (a.isAiming)
            AttackFollowDoAttack(a, a.requestedTarget);
    }
    else
    {
        a.isAiming = false;
        if (TargetValidFor(a.opportunityTarget, a.index))
            a.isAiming = CanAimAtTarget(a, a.opportunityTarget, a.opportunityForce);

        if (!a.isAiming && c.opportunityFire && c.hasAutoTarget && a.stance >= 2) // UnitStance.Defend
        {
            a.opportunityTarget = ScanForTarget(a, false, false);
            a.opportunityForce = false;
            a.opportunityPersistent = false;
            if (TargetValidFor(a.opportunityTarget, a.index))
                a.isAiming = CanAimAtTarget(a, a.opportunityTarget, a.opportunityForce);
        }

        if (a.isAiming)
            AttackFollowDoAttack(a, a.opportunityTarget);
    }

    a.wasAiming = a.isAiming;
}

// AttackBase.GetAttackActivity: AttackFrontal's Attack, AttackFollow's AttackActivity.
Activity* SimWorld::NewAttackActivity(Actor& a, const SimTarget& t, bool allowMove, bool forceAttack)
{
    if (!CombatOf(a).attackFollow)
        return Own(a, new AttackActivity(*this, a, t, allowMove, forceAttack));
    // HACK (C#): force attacking a persisted opportunity target that required it
    if (a.opportunityPersistent && a.opportunityForce && SameTarget(t, a.opportunityTarget))
        forceAttack = true;
    return Own(a, new AttackFollowActivity(*this, a, t, allowMove, forceAttack));
}

// AttackBase.AttackTarget + AttackFollow.OnResolveAttackOrder
void SimWorld::AttackTarget(Actor& a, const SimTarget& t, bool queued, bool allowMove, bool forceAttack)
{
    if (!TargetValidFor(t, a.index))
        return;
    Activity* act = NewAttackActivity(a, t, allowMove, forceAttack);
    QueueActivity(a, queued, act);
    // We can improve responsiveness for turreted actors by preempting the last order (C#)
    if (CombatOf(a).attackFollow && !queued)
        SetRequestedTarget(a, t, forceAttack, act);
}

// ------------------------------------------------------------------ AttackFollow.AttackActivity

AttackFollowActivity::AttackFollowActivity(SimWorld& w, SimActor& self, const SimTarget& target, bool allowMove, bool forceAttack)
    : lastOwner_(-1), lastTypes_(0), target_(target), lastVisibleTarget_(SimTarget::Invalid()), useLastVisibleTarget_(false),
      lastVisibleMaximumRange_(0), lastVisibleMinimumRange_(0), move_(allowMove && self.mobileType >= 0),
      forceAttack_(forceAttack), hasTicked_(false), wasMoving_(false), hasRunCooldown_(false), cooldownTicks_(0)
{
    childHasPriority_ = false;
    // The target may become hidden between the initial order request and the first tick (C#)
    if ((target.type == SimTarget::ACTOR && w.TargetValid(target) && w.CanBeViewedByPlayer(w.Actors()[size_t(target.actor)], self.ownerIndex)) ||
        target.type == SimTarget::FROZEN || target.type == SimTarget::TERRAIN)
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target));
        lastVisibleMaximumRange_ = w.MaxRangeVersusTarget(self, target);
        lastVisibleMinimumRange_ = w.MinRangeVersusTarget(self, target);
        w.TargetOwnerTypes(target, &lastOwner_, &lastTypes_);
    }
}

// Target.IsInRange of lastVisibleTarget (Target.FromTargetPositions: its positions; FromPos: the position)
bool AttackFollowActivity::LastVisibleInRange(SimWorld& w, WPos pos, int range) const
{
    if (lastVisiblePositions_.empty())
        return w.TargetInRange(lastVisibleTarget_, pos, range);
    const int64_t r2 = int64_t(range) * range;
    for (size_t i = 0; i < lastVisiblePositions_.size(); ++i)
        if (WPos::Diff(lastVisiblePositions_[i], pos).HorizontalLengthSquared() <= r2)
            return true;
    return false;
}

bool AttackFollowActivity::Tick(SimWorld& w, SimActor& self)
{
    // HasArmamentsFor(target)
    if (!IsCanceling() && !w.ArmamentValidFor(self, target_, forceAttack_))
        Cancel(w, self, true);

    if (!TickChild(w, self))
        return false;

    if (IsCanceling())
        return true;

    // Check that AttackFollow hasn't cancelled the target by modifying attack.Target (C#)
    if (hasTicked_ && !w.TargetValid(self.requestedTarget))
        return true;

    if (w.AttackPaused(self))
        return false;

    bool targetIsHiddenActor = false;
    target_ = w.RecalculateTarget(target_, self.ownerIndex, &targetIsHiddenActor);
    w.SetRequestedTarget(self, target_, forceAttack_, NULL);
    hasTicked_ = true;

    if (!targetIsHiddenActor && target_.type == SimTarget::ACTOR && w.TargetValid(target_))
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_)); // Target.FromTargetPositions
        w.TargetPositionList(target_, &lastVisiblePositions_);
        lastVisibleMaximumRange_ = w.MaxRangeVersusTarget(self, target_);
        lastVisibleMinimumRange_ = w.ArmamentMinRange(self);
        w.TargetOwnerTypes(target_, &lastOwner_, &lastTypes_);

        const SimActor& t = w.Actors()[size_t(target_.actor)];
        const int leeway = w.RangeMargin(self);
        if (leeway != 0 && move_ && (t.mobileType >= 0 || w.IsAircraft(t))) // target has IMoveInfo
        {
            const int preferMin = lastVisibleMinimumRange_ + leeway < lastVisibleMaximumRange_ ? lastVisibleMinimumRange_ + leeway : lastVisibleMaximumRange_;
            const int preferMax = lastVisibleMaximumRange_ - leeway > lastVisibleMinimumRange_ ? lastVisibleMaximumRange_ - leeway : lastVisibleMinimumRange_;
            int v = lastVisibleMaximumRange_ - leeway; // Exts.Clamp
            if (v < preferMin)
                v = preferMin;
            else if (v > preferMax)
                v = preferMax;
            lastVisibleMaximumRange_ = v;
        }
    }
    else if (target_.type == SimTarget::FROZEN && !w.TargetValidFor(lastVisibleTarget_, self.index))
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_));
        w.TargetPositionList(target_, &lastVisiblePositions_);
        lastVisibleMaximumRange_ = w.MaxRangeVersusTarget(self, target_);
        w.TargetOwnerTypes(target_, &lastOwner_, &lastTypes_);
    }

    int maxRange = lastVisibleMaximumRange_;
    const int minRange = lastVisibleMinimumRange_;
    useLastVisibleTarget_ = targetIsHiddenActor || !w.TargetValidFor(target_, self.index);

    // Most actors want to be able to see their target before shooting
    if (target_.type == SimTarget::FROZEN && !w.TargetsFrozenActors(self) && !forceAttack_)
    {
        const int sightRange = w.SightRange(self);
        if (sightRange < maxRange)
            maxRange = sightRange;
    }

    // MoveCooldownHelper.Tick (RetryIfDestinationBlocked)
    if (wasMoving_)
    {
        if (!hasRunCooldown_)
        {
            if (targetIsHiddenActor)
                return true;
            if (!move_ || self.moveResult == SimWorld::MOVE_CANCELED || self.moveResult == SimWorld::MOVE_REACHED)
                wasMoving_ = false;
            else
            {
                hasRunCooldown_ = true;
                cooldownTicks_ = w.SharedRandom().Next(20, 31);
                return false;
            }
        }
        else if (!self.isBlocking)
        {
            if (cooldownTicks_ > 0)
                cooldownTicks_--;
            if (cooldownTicks_ <= 0)
            {
                hasRunCooldown_ = false;
                wasMoving_ = false;
            }
            return false;
        }
    }

    // Target is hidden or dead, and we don't have a fallback position to move towards
    if (useLastVisibleTarget_ && !w.TargetValidFor(lastVisibleTarget_, self.index))
        return true;

    const WPos pos = self.pos;
    const bool inMax = useLastVisibleTarget_ ? LastVisibleInRange(w, pos, maxRange) : w.TargetInRange(target_, pos, maxRange);
    const bool inMin = useLastVisibleTarget_ ? LastVisibleInRange(w, pos, minRange) : w.TargetInRange(target_, pos, minRange);
    if (inMax && !inMin)
        return useLastVisibleTarget_;

    // We can't move into range, so give up
    if (!move_ || maxRange == 0 || maxRange < minRange)
        return true;

    wasMoving_ = true;
    const WPos checkCenter = useLastVisibleTarget_ ? w.TargetCenter(lastVisibleTarget_) : w.TargetCenter(target_);
    QueueChild(w.Own(self, new MoveWithinRangeActivity(w, self, target_, minRange, maxRange, checkCenter)));
    return false;
}

// Cancel the requested target, but keep firing on it while in range (C#)
void AttackFollowActivity::OnLastRun(SimWorld& w, SimActor& self)
{
    w.ClearRequestedTarget(self);
}

// AttackFollow.AttackActivity.StanceChanged: cancel non-forced targets when switching to a more restrictive stance
// if they are no longer valid for auto-targeting (lastVisibleTarget invalid: it could never be seen, drop it too).
void AttackFollowActivity::StanceChanged(SimWorld& w, SimActor& self, int oldStance, int newStance)
{
    if (newStance > oldStance || forceAttack_)
        return;
    if (!w.TargetValidFor(lastVisibleTarget_, self.index) || !w.HasValidTargetPriority(self, lastOwner_, lastTypes_))
        w.ClearRequestedTarget(self);
}

// ------------------------------------------------------------------ Follow.cs (the guard's move)

FollowActivity::FollowActivity(SimWorld& w, SimActor& self, const SimTarget& target, int minRange, int maxRange)
    : target_(target), lastVisibleTarget_(SimTarget::Invalid()), minRange_(minRange), maxRange_(maxRange),
      wasMoving_(false), hasRunCooldown_(false), cooldownTicks_(0)
{
    // The target may become hidden between the initial order request and the first tick (C#);
    // initialTargetPosition is null for MoveFollow from Guard.
    if ((target.type == SimTarget::ACTOR && w.TargetValid(target) && w.CanBeViewedByPlayer(w.Actors()[size_t(target.actor)], self.ownerIndex)) ||
        target.type == SimTarget::FROZEN || target.type == SimTarget::TERRAIN)
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target));
}

bool FollowActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;

    bool targetIsHiddenActor = false;
    target_ = w.RecalculateTarget(target_, self.ownerIndex, &targetIsHiddenActor);
    if (!targetIsHiddenActor && target_.type == SimTarget::ACTOR && w.TargetValid(target_))
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_)); // Target.FromTargetPositions
        w.TargetPositionList(target_, &lastVisiblePositions_);
    }

    const bool useLastVisibleTarget = targetIsHiddenActor || !w.TargetValidFor(target_, self.index);

    // MoveCooldownHelper.Tick (RetryIfDestinationBlocked)
    if (wasMoving_)
    {
        if (!hasRunCooldown_)
        {
            if (targetIsHiddenActor)
                return true;
            if (self.mobileType < 0 || self.moveResult == SimWorld::MOVE_CANCELED || self.moveResult == SimWorld::MOVE_REACHED)
                wasMoving_ = false;
            else
            {
                hasRunCooldown_ = true;
                cooldownTicks_ = w.SharedRandom().Next(20, 31);
                return false;
            }
        }
        else if (!self.isBlocking)
        {
            if (cooldownTicks_ > 0)
                cooldownTicks_--;
            if (cooldownTicks_ <= 0)
            {
                hasRunCooldown_ = false;
                wasMoving_ = false;
            }
            return false;
        }
    }

    // Target is hidden or dead, and we don't have a fallback position to move towards
    if (useLastVisibleTarget && !w.TargetValidFor(lastVisibleTarget_, self.index))
        return true;

    const WPos pos = self.pos;
    bool inMax, inMin;
    if (useLastVisibleTarget && !lastVisiblePositions_.empty())
    {
        inMax = inMin = false;
        for (size_t i = 0; i < lastVisiblePositions_.size(); ++i)
        {
            const int64_t d = WPos::Diff(lastVisiblePositions_[i], pos).HorizontalLengthSquared();
            inMax = inMax || d <= int64_t(maxRange_) * maxRange_;
            inMin = inMin || d <= int64_t(minRange_) * minRange_;
        }
    }
    else
    {
        const SimTarget check = useLastVisibleTarget ? lastVisibleTarget_ : target_;
        inMax = w.TargetInRange(check, pos, maxRange_);
        inMin = w.TargetInRange(check, pos, minRange_);
    }
    // We've reached the required range - if the target is visible and valid then we wait (C#)
    if (inMax && !inMin)
        return useLastVisibleTarget;

    wasMoving_ = true;
    const WPos checkCenter = useLastVisibleTarget ? w.TargetCenter(lastVisibleTarget_) : w.TargetCenter(target_);
    QueueChild(w.Own(self, new MoveWithinRangeActivity(w, self, target_, minRange_, maxRange_, checkCenter)));
    return false;
}

// ------------------------------------------------------------------ helpers

int SimWorld::RangeMargin(const Actor& a) const { return CombatOf(a).rangeMargin; }

// Target.Positions (an actor's targetable positions, a frozen actor's, else the centre)
void SimWorld::TargetPositionList(const SimTarget& t, std::vector<WPos>* out) const
{
    out->clear();
    const std::vector<WPos>* ps = TargetPositions(t);
    if (ps)
        *out = *ps;
    else
        out->push_back(TargetCenter(t));
}

// BlocksProjectiles.AnyBlockingActorsBetween over WorldExtensions.FindBlockingActorsOnLine (ActorMap
// bin order; the actor width is its largest enabled HitShape OuterRadius; flat map: DistanceAboveTerrain = z).
bool SimWorld::AnyBlockingActorsBetween(int owner, WPos start, WPos end, int width, WPos* hit) const
{
    const int xDir = end.x - start.x < 0 ? -1 : 1;
    const int yDir = end.y - start.y < 0 ? -1 : 1;
    const int over = 1024 + width + largestBlockingRadius_;
    const WPos finalTarget = WPos::Make(end.x + xDir * over, end.y + yDir * over, end.z);
    const WPos finalSource = WPos::Make(start.x - xDir * over, start.y - yDir * over, start.z);
    std::vector<int> inBox;
    ActorsInBox(finalTarget, finalSource, &inBox);
    const int length = WPos::Diff(end, start).Length();
    for (size_t n = 0; n < inBox.size(); ++n)
    {
        const Actor& a = actors_[size_t(inBox[n])];
        const CombatInfo& c = CombatOf(a);
        const WPos projection = MinimumPointLineProjection(start, end, a.pos);
        const int64_t distance = WPos::Diff(a.pos, projection).HorizontalLength();
        if (distance > c.outerRadius + width)
            continue; // not on the line
        if (!c.blocksProjectiles || (c.blockRelationships & Relationship(a.ownerIndex, owner)) == 0)
            continue;
        const WPos hitPos = MinimumPointLineProjection(start, end, a.pos);
        if (WPos::Diff(hitPos, start).Length() < length && c.blockHeight > hitPos.z)
        {
            *hit = hitPos;
            return true;
        }
    }
    return false;
}

// "U <actor id> <Turreted.LocalOrientation yaw>" per actor with a turret in the world (harness: the same).
void SimWorld::WriteTurretTrace(FILE* f) const
{
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& a = actors_[i];
        if (a.inWorld && a.turretLocal >= 0)
            fprintf(f, "U %lu %d\n", (unsigned long)a.id, a.turretLocal);
    }
}

} // namespace openra_port
