// engine/capture.cpp -- capturing (Atreides 05: the engineer capturing the Harkonnen barracks / the starport),
// selling and the repair pad (Repairable / RepairsUnits / Activities/Resupply.cs).
//   OpenRA.Mods.Common/Traits/CaptureManager.cs, Captures.cs, Capturable.cs, Activities/CaptureActor.cs,
//   Activities/Enter.cs, Activities/Move/MoveAdjacentTo.cs, Activities/Move/LocalMoveIntoTarget.cs,
//   OpenRA.Game/Actor.cs (ChangeOwnerSync) and the INotifyOwnerChanged / INotifyCapture traits of the
//   supported actors (named where they act). Pack data: "units" UNT3 (PackBuilder D2kUnits.WriteCapture).
//
// Also selling (Sellable.cs, Activities/Sell.cs, WithMakeAnimation.Reverse): buildings change hands or go.
//
// Not ported (SimAbort with a log line): capturing an actor whose capture or owner change the pack marks as
// unsupported (TransformOnCapture: husks; StoresPlayerResources; DockHost; Cargo; Carryall), the owner change of an
// actor with AutoTarget (its stance), selling an actor with an INotifySold the pack marks (refinery, repair pad,
// starport, ...), Captures with sabotage / conditions (PackBuilder refuses them).
#include <stdio.h>
#include <string.h>
#include <string>

#include "activity.h"
#include "ecoact.h"
#include "log.h"
#include "movestep.h"
#include "simworld.h"
#include "../script/mission.h"

namespace openra_port {

void SimAbort();

namespace {

// Util.AdjacentCells(world, target): the cells of Target.Positions (distinct, in order), each expanded by
// Util.ExpandFootprint(cells, allowDiagonal: true) (Neighbours: itself, W, E, N, S, NW, NE, SW, SE), distinct.
void AdjacentCells(SimWorld& w, const SimTarget& t, std::vector<CPos>* out)
{
    out->clear();
    if (!w.TargetValid(t))
        return; // Target.Positions of an invalid target: none
    std::vector<WPos> ps;
    w.TargetPositionList(t, &ps);
    std::vector<CPos> cells;
    for (size_t i = 0; i < ps.size(); ++i)
    {
        const CPos c = CellContaining(ps[i]);
        bool dup = false;
        for (size_t k = 0; k < cells.size() && !dup; ++k)
            dup = cells[k].bits == c.bits;
        if (!dup)
            cells.push_back(c);
    }
    static const int dx[9] = { 0, -1, 1, 0, 0, -1, 1, -1, 1 };
    static const int dy[9] = { 0, 0, 0, -1, 1, -1, -1, 1, 1 };
    for (size_t k = 0; k < cells.size(); ++k)
        for (int i = 0; i < 9; ++i)
        {
            const CPos n = CPos::Make(cells[k].X() + dx[i], cells[k].Y() + dy[i], 0);
            bool dup = false;
            for (size_t j = 0; j < out->size() && !dup; ++j)
                dup = (*out)[j].bits == n.bits;
            if (!dup)
                out->push_back(n);
        }
}

// WorldUtils.ClosestToIgnoringPath (MinByOrDefault: the first minimum; none: WPos.Zero)
WPos ClosestToIgnoringPath(const std::vector<WPos>& ps, WPos pos)
{
    if (ps.empty())
        return WPos::Make(0, 0, 0);
    size_t best = 0;
    for (size_t i = 1; i < ps.size(); ++i)
        if (WPos::Diff(ps[i], pos).LengthSquared() < WPos::Diff(ps[best], pos).LengthSquared())
            best = i;
    return ps[best];
}

// Target.Positions (none for an invalid target)
void Positions(SimWorld& w, const SimTarget& t, std::vector<WPos>* out)
{
    out->clear();
    if (w.TargetValid(t))
        w.TargetPositionList(t, out);
}

} // namespace

// ------------------------------------------------------------------ MoveAdjacentTo

class MoveAdjacentToActivity : public Activity, public MovePathProvider
{
public:
    MoveAdjacentToActivity(SimWorld& w, SimActor& self, const SimTarget& target, bool hasInitial, WPos initialTargetPosition)
        : target_(target), lastVisibleTarget_(SimTarget::Invalid()), lastVisibleTargetLocation_(CPos::Make(0, 0, 0)),
          useLastVisibleTarget_(false), searchCellsTick_(-1)
    {
        childHasPriority_ = false;
        // The target may become hidden between the initial order request and the first tick (C#)
        if ((target.type == SimTarget::ACTOR && w.TargetValid(target) && w.CanBeViewedByPlayer(w.Actors()[size_t(target.actor)], self.ownerIndex)) ||
            target.type == SimTarget::FROZEN || target.type == SimTarget::TERRAIN)
        {
            lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target));
            lastVisibleTargetLocation_ = CellContaining(w.TargetCenter(target));
        }
        else if (hasInitial)
        {
            lastVisibleTarget_ = SimTarget::FromPos(initialTargetPosition);
            lastVisibleTargetLocation_ = CellContaining(initialTargetPosition);
        }
    }
    const char* Name() const { return "MoveAdjacentTo"; }

    // MoveAdjacentTo.CalculatePathToTarget
    bool CalculatePath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* path)
    {
        path->clear();
        // PERF (C#): candidate cells don't change within a tick.
        if (searchCellsTick_ != w.WorldTick())
        {
            searchCells_.clear();
            searchCellsTick_ = w.WorldTick();
            std::vector<CPos> adjacent;
            AdjacentCells(w, CheckTarget(), &adjacent);
            for (size_t i = 0; i < adjacent.size(); ++i)
            {
                const CPos c = adjacent[i];
                if (w.MobileCanStayInCell(c) && w.CanEnterCell(self, c, BLOCK_ALL))
                {
                    if (c.bits == self.cell.bits)
                        return true;
                    searchCells_.push_back(c);
                }
            }
        }
        if (searchCells_.empty())
            return false;
        *path = w.FindPathToTargetCells(self, self.cell, searchCells_, check);
        return false;
    }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self) { QueueChild(w.Own(self, new MoveActivity2(this))); }

    bool Tick(SimWorld& w, SimActor& self)
    {
        const CPos oldTargetLocation = lastVisibleTargetLocation_;
        bool targetIsHiddenActor;
        target_ = w.RecalculateTarget(target_, self.ownerIndex, &targetIsHiddenActor);
        if (!targetIsHiddenActor && target_.type == SimTarget::ACTOR && w.TargetValid(target_))
        {
            lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_)); // FromTargetPositions (validity only)
            lastVisibleTargetLocation_ = CellContaining(w.TargetCenter(target_));
        }

        // `Target` still reads the previous tick's useLastVisibleTarget here.
        const bool targetIsValid = w.TargetValidFor(CheckTarget(), self.index);
        useLastVisibleTarget_ = targetIsHiddenActor || !targetIsValid;
        const bool noTarget = useLastVisibleTarget_ && !w.TargetValidFor(lastVisibleTarget_, self.index);

        if (noTarget) // ShouldStop: false
            Cancel(w, self, true);
        else if (!IsCanceling() && targetIsValid && lastVisibleTargetLocation_.bits != oldTargetLocation.bits)
        {
            Activity* ca = ChildActivity();
            if (ca != NULL)
                ca->Cancel(w, self);
            QueueChild(w.Own(self, new MoveActivity2(this)));
        }

        if (!TickChild(w, self))
            return false;
        if (self.moveResult == SimWorld::MOVE_REACHED)
            return true;
        Cancel(w, self, true);
        return true;
    }

private:
    SimTarget CheckTarget() const { return useLastVisibleTarget_ ? lastVisibleTarget_ : target_; }

    SimTarget target_;
    SimTarget lastVisibleTarget_;
    CPos lastVisibleTargetLocation_;
    bool useLastVisibleTarget_;
    std::vector<CPos> searchCells_;
    int searchCellsTick_;
};

// ------------------------------------------------------------------ LocalMoveIntoTarget

class LocalMoveIntoTargetActivity : public Activity
{
public:
    LocalMoveIntoTargetActivity(const SimTarget& target, int threshold)
        : target_(target), threshold_(threshold), targetStartPos_(WPos::Make(0, 0, 0)) {}
    const char* Name() const { return "LocalMoveIntoTarget"; }

protected:
    void OnFirstRun(SimWorld& w, SimActor& self)
    {
        std::vector<WPos> ps;
        Positions(w, target_, &ps);
        targetStartPos_ = ClosestToIgnoringPath(ps, self.pos);
    }

    bool Tick(SimWorld& w, SimActor& self)
    {
        if (IsCanceling() || !w.TargetValid(target_))
            return true;
        if (SimWorld::MobilePaused(self))
            return false;
        const WPos currentPos = self.pos;
        std::vector<WPos> ps;
        Positions(w, target_, &ps);
        const WPos targetPos = ClosestToIgnoringPath(ps, currentPos);

        // Give up if the target has moved too far
        if (threshold_ > 0 && WPos::Diff(targetPos, targetStartPos_).LengthSquared() > int64_t(threshold_) * threshold_)
            return true;

        // Turn if required
        const WVec delta = WPos::Diff(targetPos, currentPos);
        const int facing = delta.HorizontalLengthSquared() != 0 ? delta.Yaw().angle : self.facing;
        if (facing != self.facing)
        {
            self.facing = TickFacing(WAngle::Make(self.facing), WAngle::Make(facing), w.TurnSpeed(self)).angle;
            return false;
        }

        // Can complete the move in this step
        const int speed = w.MovementSpeedForCell(self, self.cell);
        if (delta.LengthSquared() <= int64_t(speed) * speed)
        {
            w.SetCenterPosition(self, targetPos);
            return true;
        }

        // Move towards the target: currentPos + delta * speed / delta.Length (WVec * int / int, per component)
        const int len = delta.Length();
        w.SetCenterPosition(self, WPos::Add(currentPos, WVec::Make(delta.x * speed / len, delta.y * speed / len, delta.z * speed / len)));
        return false;
    }

private:
    SimTarget target_;
    int threshold_;
    WPos targetStartPos_;
};

// ------------------------------------------------------------------ Enter

// Activities/Enter.cs: approach (MoveAdjacentTo), TryStartEnter, move into the target, OnEnterComplete, return
// to the cell. CaptureActor and Demolish override the hooks.
class EnterActivity : public Activity
{
public:
    explicit EnterActivity(const SimTarget& target)
        : target_(target), useLastVisibleTarget_(false), lastVisibleTarget_(SimTarget::Invalid()), lastState_(APPROACHING),
          cooldown_(true)
    {
        childHasPriority_ = false;
    }

protected:
    virtual void TickInner(SimWorld& w, SimActor& self) { (void)w; (void)self; }
    virtual bool TryStartEnter(SimWorld& w, SimActor& self, int targetActor) = 0;
    virtual void OnEnterComplete(SimWorld& w, SimActor& self, int targetActor) = 0;

    bool Tick(SimWorld& w, SimActor& self)
    {
        // Enter.Tick: update our view of the target
        bool targetIsHiddenActor;
        target_ = w.RecalculateTarget(target_, self.ownerIndex, &targetIsHiddenActor);
        if (!targetIsHiddenActor && target_.type == SimTarget::ACTOR && w.TargetValid(target_))
            lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_)); // Target.FromTargetPositions

        useLastVisibleTarget_ = targetIsHiddenActor || !w.TargetValidFor(target_, self.index);

        // Cancel immediately if the target died while we were entering it
        if (!IsCanceling() && useLastVisibleTarget_ && lastState_ == ENTERING)
            Cancel(w, self, true);

        TickInner(w, self);

        if (!TickChild(w, self))
            return false;

        // MoveCooldownHelper.Tick(targetIsHiddenActor) (RetryIfDestinationBlocked)
        if (cooldown_.wasMoving && !cooldown_.hasRunCooldown && targetIsHiddenActor)
            return true;
        const int r = cooldown_.Tick(w, self);
        if (r >= 0)
            return r != 0;

        switch (lastState_)
        {
        case APPROACHING:
        {
            if (IsCanceling())
                return true;
            // Lost track of the target
            if (useLastVisibleTarget_ && lastVisibleTarget_.type == SimTarget::INVALID)
                return true;
            // We are not next to the target - lets fix that
            if (w.TargetValid(target_) && !CanEnterTargetNow(w, self))
            {
                cooldown_.NotifyMoveQueued();
                const WPos initial = w.TargetCenter(useLastVisibleTarget_ ? lastVisibleTarget_ : target_);
                QueueChild(w.Own(self, new MoveAdjacentToActivity(w, self, target_, true, initial))); // Mobile.MoveToTarget
                return false;
            }
            // We are next to where we thought the target should be, but it isn't here
            if (useLastVisibleTarget_ || target_.type != SimTarget::ACTOR || !w.TargetValid(target_))
                return true;
            // Are we ready to move into the target?
            if (TryStartEnter(w, self, target_.actor))
            {
                cooldown_.NotifyMoveQueued();
                lastState_ = ENTERING;
                QueueChild(w.Own(self, new LocalMoveIntoTargetActivity(target_, 512))); // Mobile.MoveIntoTarget
                return false;
            }
            // Subclasses can cancel the activity during TryStartEnter
            if (IsCanceling())
                return true;
            return false;
        }
        case ENTERING:
        {
            // Check that we reached the requested position
            std::vector<WPos> ps;
            Positions(w, target_, &ps);
            const WPos targetPos = ClosestToIgnoringPath(ps, self.pos);
            if (!IsCanceling() && self.pos.x == targetPos.x && self.pos.y == targetPos.y && self.pos.z == targetPos.z &&
                target_.type == SimTarget::ACTOR && w.TargetValid(target_))
                OnEnterComplete(w, self, target_.actor);
            lastState_ = EXITING;
            return false;
        }
        case EXITING:
            cooldown_.NotifyMoveQueued();
            QueueChild(w.Own(self, new ReturnToCellActivity(0, false))); // Mobile.ReturnToCell
            lastState_ = FINISHED;
            return false;
        default:
            break;
        }
        return true;
    }

    SimTarget target_;
    bool useLastVisibleTarget_;

private:
    enum { APPROACHING, ENTERING, EXITING, FINISHED };

    // Mobile.CanEnterTargetNow
    bool CanEnterTargetNow(SimWorld& w, SimActor& self)
    {
        if (target_.type == SimTarget::FROZEN && !w.FrozenValid(target_))
            return false;
        if (self.cell.bits == CellContaining(w.TargetCenter(target_)).bits)
            return true;
        std::vector<CPos> adjacent;
        AdjacentCells(w, target_, &adjacent);
        for (size_t i = 0; i < adjacent.size(); ++i)
            if (adjacent[i].bits == self.cell.bits)
                return true;
        return false;
    }

    SimTarget lastVisibleTarget_;
    int lastState_;
    MoveCooldown cooldown_;
};

// ------------------------------------------------------------------ CaptureActor (Enter)

class CaptureActorActivity : public EnterActivity
{
public:
    explicit CaptureActorActivity(const SimTarget& target) : EnterActivity(target), enterActor_(-1) {}
    const char* Name() const { return "CaptureActor"; }

    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false)
    {
        w.CancelCapture(self, enterActor_);
        Activity::Cancel(w, self, keepQueue);
    }

protected:
    void OnLastRun(SimWorld& w, SimActor& self) { w.CancelCapture(self, enterActor_); }

    // CaptureActor.TickInner
    void TickInner(SimWorld& w, SimActor& self)
    {
        if (target_.type == SimTarget::ACTOR && w.TargetValid(target_) && enterActor_ != target_.actor)
            enterActor_ = target_.actor;
        if (!useLastVisibleTarget_ && target_.type != SimTarget::FROZEN &&
            (enterActor_ < 0 || !w.CaptureCanTarget(self, w.ActorAt(enterActor_))))
            Cancel(w, self, true);
    }

    // CaptureActor.TryStartEnter
    bool TryStartEnter(SimWorld& w, SimActor& self, int targetActor)
    {
        enterActor_ = targetActor;
        // Make sure we can still capture the target before entering
        if (!w.CaptureCanTarget(self, w.ActorAt(enterActor_)))
        {
            Cancel(w, self, true);
            return false;
        }
        // StartCapture returns false when a capture delay is enabled
        int captures;
        if (!w.StartCapture(self, enterActor_, &captures))
            return false;
        if (!w.UnitOf(self).captures[size_t(captures)].consumed)
        {
            // Immediately capture without entering or disposing the actor
            w.DoCapture(self, enterActor_, captures);
            Cancel(w, self, true);
            return false;
        }
        return true;
    }

    // CaptureActor.OnEnterComplete
    void OnEnterComplete(SimWorld& w, SimActor& self, int targetActor)
    {
        if (enterActor_ != targetActor)
            return;
        SimActor& t = w.ActorAt(enterActor_);
        if (t.beingCaptured || !w.CaptureCanTarget(self, t))
            return;
        // Prioritize capturing over sabotaging
        const int captures = w.ValidCaptures(self, t);
        if (captures < 0)
            return;
        w.DoCapture(self, enterActor_, captures);
    }

private:
    int enterActor_; // CaptureActor.enterActor (its CaptureManager: the UNT3 record)
};

// ------------------------------------------------------------------ Demolish (Enter)

// Activities/Demolish.cs: enter the target, then (frame end) Demolishable.Demolish on it and the EnterBehaviour.
class DemolishActivity : public EnterActivity
{
public:
    explicit DemolishActivity(const SimTarget& target) : EnterActivity(target) {}
    const char* Name() const { return "Demolish"; }

protected:
    // Demolish.TryStartEnter: Demolishable.IsValidTarget (!IsTraitDisabled: always, when present)
    bool TryStartEnter(SimWorld& w, SimActor& self, int targetActor)
    {
        if (!w.Demolishable(w.ActorAt(targetActor)))
        {
            Cancel(w, self, true);
            return false;
        }
        return true;
    }

    void OnEnterComplete(SimWorld& w, SimActor& self, int targetActor) { w.QueueDemolish(self.index, targetActor); }
};

bool SimWorld::IssueDemolish(int index, int target, bool queued)
{
    Actor& a = actors_[size_t(index)];
    if (!CombatOf(a).demolition || target < 0)
        return false;
    QueueActivity(a, queued, Own(a, new DemolishActivity(ActorTarget(target))));
    return true;
}

// Demolish.OnEnterComplete's frame end task: FlashTarget (cosmetic), INotifyDemolition.Demolishing (Cloak: Uncloak),
// Demolishable.Demolish (a "being-demolished" token, the DemolishAction), then the EnterBehaviour.
void SimWorld::DemolishTask(int saboteur, int target)
{
    Actor& s = actors_[size_t(saboteur)];
    Actor& t = actors_[size_t(target)];
    if (!Demolishable(t))
        return;
    const CombatInfo& c = CombatOf(s);
    if (c.cloak)
        CloakUncloak(s, 32); // UncloakType.Demolish
    Actor::Demolition d;
    d.saboteur = saboteur;
    d.delay = c.demoDelay;
    d.damageTypes = c.demoDamageTypes;
    t.demolitions.push_back(d);
    if (t.demolishPausesMobile && t.demolitions.size() == 1)
        MobilePauseChanged(t);
    if (c.demoEnter == 2)
        DisposeActor(s);
    else if (c.demoEnter == 1)
        InflictDamage(s, saboteur, c.maxHp, 0, true); // self.Kill(self)
}

// Demolishable.Tick: each action's Delay; at its end self.Kill(saboteur, DamageTypes) (the damage modifiers of d2k --
// veterancy, handicap -- never multiply to 0, so the "revoke instead" branch cannot happen).
void SimWorld::DemolishableTick(Actor& a)
{
    for (size_t k = 0; k < a.demolitions.size(); ++k)
        if (a.demolitions[k].delay-- <= 0)
            InflictDamage(a, a.demolitions[k].saboteur, CombatOf(a).maxHp, a.demolitions[k].damageTypes, true);
}

// ------------------------------------------------------------------ CaptureManager

// CaptureManager.capturableTypes: the union of the enabled Capturable traits.
uint32_t SimWorld::CapturableTypes(const Actor& t) const
{
    const UnitInfo& u = UnitOf(t);
    uint32_t types = 0;
    for (size_t i = 0; i < u.capturables.size(); ++i)
    {
        if (u.capturables[i].buildIncomplete && t.buildIncomplete)
            continue; // RequiresCondition !build-incomplete (the make animation plays, or the building is being sold)
        types |= u.capturables[i].types;
    }
    return types;
}

// CaptureManager.CanTarget(target owner, types), from the captor's manager.
bool SimWorld::CaptureCanTargetOwner(const Actor& captor, int targetOwner, uint32_t types) const
{
    const UnitInfo& u = UnitOf(captor);
    uint32_t ally = 0, neutral = 0, enemy = 0; // RefreshCaptures
    for (size_t i = 0; i < u.captures.size(); ++i)
    {
        if (u.captures[i].relationships & 4)
            ally |= u.captures[i].types;
        if (u.captures[i].relationships & 2)
            neutral |= u.captures[i].types;
        if (u.captures[i].relationships & 1)
            enemy |= u.captures[i].types;
    }
    if (targetOwner < 0)
        return false;
    const int rel = Relationship(captor.ownerIndex, targetOwner);
    if (rel & 1)
        return (types & enemy) != 0;
    if (rel & 2)
        return (types & neutral) != 0;
    if (rel & 4)
        return (types & ally) != 0;
    return false;
}

// CaptureManager.CanTarget(CaptureManager target): false without a CaptureManager.
bool SimWorld::CaptureCanTarget(const Actor& captor, const Actor& t) const
{
    if (t.eco < 0 || !UnitOf(t).captureManager)
        return false;
    return CaptureCanTargetOwner(captor, t.ownerIndex, CapturableTypes(t));
}

// CaptureManager.ValidCapturesWithLowestSabotageThreshold: the index of the Captures trait, -1 none.
// (SabotageThreshold is 0 for every exported Captures: ordered by CaptureDelay, stable.)
int SimWorld::ValidCaptures(const Actor& captor, const Actor& t) const
{
    if (t.isDead || t.disposing)
        return -1;
    const UnitInfo& u = UnitOf(captor);
    const int rel = Relationship(captor.ownerIndex, t.ownerIndex);
    const uint32_t types = CapturableTypes(t);
    int best = -1;
    for (size_t i = 0; i < u.captures.size(); ++i)
        if ((u.captures[i].relationships & rel) != 0 && (types & u.captures[i].types) != 0 &&
            (best < 0 || u.captures[i].delay < u.captures[size_t(best)].delay))
            best = int(i);
    return best;
}

// CaptureManager.StartCapture
bool SimWorld::StartCapture(Actor& self, int target, int* captures)
{
    *captures = -1;
    // Prevent a capture being restarted after it has been canceled during disposal
    if (self.disposing || self.isDead)
        return false;
    Actor& t = actors_[size_t(target)];
    if (target != self.captureTarget)
    {
        if (self.captureTarget >= 0)
            CancelCapture(self, self.captureTarget);
        bool has = false;
        for (size_t i = 0; i < t.captors.size() && !has; ++i)
            has = t.captors[i] == self.index;
        if (!has)
            t.captors.push_back(self.index);
        self.captureTarget = target;
        self.captureDelay = 0;
    }
    else
        self.captureDelay++;
    // CapturingCondition / BeingCapturedCondition: none (PackBuilder asserts it)
    *captures = ValidCaptures(self, t);
    if (*captures < 0)
        return false;
    // HACK (C#): make sure the target is not moving between cells
    if (t.mobileType >= 0 && (t.fromCell.bits != t.toCell.bits))
        return false; // Mobile.IsMovingBetweenCells
    // progress watchers: presentation only (CaptureProgressBar); enteringCurrentTarget only feeds them
    return self.captureDelay >= UnitOf(self).captures[size_t(*captures)].delay;
}

// CaptureManager.CancelCapture(target, targetManager) of the captor
void SimWorld::CancelCapture(Actor& self, int target)
{
    if (self.eco < 0 || self.captureTarget < 0)
        return;
    if (target >= 0)
    {
        std::vector<int>& c = actors_[size_t(target)].captors;
        for (size_t i = 0; i < c.size(); ++i)
            if (c[i] == self.index)
            {
                c.erase(c.begin() + long(i));
                break;
            }
    }
    self.captureTarget = -1;
    self.captureDelay = 0;
}

// The captor's activity's OnActorDispose (CaptureActor -> CancelCapture(enterActor)): the captor is disposed
// or killed while it captures (the engineer consumed by its capture).
void SimWorld::CaptureDisposing(Actor& self)
{
    if (self.eco >= 0 && self.captureTarget >= 0)
        CancelCapture(self, self.captureTarget);
}

// IDisableEnemyAutoTarget (CaptureManager): units friendly to a captor do not auto-target the actor it captures.
bool SimWorld::PreventsAutoTarget(const Actor& attacker, const Actor& t) const
{
    if (t.eco < 0 || !UnitOf(t).captureManager || !UnitOf(t).preventsAutoTarget)
        return false;
    for (size_t i = 0; i < t.captors.size(); ++i)
        if (Relationship(attacker.ownerIndex, actors_[size_t(t.captors[i])].ownerIndex) == 4) // AppearsFriendlyTo
            return true;
    return false;
}

// CaptureActor.DoCapture: the frame end task (FT_CAPTURE: actor = captor, arg = target, owner = old owner,
// facing = the Captures trait).
void SimWorld::DoCapture(Actor& self, int target, int captures)
{
    FrameTask t;
    t.kind = FT_CAPTURE;
    t.actor = self.index;
    t.arg = target;
    t.cell = CPos::Make(0, 0, 0);
    t.pos = WPos::Make(0, 0, 0);
    t.owner = actors_[size_t(target)].ownerIndex;
    t.facing = captures;
    t.speed = 0;
    frameTasks_.push_back(t);
}

void SimWorld::CaptureTask(int captor, int target, int oldOwner, int captures)
{
    Actor& self = actors_[size_t(captor)];
    Actor& t = actors_[size_t(target)];
    // The target died or was already captured during this tick
    if (t.isDead || oldOwner != t.ownerIndex)
        return;
    if (t.disposing)
        return; // ChangeOwnerSync: if (Disposed) return (no INotifyCapture runs on a disposed actor either)
    if (UnitOf(t).captureUnsupported)
    {
        LogLine("simworld: capture of %s (TransformOnCapture / StoresPlayerResources / DockHost / Cargo, not ported)", t.type.c_str());
        SimAbort();
    }
    // Do the capture
    const int newOwner = self.ownerIndex;
    ChangeOwnerSync(target, newOwner);
    // INotifyCapture in trait order: Capturable (CancelActivity), CaptureManager (BeingCaptured until the frame
    // end), CaptureNotification (sound / text only), ScriptTriggers (OnCapture, then OnCapturedInternal).
    const UnitInfo& u = UnitOf(t);
    for (size_t i = 0; i < u.capturables.size(); ++i)
        if (u.capturables[i].cancelActivity && t.current != NULL)
            t.current->Cancel(*this, t); // self.CancelActivity()
    t.beingCaptured = true;
    QueueFrameTask(FT_CAPTURED_RESET, target, 0);
    if (script_)
        script_->OnCaptured(target, captor, oldOwner, newOwner);
    // PlayerExperience.GiveExperience: score only (not simulated)
    if (UnitOf(self).captures[size_t(captures)].consumed)
        DisposeActor(self);
}

// Actor.ChangeOwnerSync of a player actor (a script handing over Player.GetActors' first entry): its ProductionQueues'
// OnOwnerChanged (ClearQueue, refunded to the old owner's resources; then the new owner's resources, power and tech tree;
// IsValidFaction: Factions is empty for every queue here) -- what else the player actor's traits do with their
// owner (bot conditions: one bot type, "campaign"; Shroud, FrozenActorLayer, ... keep their player) changes nothing.
void SimWorld::PlayerActorOwnerSync(int player, int newOwner)
{
    EcoPlayer& pl = players_[size_t(player)];
    const int oldOwner = pl.actorOwner;
    if (oldOwner == newOwner)
        return;
    for (size_t q = 0; q < pl.queues.size(); ++q)
    {
        EcoQueue& eq = pl.queues[q];
        for (size_t i = 0; i < eq.queue.size(); ++i)
            RefundItem(oldOwner, eq.queue[i]);
        eq.queue.clear();
    }
    pl.actorOwner = newOwner;
}

// Actor.ChangeOwnerSync: World.Remove, Owner = newOwner, Generation++, INotifyOwnerChanged (the actor's traits,
// then the world actor's: none modelled), World.Add.
void SimWorld::ChangeOwnerSync(int index, int newOwner)
{
    Actor& a = actors_[size_t(index)];
    if (a.isDead || a.disposing)
        return;
    const int oldOwner = a.ownerIndex;
    const bool wasInWorld = a.inWorld;
    if (a.techOwner < 0)
        a.techOwner = oldOwner; // D2kBuilding keeps the tech tree of the owner it was created with
    if (wasInWorld)
        RemoveFromWorld(index, true);
    a.ownerIndex = newOwner;
    a.owner = PlayerName(newOwner);
    if (a.mapSlot != 0)
        map_.SetActorOwner(a.mapSlot, newOwner); // the blocking relationships (Locomotor.IsBlockedBy) follow the new owner
    a.generation++;
    // TemporaryOwnerManager.OnOwnerChanged: its own change ends; any other one is the new original owner
    if (a.tempChanging >= 0 && a.tempChanging == newOwner)
        a.tempChanging = -1;
    else
        a.tempOriginal = newOwner;
    // INotifyOwnerChanged: Power (PowerManager.RemoveActor / UpdateActor: the World.Add below does it, the actor being
    // out of the world now), RallyPoint.ResetPath, AutoTarget.SetStance (the new owner's initial stance),
    // FrozenUnderFog (RefreshState of the old owner's frozen actor), ProvidesPrerequisite / ProductionQueue /
    // Health / Refinery / ... (player trait lookups: the native world asks the owner each time).
    const EcoInfo& e = EcoOf(a);
    a.rallyPath.clear();
    for (size_t k = 0; k < e.rallyPath.size(); ++k)
        a.rallyPath.push_back(a.cell + e.rallyPath[k]);
    if (CombatOf(a).hasAutoTarget && (script_ == NULL || !script_->ApplyOwnerAutoTarget(index)))
    {
        // AutoTarget.OnOwnerChanged: SetStance(InitialStanceAI or InitialStance) and the priorities the new owner's
        // conditions enable come from the type's template for that owner (D2kScript); without one: not ported
        LogLine("simworld: owner change of %s with AutoTarget and no template (not ported)", a.type.c_str());
        SimAbort();
    }
    if (CombatOf(a).attackFollow)
    {
        // AttackFollow.OnOwnerChanged
        a.requestedTarget = a.opportunityTarget = SimTarget::Invalid();
        a.opportunityPersistent = false;
    }
    ShroudOwnerChanged(a, oldOwner);
    if (wasInWorld)
        AddToWorld(index);
}

// ------------------------------------------------------------------ the order

// Captures.ResolveOrder("CaptureActor"): QueueActivity(order.Queued, new CaptureActor(self, order.Target)).
bool SimWorld::IssueCaptureAt(int index, int target)
{
    if (index < 0 || target < 0)
        return false;
    Actor& a = actors_[size_t(index)];
    if (!a.inWorld || a.isDead || a.eco < 0 || UnitOf(a).captures.empty() || a.mobileType < 0)
        return false;
    QueueActivity(a, false, Own(a, new CaptureActorActivity(ActorTarget(target))));
    return true;
}

// ---- gaps-sim
// Captures.ResolveOrder("CaptureActor") with a frozen target: CaptureActor(self, order.Target)
bool SimWorld::IssueCaptureFrozen(int subject, int actor)
{
    if (subject < 0 || subject >= int(actors_.size()) || actor < 0 || actor >= int(actors_.size()))
        return false;
    Actor& a = actors_[size_t(subject)];
    if (FrozenOf(a.ownerIndex, actor) == NULL)
        return false;
    if (!a.inWorld || a.isDead || a.eco < 0 || UnitOf(a).captures.empty() || a.mobileType < 0)
        return true;
    QueueActivity(a, false, Own(a, new CaptureActorActivity(SimTarget::FromFrozen(actor, a.ownerIndex))));
    return true;
}
// ---- end gaps-sim

bool SimWorld::CanCapture(const Actor& captor, const Actor& t) const
{
    if (captor.eco < 0 || UnitOf(captor).captures.empty() || !t.inWorld || t.isDead || t.eco < 0 || UnitOf(t).captureUnsupported)
        return false;
    return CaptureCanTarget(captor, t);
}

// ------------------------------------------------------------------ selling

// OpenRA.Mods.Common/Activities/Sell.cs: the refund, INotifySold.Sold (ScriptTriggers: no OnSold here), Dispose.
class SellActivity : public Activity
{
public:
    SellActivity() { isInterruptible_ = false; }
    const char* Name() const { return "Sell"; }

protected:
    bool Tick(SimWorld& w, SimActor& self)
    {
        const EcoInfo& e = w.EcoOf(self);
        const int64_t hp = w.MaxHp(self) > 0 ? self.hp : 1, maxHp = w.MaxHp(self) > 0 ? w.MaxHp(self) : 1;
        const int refund = int(int64_t(e.sellRefundValue) * e.refundPercent * hp / (100 * maxHp));
        if (refund >= 0)
            w.SetCash(self.ownerIndex, w.PlayerCash(self.ownerIndex) + refund); // PlayerResources.ChangeCash -> GiveCash
        else
        {
            LogLine("simworld: a negative sale refund (not ported)");
            SimAbort();
        }
        w.SpawnActorsOnSell(self); // INotifySold.Sold
        w.DisposeActor(self);
        return false;
    }
};

// Sellable.Sell
void SimWorld::Sell(int index)
{
    Actor& a = actors_[size_t(index)];
    if (!CanSell(a))
        return; // IsTraitDisabled (build-incomplete; being-demolished is never granted here)
    const EcoInfo& e = EcoOf(a);
    if (e.sellUnsupported)
    {
        LogLine("simworld: selling %s (an INotifySold not ported)", a.type.c_str());
        SimAbort();
    }
    a.current = Activity::SkipDoneActivities(a.current);
    if (a.current != NULL)
        a.current->Cancel(*this, a); // self.CancelActivity()
    // INotifySold.Selling: Building (smudges), ScriptTriggers / ProductionQueue (nothing until Sold)
    a.preventDock = true; // INotifySold.Selling: DockHost (HostEnabled: a docked / queued harvester sees the host gone)
    if (!e.skipMakeOnSell && e.makeBuilding)
    {
        // WithMakeAnimation.Reverse: GrantCondition, PlayCustomAnimationBackwards (the frame end task: SellReversed)
        a.buildIncomplete = true;
        StartBodyMake(a, BODY_SELL);
        return;
    }
    QueueActivity(a, false, Own(a, new SellActivity()));
}

// WithMakeAnimation.Reverse's frame end task: RevokeCondition, then the HACK regrants it; QueueActivity(false, Sell).
void SimWorld::SellReversed(Actor& a)
{
    if (a.isDead || a.disposing)
        return; // (C# queues the activity on a disposed actor: it never ticks)
    a.buildIncomplete = true;
    QueueActivity(a, false, Own(a, new SellActivity()));
}


// ------------------------------------------------------------------ the repair pad (Resupply)

// OpenRA.Mods.Common/Activities/Resupply.cs for a ground unit with Repairable at a RepairsUnits host (no Rearmable,
// no RepairableNear: PackBuilder refuses them; aircraft repair is not ported).
class ResupplyActivity : public Activity
{
public:
    ResupplyActivity(SimWorld& w, SimActor& self, int host)
        : host_(w.ActorTarget(host)), remainingTicks_(0), actualStarted_(false), repair_(false), cooldown_(true)
    {
        const SimActor& h = w.Actors()[size_t(host)];
        const EcoInfo& e = w.EcoOf(self);
        bool listed = false;
        for (size_t i = 0; i < e.repairActors.size() && !listed; ++i)
            listed = e.repairActors[i] == h.type;
        // cannotRepairAtHost: no health, undamaged, no RepairsUnits, not one of the RepairActors
        repair_ = w.MaxHp(self) > 0 && self.hp < w.MaxHp(self) && h.eco >= 0 && w.EcoOf(h).repairsUnits && e.unitRepairable && listed;
    }
    const char* Name() const { return "Resupply"; }
    // package A: WithRepairOverlay's "repairing" (read-only)
    bool Repairing() const { return actualStarted_ && repair_; }
    int HostIndex() const { return host_.actor; }

    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false)
    {
        // HACK (C#): child moves ignore the transit-only cells when cancelling (Move.Cancel(self, false, true))
        if (ChildActivity() != NULL)
            CancelMoves(w, self, ChildActivity());
        w.TransportMovementCancelled(self); // ICallForTransport.MovementCancelled
        Activity::Cancel(w, self, keepQueue);
    }

protected:
    bool Tick(SimWorld& w, SimActor& self)
    {
        // Wait for the cooldown to expire before releasing the unit if this was cancelled
        if (IsCanceling() && remainingTicks_ > 0)
        {
            remainingTicks_--;
            return false;
        }
        const bool isHostInvalid = !w.TargetValid(host_);
        bool isCloseEnough = false;
        if (!isHostInvalid)
            isCloseEnough = WPos::Diff(w.ActorAt(host_.actor).pos, self.pos).HorizontalLengthSquared() <= int64_t(512) * 512;
        if (!IsCanceling() && isHostInvalid)
            Cancel(w, self, true);
        if (IsCanceling() || isHostInvalid)
        {
            if (isCloseEnough || isHostInvalid)
                OnResupplyEnding(w, self, isHostInvalid);
            return true;
        }
        const int r = cooldown_.Tick(w, self);
        if (r >= 0)
            return r != 0;
        const SimActor& host = w.ActorAt(host_.actor);
        if (repair_ && !isCloseEnough)
        {
            const CPos targetCell = CellContaining(host.pos);
            cooldown_.NotifyMoveQueued();
            QueueChild(w.Own(self, new MoveOntoAndTurnActivity(w, host_.actor, WVec::Make(0, 0, 0), WAngle::Make(0), false)));
            // transportCallers.FirstOrDefault(t => t.MinimumDistance.LengthSquared < delta)?.RequestTransport
            const int64_t delta = WPos::Diff(self.pos, host.pos).LengthSquared();
            const int64_t min = w.EcoOf(self).autoCarryMinDistance;
            if (w.EcoOf(self).autoCarryable && min * min < delta)
                w.RequestTransport(self, targetCell);
            return false;
        }
        if (!actualStarted_ && repair_)
        {
            actualStarted_ = true;
            w.TransportMovementCancelled(self);
            // BeforeResupply (WithRepairOverlay: presentation), no dock notifications
        }
        if (repair_)
            RepairTick(w, self);
        if (!repair_)
        {
            OnResupplyEnding(w, self, false);
            return true;
        }
        return false;
    }

private:
    void RepairTick(SimWorld& w, SimActor& self)
    {
        const SimActor& host = w.ActorAt(host_.actor);
        const EcoInfo& he = w.EcoOf(host);
        if (self.hp >= w.MaxHp(self)) // DamageState.Undamaged
        {
            repair_ = false; // PlayerExperience (score) and the notifications: not simulated
            return;
        }
        if (remainingTicks_ == 0)
        {
            const EcoInfo& e = w.EcoOf(self);
            const int hpToRepair = e.repairableHpPerStep > 0 ? e.repairableHpPerStep : he.ruHpPerStep;
            const int64_t value = int64_t(e.unitCost) * he.ruValuePercentage;
            int cost = 0;
            if (value != 0)
            {
                const int c = int(hpToRepair * value / (int64_t(w.MaxHp(self)) * 100));
                cost = c > 1 ? c : 1;
            }
            if (!w.TakeCashPublic(self.ownerIndex, cost))
            {
                remainingTicks_ = 1;
                return;
            }
            w.HealActor(self, host_.actor, hpToRepair); // InflictDamage(host, -hpToRepair)
            remainingTicks_ = he.ruInterval;
        }
        else
            --remainingTicks_;
    }

    void OnResupplyEnding(SimWorld& w, SimActor& self, bool isHostInvalid)
    {
        if (isHostInvalid)
            return; // (ground units: nothing; no dock notifications)
        const SimActor& host = w.ActorAt(host_.actor);
        cooldown_.NotifyMoveQueued();
        Activity* cur = Activity::SkipDoneActivities(self.current);
        Activity* next = cur != NULL ? cur->NextActivity() : NULL;
        if (next == NULL)
        {
            const std::vector<CPos>& rp = w.RallyPath(host);
            if (!rp.empty())
            {
                // AttackMoveActivity(() => MoveTo(cell, 1, ignoreActor: host, evaluateNearestMovableCell: true))
                for (size_t i = 0; i < rp.size(); ++i)
                    QueueChild(w.Own(self, new AttackMoveActivity(w, self, rp[i], 1, true)));
            }
            else
                QueueChild(w.Own(self, new MoveAdjacentToActivity(w, self, host_, false, WPos::Make(0, 0, 0))));
        }
        else if (std::string(next->Name()) != "Move")
            QueueChild(w.Own(self, new MoveAdjacentToActivity(w, self, host_, false, WPos::Make(0, 0, 0))));
    }

    // Activity.ActivitiesImplementing<Move>() (children first, then itself, then the next ones) -> Cancel(self, false, true)
    static void CancelMoves(SimWorld& w, SimActor& self, Activity* a)
    {
        if (a->ChildActivity() != NULL)
            CancelMoves(w, self, a->ChildActivity());
        if (std::string(a->Name()) == "Move") // no RTTI: MoveActivity2 is the only "Move"
            static_cast<MoveActivity2*>(a)->CancelForceClearPath(w, self);
        if (a->NextActivity() != NULL)
            CancelMoves(w, self, a->NextActivity());
    }

    SimTarget host_;
    int remainingTicks_;
    bool actualStarted_;
    bool repair_; // activeResupplyTypes has Repair
    MoveCooldown cooldown_;
};

// package A: WithRepairOverlay.ResupplyTick -> repairing: some unit's current Resupply activity is repairing at `pad`.
bool SimWorld::IsRepairingUnit(const Actor& pad) const
{
    if (pad.eco < 0 || !EcoOf(pad).repairsUnits)
        return false;
    for (size_t i = 0; i < actors_.size(); ++i)
    {
        const Actor& u = actors_[i];
        if (!u.inWorld || u.isDead || u.current == NULL)
            continue;
        Activity* cur = Activity::SkipDoneActivities(u.current);
        if (cur != NULL && strcmp(cur->Name(), "Resupply") == 0)
        {
            const ResupplyActivity* r = static_cast<const ResupplyActivity*>(cur);
            if (r->Repairing() && r->HostIndex() == pad.index)
                return true;
        }
    }
    return false;
}

// Repairable.ResolveOrder("Repair"): the target is one of RepairActors and the unit is damaged.
bool SimWorld::CanRepairAt(const Actor& a, const Actor& host) const
{
    if (a.eco < 0 || !EcoOf(a).unitRepairable || a.mobileType < 0 || !host.inWorld || host.isDead)
        return false;
    bool listed = false;
    for (size_t i = 0; i < EcoOf(a).repairActors.size() && !listed; ++i)
        listed = EcoOf(a).repairActors[i] == host.type;
    return listed && MaxHp(a) > 0 && a.hp < MaxHp(a);
}

bool SimWorld::IssueRepairAt(int index, int host)
{
    if (index < 0 || host < 0)
        return false;
    Actor& a = actors_[size_t(index)];
    if (!a.inWorld || a.isDead || !CanRepairAt(a, actors_[size_t(host)]))
        return false;
    QueueActivity(a, false, Own(a, new ResupplyActivity(*this, a, host)));
    return true;
}

void SimWorld::HealActor(Actor& a, int healer, int hp) { InflictDamage(a, healer, -hp, 0, false); }

// SpawnActorsOnSell.Emit (INotifySold.Sold): infantry at the building's tiles, World.SharedRandom picks; each CreateActor
// (LocationInit, OwnerInit) is a frame end task (FT_SPAWN_SOLD).
void SimWorld::SpawnActorsOnSell(Actor& self)
{
    const EcoInfo& e = EcoOf(self);
    if (!e.sellSpawns)
        return;
    int dudesValue = e.sellSpawnValuePercent * e.sellSpawnCost / 100;
    if (MaxHp(self) > 0)
    {
        if (int64_t(100) * self.hp >= int64_t(e.sellSpawnMinHpPercent) * MaxHp(self))
            dudesValue = int(int64_t(self.hp) * dudesValue / MaxHp(self));
        else
            dudesValue = 0;
    }
    std::vector<CPos> eligible = self.buildingTiles;
    if (eligible.empty())
        return;
    std::vector<std::pair<int, int> > guaranteed = e.sellGuaranteed;
    while (!eligible.empty() && !guaranteed.empty())
    {
        const size_t at = size_t(sharedRandom_.Next(int(guaranteed.size())));
        const std::pair<int, int> g = guaranteed[at];
        const size_t li = size_t(sharedRandom_.Next(int(eligible.size())));
        const CPos loc = eligible[li];
        eligible.erase(eligible.begin() + long(li)); // List.Remove: the first equal (tiles are distinct)
        for (size_t k = 0; k < guaranteed.size(); ++k)
            if (guaranteed[k] == g)
            {
                guaranteed.erase(guaranteed.begin() + long(k)); // anonymous types compare by value: the first equal
                break;
            }
        dudesValue -= g.second;
        QueueSellSpawn(self, g.first, loc);
    }
    if (eligible.empty())
        return;
    for (;;)
    {
        std::vector<std::pair<int, int> > candidates;
        for (size_t k = 0; k < e.sellTypes.size(); ++k)
            if (e.sellTypes[k].second <= dudesValue)
                candidates.push_back(e.sellTypes[k]);
        if (eligible.empty() || candidates.empty())
            break;
        const std::pair<int, int> at = candidates[size_t(sharedRandom_.Next(int(candidates.size())))];
        const size_t li = size_t(sharedRandom_.Next(int(eligible.size())));
        const CPos loc = eligible[li];
        eligible.erase(eligible.begin() + long(li));
        dudesValue -= at.second;
        QueueSellSpawn(self, at.first, loc);
    }
}

void SimWorld::QueueSellSpawn(Actor& self, int tmpl, CPos loc)
{
    if (tmpl == 255)
    {
        LogLine("simworld: SpawnActorsOnSell of a type the pack does not have");
        SimAbort();
    }
    FrameTask t;
    t.kind = FT_SPAWN_SOLD;
    t.actor = self.index;
    t.arg = tmpl;
    t.cell = loc;
    t.pos = WPos::Make(0, 0, 0);
    t.owner = self.ownerIndex;
    t.facing = -1;
    t.speed = 0;
    frameTasks_.push_back(t);
}

void SimWorld::SpawnSoldTask(int tmpl, int owner, CPos loc)
{
    if (!HasActorCapacity(1))
    {
        LogLine("simworld: actor capacity exhausted (SpawnActorsOnSell)");
        SimAbort();
    }
    const int idx = CreateActor(tmpl, owner, loc, false, WPos::Make(0, 0, 0), -1, true); // World.CreateActor(addToWorld)
    AddToWorld(idx);
}

// ------------------------------------------------------------------ UI orders (package D)
// The orders of the UI's hotkeys and production palette, the placement preview's per-cell state and the sale guard
// (declared in simworld.h next to IssueRepairAt).

// "Stop": Mobile.ResolveOrder / AttackBase.OnStopOrder -> self.CancelActivity().
bool SimWorld::IssueStop(int index)
{
    Actor& a = actors_[size_t(index)];
    if (!a.inWorld || a.isDead || a.disposing)
        return false;
    if (a.current != NULL)
        a.current->Cancel(*this, a);
    a.current = Activity::SkipDoneActivities(a.current);
    return true;
}

// Mobile.ResolveOrder "Scatter": self.QueueActivity(order.Queued, new Nudge(self)) (not queued here).
bool SimWorld::IssueScatter(int index)
{
    Actor& a = actors_[size_t(index)];
    if (!a.inWorld || a.isDead || a.disposing || a.mobileType < 0)
        return false;
    QueueActivity(a, false, Own(a, new NudgeActivity(index)));
    return true;
}

// Guard.GuardTarget: a Guardable target; AttackMoveActivity(MoveFollow(target, 0, range)), not queued.
bool SimWorld::IssueGuard(int index, int target)
{
    Actor& a = actors_[size_t(index)];
    if (!a.inWorld || a.isDead || a.disposing || !HasGuard(a) || index == target)
        return false;
    const int range = GuardableRange(actors_[size_t(target)]);
    const SimTarget t = ActorTarget(target);
    if (range < 0 || !TargetValid(t))
        return false;
    QueueActivity(a, false, Own(a, new AttackMoveActivity(*this, a, t, range)));
    return true;
}

// ProductionQueue.PauseProduction: Queue.FirstOrDefault(a => a.Item == itemName)?.Pause(paused).
bool SimWorld::PauseProduction(int player, const char* type, bool paused)
{
    const int tmpl = TemplateIndex(type);
    bool any = false;
    for (int q = 0; q < QueueCount(player) && tmpl >= 0; ++q)
    {
        EcoQueue& p = players_[size_t(player)].queues[size_t(q)];
        for (size_t i = 0; i < p.queue.size(); ++i)
            if (p.queue[i].tmpl == tmpl)
            {
                p.queue[i].paused = paused;
                any = true;
                break;
            }
    }
    return any;
}

// PlaceBuildingOrderGenerator: a footprint cell is valid when the building is close enough to the base and the
// cell is buildable; D2kActorPreviewPlaceBuildingPreview adds the "unsafe" Rock cells (no concrete yet) while the
// player lacks the global-auto-concrete prerequisite.
bool SimWorld::PlacementChecksUnsafe(int player) const
{
    static const std::string kToken("global-auto-concrete");
    return !HasPrerequisite(player, kToken);
}

int SimWorld::PlacementCellType(int player, const char* type, CPos topLeft, CPos cell, bool checkUnsafe) const
{
    const int tmpl = TemplateIndex(type);
    if (player < 0 || player >= int(players_.size()) || tmpl < 0 || !ecoInfo_[size_t(templateEcoBase_ + tmpl)].isBuilding)
        return 1;
    const EcoInfo& e = ecoInfo_[size_t(templateEcoBase_ + tmpl)];
    if (!(e.allowInvalidPlacement || (IsCloseEnoughToBase(player, tmpl, topLeft) && IsCellBuildable(tmpl, cell, -1))))
        return 1;
    if (checkUnsafe && !HasConcrete(cell))
    {
        const char* terrain = TerrainTypeAt(cell);
        if (terrain && strcmp(terrain, "Rock") == 0)
            return 2;
    }
    return 0;
}

// Sellable.Sell is safe to offer when the native sale reaches no unported path: every INotifySold of d2k is modelled
// (Building, DockHost, ProductionQueue, ScriptTriggers, SpawnActorsOnSell); the guard only catches an INotifySold a
// future rules change adds (sellUnsupported) and a pack without its SpawnActorsOnSell types (an old pack).
bool SimWorld::SellSafe(const Actor& a) const
{
    if (!CanSell(a))
        return false;
    const EcoInfo& e = EcoOf(a);
    if (e.sellUnsupported)
        return false;
    if (e.sellSpawns)
    {
        for (size_t k = 0; k < e.sellGuaranteed.size(); ++k)
            if (e.sellGuaranteed[k].first == 255)
                return false;
        for (size_t k = 0; k < e.sellTypes.size(); ++k)
            if (e.sellTypes[k].first == 255)
                return false;
    }
    return true;
}

bool SimWorld::PlacementPos(const char* type, CPos topLeft, WPos* pos) const
{
    const int tmpl = TemplateIndex(type);
    if (tmpl < 0 || !ecoInfo_[size_t(templateEcoBase_ + tmpl)].isBuilding)
        return false;
    *pos = WPos::Add(CenterOfCell(topLeft), ecoInfo_[size_t(templateEcoBase_ + tmpl)].centerOffset);
    return true;
}


} // namespace openra_port
