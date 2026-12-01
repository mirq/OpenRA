// engine/capture.cpp -- capturing (Atreides 05: the engineer capturing the Harkonnen barracks / the starport).
//   OpenRA.Mods.Common/Traits/CaptureManager.cs, Captures.cs, Capturable.cs, Activities/CaptureActor.cs,
//   Activities/Enter.cs, Activities/Move/MoveAdjacentTo.cs, Activities/Move/LocalMoveIntoTarget.cs,
//   OpenRA.Game/Actor.cs (ChangeOwnerSync) and the INotifyOwnerChanged / INotifyCapture traits of the
//   supported actors (named where they act). Pack data: "units" UNT3 (PackBuilder D2kUnits.WriteCapture).
//
// Not ported (SimAbort with a log line): capturing an actor whose capture or owner change the pack marks as
// unsupported (TransformOnCapture: husks; StoresPlayerResources; DockHost; Cargo; Carryall), a runtime-built
// actor whose Capturable waits for its make animation (!build-incomplete), Captures with sabotage / conditions
// (PackBuilder refuses them).
#include <stdio.h>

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
        const bool targetIsValid = w.TargetValidFor(CheckTarget());
        useLastVisibleTarget_ = targetIsHiddenActor || !targetIsValid;
        const bool noTarget = useLastVisibleTarget_ && !w.TargetValidFor(lastVisibleTarget_);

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

// ------------------------------------------------------------------ CaptureActor (Enter)

class CaptureActorActivity : public Activity
{
public:
    CaptureActorActivity(const SimTarget& target)
        : target_(target), lastVisibleTarget_(SimTarget::Invalid()), useLastVisibleTarget_(false), lastState_(APPROACHING),
          cooldown_(true), enterActor_(-1)
    {
        childHasPriority_ = false;
    }
    const char* Name() const { return "CaptureActor"; }

    void Cancel(SimWorld& w, SimActor& self, bool keepQueue = false)
    {
        w.CancelCapture(self, enterActor_);
        Activity::Cancel(w, self, keepQueue);
    }

protected:
    void OnLastRun(SimWorld& w, SimActor& self) { w.CancelCapture(self, enterActor_); }

    bool Tick(SimWorld& w, SimActor& self)
    {
        // Enter.Tick: update our view of the target
        bool targetIsHiddenActor;
        target_ = w.RecalculateTarget(target_, self.ownerIndex, &targetIsHiddenActor);
        if (!targetIsHiddenActor && target_.type == SimTarget::ACTOR && w.TargetValid(target_))
            lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_)); // Target.FromTargetPositions

        useLastVisibleTarget_ = targetIsHiddenActor || !w.TargetValidFor(target_);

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

    SimTarget target_;
    SimTarget lastVisibleTarget_;
    bool useLastVisibleTarget_;
    int lastState_;
    MoveCooldown cooldown_;
    int enterActor_; // CaptureActor.enterActor (its CaptureManager: the UNT3 record)
};

// ------------------------------------------------------------------ CaptureManager

// CaptureManager.capturableTypes: the union of the enabled Capturable traits.
uint32_t SimWorld::CapturableTypes(const Actor& t) const
{
    const UnitInfo& u = UnitOf(t);
    uint32_t types = 0;
    for (size_t i = 0; i < u.capturables.size(); ++i)
    {
        if (u.capturables[i].buildIncomplete && t.tmpl >= 0)
        {
            // RequiresCondition !build-incomplete: a runtime building's WithMakeAnimation is not modelled
            LogLine("simworld: capture of a runtime-built %s (Capturable waits for build-incomplete, not ported)", t.type.c_str());
            SimAbort();
        }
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
    a.generation++;
    // INotifyOwnerChanged: Power (PowerManager.RemoveActor / UpdateActor: the World.Add below does it, the actor being
    // out of the world now), RallyPoint.ResetPath, AutoTarget.SetStance (the new owner's initial stance),
    // FrozenUnderFog (RefreshState of the old owner's frozen actor), ProvidesPrerequisite / ProductionQueue /
    // Health / Refinery / ... (player trait lookups: the native world asks the owner each time).
    const EcoInfo& e = EcoOf(a);
    a.rallyPath.clear();
    for (size_t k = 0; k < e.rallyPath.size(); ++k)
        a.rallyPath.push_back(a.cell + e.rallyPath[k]);
    if (CombatOf(a).hasAutoTarget)
    {
        // AutoTarget.OnOwnerChanged: SetStance(InitialStanceAI or InitialStance) -- not ported for a captured unit / defense
        LogLine("simworld: owner change of %s with AutoTarget (not ported)", a.type.c_str());
        SimAbort();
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

bool SimWorld::CanCapture(const Actor& captor, const Actor& t) const
{
    if (captor.eco < 0 || UnitOf(captor).captures.empty() || !t.inWorld || t.isDead || t.eco < 0 || UnitOf(t).captureUnsupported)
        return false;
    for (size_t i = 0; i < UnitOf(t).capturables.size(); ++i)
        if (UnitOf(t).capturables[i].buildIncomplete && t.tmpl >= 0)
            return false; // not ported (CapturableTypes would abort)
    return CaptureCanTarget(captor, t);
}

} // namespace openra_port
