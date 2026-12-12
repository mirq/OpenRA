// engine/activity.cpp -- see activity.h. Functions cite their C# source.
#include "activity.h"

#include "ecoact.h"
#include "movestep.h"
#include "simworld.h"

namespace openra_port {

namespace {
inline int32_t WMul(int32_t a, int32_t b) { return int32_t(uint32_t(a) * uint32_t(b)); }
inline int32_t WAdd(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }
inline int32_t WSub(int32_t a, int32_t b) { return int32_t(uint32_t(a) - uint32_t(b)); }
inline int32_t AbsI(int32_t v) { return v < 0 ? -v : v; }

// Util.BetweenCells
WPos BetweenCells(CPos a, CPos b) { return WPos::Lerp(CenterOfCell(a), CenterOfCell(b), 1, 2); }

// WVec / 2 (component-wise C# int division)
WVec Half(const WVec& v) { return WVec::Make(v.x / 2, v.y / 2, v.z / 2); }
WVec AddV(const WVec& a, const WVec& b) { return WVec::Make(WAdd(a.x, b.x), WAdd(a.y, b.y), WAdd(a.z, b.z)); }
} // namespace

// ---------------------------------------------------------------- Activity.cs

Activity::Activity()
    : mark(false), isInterruptible_(true), childHasPriority_(true), state_(ACT_QUEUED), child_(NULL), next_(NULL),
      finishing_(false), firstRunCompleted_(false), lastRun_(false)
{
}

Activity* Activity::SkipDone(Activity* first)
{
    while (first != NULL && first->state_ == ACT_DONE)
        first = first->next_;
    return first;
}

Activity* Activity::TickOuter(SimWorld& w, SimActor& self)
{
    if (state_ == ACT_QUEUED)
    {
        OnFirstRun(w, self);
        firstRunCompleted_ = true;
        state_ = ACT_ACTIVE;
    }

    if (childHasPriority_)
    {
        lastRun_ = TickChild(w, self) && (finishing_ || Tick(w, self));
        finishing_ |= lastRun_;
    }
    else
        lastRun_ = Tick(w, self);

    // Avoid a single tick delay if the child activity was just queued.
    Activity* ca = ChildActivity();
    if (ca != NULL && ca->state_ == ACT_QUEUED)
    {
        if (childHasPriority_)
            lastRun_ = TickChild(w, self) && finishing_;
        else
            TickChild(w, self);
    }

    if (lastRun_)
    {
        state_ = ACT_DONE;
        OnLastRun(w, self);
        return NextActivity();
    }

    return this;
}

bool Activity::TickChild(SimWorld& w, SimActor& self)
{
    child_ = RunActivity(w, self, ChildActivity());
    return ChildActivity() == NULL;
}

void Activity::Cancel(SimWorld& w, SimActor& self, bool keepQueue)
{
    if (!keepQueue)
        next_ = NULL;

    if (!isInterruptible_)
        return;

    Activity* ca = ChildActivity();
    if (ca != NULL)
        ca->Cancel(w, self);

    state_ = state_ == ACT_QUEUED ? ACT_DONE : ACT_CANCELING;
}

void Activity::Queue(Activity* activity)
{
    Activity* it = this;
    while (it->next_ != NULL)
        it = it->next_;
    it->next_ = activity;
}

void Activity::QueueChild(Activity* activity)
{
    if (child_ != NULL)
        child_->Queue(activity);
    else
        child_ = activity;
}

// ActivityUtils.RunActivity
Activity* RunActivity(SimWorld& w, SimActor& self, Activity* act)
{
    if (act == NULL)
        return act;
    do
    {
        Activity* prev = act;
        act = act->TickOuter(w, self);
        if (act == prev)
            break;
    } while (act != NULL);
    return act;
}

// ---------------------------------------------------------------- Turn.cs

bool TurnActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;
    if (self.mobileType >= 0 && SimWorld::MobilePaused(self))
        return false;
    if (desired_.angle == self.facing)
        return true;
    self.facing = TickFacing(WAngle::Make(self.facing), desired_, w.TurnSpeed(self)).angle;
    return false;
}

// ---------------------------------------------------------------- Move.cs

MoveActivity2::MoveActivity2(CPos destination, int nearEnoughCells, bool evaluateNearestMovableCell)
    : pathValid(false), carryoverProgress(0), lastMovePartCompletedTick(0), provider_(NULL), hasDestination_(true),
      destination_(destination), nearEnoughCells_(nearEnoughCells), evaluateNearestMovableCell_(evaluateNearestMovableCell),
      alreadyAtDestination_(false), hadNoPath_(false), hasWaited_(false), waitTicksRemaining_(0)
{
}

MoveActivity2::MoveActivity2(MovePathProvider* provider)
    : pathValid(false), carryoverProgress(0), lastMovePartCompletedTick(0), provider_(provider), hasDestination_(false),
      destination_(CPos::Make(0, 0, 0)), nearEnoughCells_(0), evaluateNearestMovableCell_(false),
      alreadyAtDestination_(false), hadNoPath_(false), hasWaited_(false), waitTicksRemaining_(0)
{
}

// Move.EvalPath: getPath(check), then TakeWhile(a => a != mobile.ToCell).
bool MoveActivity2::EvalPath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* out)
{
    std::vector<CPos> raw;
    bool already = false;
    if (provider_ != NULL)
        already = provider_->CalculatePath(w, self, check, &raw);
    else if (!hasDestination_)
        already = false;
    else if (self.toCell.bits == destination_.bits)
        already = true;
    else
        raw = w.FindPathToTargetCell(self, self.toCell, destination_, check, true); // ignoreActor null, lane bias on

    out->clear();
    for (size_t i = 0; i < raw.size() && raw[i].bits != self.toCell.bits; ++i)
        out->push_back(raw[i]);
    return already;
}

void MoveActivity2::OnFirstRun(SimWorld& w, SimActor& self)
{
    self.moveResult = SimWorld::MOVE_INPROGRESS;

    if (evaluateNearestMovableCell_ && hasDestination_)
    {
        const CPos movable = w.NearestMoveableCell(self, destination_);
        hasDestination_ = w.CanEnterCell(self, movable, BLOCK_IMMOVABLE);
        destination_ = movable;
    }

    static const BlockedByActor kPathSearchOrder[4] = { BLOCK_ALL, BLOCK_STATIONARY, BLOCK_IMMOVABLE, BLOCK_NONE };
    for (int c = 0; c < 4; ++c)
    {
        alreadyAtDestination_ = EvalPath(w, self, kPathSearchOrder[c], &path);
        pathValid = true;
        if (alreadyAtDestination_ || !path.empty())
            return;
    }
}

void MoveActivity2::OnLastRun(SimWorld& w, SimActor& self)
{
    (void)w;
    (void)self;
    path.clear();
    pathValid = false;
}

void MoveActivity2::Cancel(SimWorld& w, SimActor& self, bool keepQueue)
{
    // Move.Cancel(self, keepQueue, forceClearPath = false)
    if (pathValid && w.MobileCanStayInCell(self.toCell))
        path.clear();
    Activity::Cancel(w, self, keepQueue);
}

void MoveActivity2::CancelForceClearPath(SimWorld& w, SimActor& self)
{
    if (pathValid)
        path.clear();
    Activity::Cancel(w, self, false);
}

bool MoveActivity2::UnblockDestination(SimWorld& w, SimActor& self, CPos* cell, int* subCell)
{
    CPos adjacent;
    if (!w.GetAdjacentEnterableCell(self, &adjacent))
        return false;
    *cell = adjacent;
    *subCell = w.GetAvailableSubCell(self, adjacent, self.fromSub, BLOCK_ALL);
    return true;
}

bool MoveActivity2::Tick(SimWorld& w, SimActor& self)
{
    self.turnToMove = false;

    if (IsCanceling() && w.MobileCanStayInCell(self.toCell))
    {
        path.clear();
        self.moveResult = SimWorld::MOVE_CANCELED;
        return true;
    }

    if (SimWorld::MobilePaused(self)) // mobile.IsTraitPaused (sandworm.script while "eating"; "notmobile": carried / locked)
        return false;

    if (alreadyAtDestination_)
    {
        self.moveResult = SimWorld::MOVE_REACHED;
        return true;
    }

    if (hasDestination_ && destination_.bits == self.toCell.bits)
    {
        self.moveResult = hadNoPath_ ? SimWorld::MOVE_BLOCKED : SimWorld::MOVE_REACHED;
        return true;
    }

    CPos nextCell = CPos::Make(0, 0, 0);
    int nextSub = 0;
    bool haveNext = false;
    bool shouldTryAgain = false;
    if (!path.empty())
    {
        destination_ = path[0];
        hasDestination_ = true;
        haveNext = PopPath(w, self, &nextCell, &nextSub, &shouldTryAgain);
    }
    else if (self.isBlocking)
    {
        haveNext = UnblockDestination(w, self, &nextCell, &nextSub);
        shouldTryAgain = haveNext;
    }
    else
    {
        hadNoPath_ = true;
        destination_ = self.toCell;
        hasDestination_ = true;
        return false;
    }

    if (!haveNext)
    {
        if (!shouldTryAgain)
        {
            self.moveResult = SimWorld::MOVE_BLOCKED;
            return true;
        }
        return false;
    }

    const WAngle facing = WAngle::Make(self.facing);
    const WAngle firstFacing = FacingBetween(self.fromCell, nextCell, facing);
    if (firstFacing.angle != facing.angle) // !TurnsWhileMoving (checked by PackBuilder)
    {
        path.push_back(nextCell);
        QueueChild(w.Own(self, new TurnActivity(firstFacing)));
        self.turnToMove = true;
        return false;
    }

    w.SetLocation(self, self.fromCell, self.fromSub, nextCell, nextSub);

    const WPos from = WPos::Add(CenterOfCell(self.fromCell), w.OffsetOfSubCell(self.fromSub));
    const WPos to = WPos::Add(BetweenCells(self.fromCell, self.toCell),
                              Half(AddV(w.OffsetOfSubCell(self.fromSub), w.OffsetOfSubCell(self.toSub))));
    QueueChild(w.Own(self, new MovePartActivity(this, true, from, to, facing, firstFacing, carryoverProgress, false)));
    carryoverProgress = 0;
    return false;
}

// Move.PopPath. Returns whether a next cell was produced (C# Next != null).
bool MoveActivity2::PopPath(SimWorld& w, SimActor& self, CPos* cell, int* subCell, bool* shouldTryAgain)
{
    *shouldTryAgain = false;
    if (path.empty())
        return false;

    const CPos nextCell = path.back();

    // Something else might have moved us, so the path is no longer valid.
    if (AbsI(self.toCell.X() - nextCell.X()) >= 2 || AbsI(self.toCell.Y() - nextCell.Y()) >= 2)
    {
        alreadyAtDestination_ = EvalPath(w, self, BLOCK_IMMOVABLE, &path);
        return false;
    }

    // shortcut: no temporary blockers in the supported rules (World.ContainsTemporaryBlocker).
    if (!w.CanEnterCell(self, nextCell, BLOCK_ALL))
    {
        // Are we close enough?
        const int cellRange = nearEnoughCells_;
        const CVec d = CPosDiff(self.toCell, destination_);
        if (d.x * d.x + d.y * d.y <= cellRange * cellRange && w.MobileCanStayInCell(self.toCell))
        {
            if (path.size() < 2)
            {
                path.clear();
                return false;
            }

            const CVec bd = CPosDiff(nextCell, destination_);
            const int blockerDistSq = bd.x * bd.x + bd.y * bd.y;
            bool nudgeOrRepath = false;
            for (int i = 0; i < 8 && !nudgeOrRepath; ++i)
            {
                const CPos c = nextCell + kCVecDirections[i];
                const CVec cd = CPosDiff(c, destination_);
                if (c.bits != self.cell.bits && cd.x * cd.x + cd.y * cd.y <= blockerDistSq && w.CanEnterCell(self, c, BLOCK_ALL))
                    nudgeOrRepath = true;
            }
            if (!nudgeOrRepath)
            {
                path.clear();
                return false;
            }
        }

        // There is no point in waiting for the other actor to move if it is incapable of moving.
        if (!w.CanEnterCell(self, nextCell, BLOCK_IMMOVABLE))
        {
            alreadyAtDestination_ = EvalPath(w, self, BLOCK_IMMOVABLE, &path);
            return false;
        }

        // See if they will move
        w.NotifyBlocker(self, nextCell);

        if (!hasWaited_)
        {
            waitTicksRemaining_ = w.WaitAverage(self);
            hasWaited_ = true;
            *shouldTryAgain = true;
            return false;
        }

        if (--waitTicksRemaining_ >= 0)
        {
            *shouldTryAgain = true;
            return false;
        }

        hasWaited_ = false;

        // If the blocking actors are already leaving, wait a little longer instead of repathing
        if (w.CellIsEvacuating(nextCell))
        {
            *shouldTryAgain = true;
            return false;
        }

        // Calculate a new path (without our own influence)
        w.RemoveMobileInfluence(self);
        std::vector<CPos> newPath;
        EvalPath(w, self, BLOCK_ALL, &newPath);
        w.AddMobileInfluence(self);
        if (!newPath.empty())
        {
            path = newPath;
            const CPos newCell = path.back();
            path.pop_back();
            *cell = newCell;
            *subCell = w.GetAvailableSubCell(self, nextCell, self.fromSub, BLOCK_ALL);
            *shouldTryAgain = true;
            return true;
        }
        else if (self.isBlocking)
        {
            if (UnblockDestination(w, self, cell, subCell))
            {
                *shouldTryAgain = true;
                return true;
            }
        }

        return false;
    }

    hasWaited_ = false;
    path.pop_back();
    *cell = nextCell;
    *subCell = w.GetAvailableSubCell(self, nextCell, self.fromSub, BLOCK_ALL);
    *shouldTryAgain = true;
    return true;
}

// ---------------------------------------------------------------- Move.MovePart

MovePartActivity::MovePartActivity(MoveActivity2* move, bool firstHalf, WPos from, WPos to, WAngle fromFacing,
                                   WAngle toFacing, int carryoverProgress, bool shouldArc)
    : move_(move), firstHalf_(firstHalf), from_(from), to_(to), fromFacing_(fromFacing), toFacing_(toFacing),
      enableArc_(false), arcCenter_(WPos::Make(0, 0, 0)), arcFromLength_(0), arcToLength_(0),
      arcFromAngle_(WAngle::Make(0)), arcToAngle_(WAngle::Make(0)), distance_(WPos::Diff(to, from).Length()),
      progress_(carryoverProgress)
{
    isInterruptible_ = false; // See comments in Move.Cancel()

    if (shouldArc)
    {
        const WVec u = RotateYaw(WVec::Make(1024, 0, 0), fromFacing);
        const WVec v = RotateYaw(WVec::Make(1024, 0, 0), toFacing);
        if (WMul(v.x, u.y) != WMul(v.y, u.x))
        {
            const WVec wv = WPos::Diff(from, to);
            const int32_t s = WMul(WSub(WMul(v.y, wv.x), WMul(v.x, wv.y)), 1024) / WSub(WMul(v.x, u.y), WMul(v.y, u.x));
            const int32_t x = WAdd(from.x, WMul(s, u.x) / 1024);
            const int32_t y = WAdd(from.y, WMul(s, u.y) / 1024);
            arcCenter_ = WPos::Make(x, y, 0);
            const WVec cf = WPos::Diff(arcCenter_, from);
            const WVec ct = WPos::Diff(arcCenter_, to);
            arcFromLength_ = cf.HorizontalLength();
            arcFromAngle_ = cf.Yaw();
            arcToLength_ = ct.HorizontalLength();
            arcToAngle_ = ct.Yaw();
            enableArc_ = true;
        }
    }
}

bool MovePartActivity::Tick(SimWorld& w, SimActor& self)
{
    // Only move by a full speed step if we didn't already move this tick.
    if (move_->lastMovePartCompletedTick < w.WorldTick())
        progress_ = WAdd(progress_, w.MovementSpeedForCell(self, self.toCell));

    if (progress_ >= distance_)
    {
        w.SetCenterPosition(self, to_); // flat terrain: no ramp offset
        self.facing = toFacing_.angle;  // !TurnsWhileMoving
        move_->lastMovePartCompletedTick = w.WorldTick();
        Queue(OnComplete(w, self));
        return true;
    }

    WPos pos;
    if (enableArc_)
    {
        const WAngle angle = WAngle::Lerp(arcFromAngle_, arcToAngle_, progress_, distance_);
        const int32_t length = WAdd(arcFromLength_, WMul(WSub(arcToLength_, arcFromLength_), progress_) / distance_);
        const int32_t height = WAdd(from_.z, WMul(WSub(to_.z, from_.z), progress_) / distance_);
        pos = WPos::Add(arcCenter_, RotateYaw(WVec::Make(0, length, height), angle));
    }
    else
        pos = WPos::Lerp(from_, to_, progress_, distance_);

    w.SetCenterPosition(self, pos);
    self.facing = WAngle::Lerp(fromFacing_, toFacing_, progress_, distance_).angle;
    return false;
}

// MoveFirstHalf.IsTurn
bool MovePartActivity::IsTurn(SimWorld& w, SimActor& self, CPos nextCell) const
{
    if (w.AlwaysTurnInPlace(self))
        return false;
    const WAngle facing = WAngle::Make(self.facing);
    const WAngle nextFacing = FacingBetween(nextCell, self.toCell, facing);
    const WAngle currentFacing = FacingBetween(self.toCell, self.fromCell, facing);
    const int32_t delta = (nextFacing - currentFacing).angle;
    return delta != 0 && (delta < 384 || delta > 640);
}

Activity* MovePartActivity::OnComplete(SimWorld& w, SimActor& self)
{
    if (!firstHalf_)
    {
        // MoveSecondHalf.OnComplete
        w.SetPosition(self, self.toCell, SimWorld::SUBCELL_ANY);
        move_->carryoverProgress = WSub(progress_, distance_);
        return NULL;
    }

    // MoveFirstHalf.OnComplete
    const WVec fromSubcellOffset = w.OffsetOfSubCell(self.fromSub);
    const WVec toSubcellOffset = w.OffsetOfSubCell(self.toSub);
    const WAngle facing = WAngle::Make(self.facing);

    CPos nextCell;
    int nextSub;
    bool again;
    if (move_->PopPath(w, self, &nextCell, &nextSub, &again))
    {
        if (!SimWorld::MobilePaused(self) && IsTurn(w, self, nextCell))
        {
            const WVec nextSubcellOffset = w.OffsetOfSubCell(nextSub);
            Activity* ret = w.Own(self, new MovePartActivity(
                move_, true,
                WPos::Add(BetweenCells(self.fromCell, self.toCell), Half(AddV(fromSubcellOffset, toSubcellOffset))),
                WPos::Add(BetweenCells(self.toCell, nextCell), Half(AddV(toSubcellOffset, nextSubcellOffset))),
                facing, FacingBetween(self.toCell, nextCell, facing), WSub(progress_, distance_), true));
            w.MobileCrush(self, true); // Mobile.FinishedMoving: crush what lies in ToCell
            w.SetLocation(self, self.toCell, self.toSub, nextCell, nextSub);
            return ret;
        }

        move_->path.push_back(nextCell);
    }

    Activity* ret2 = w.Own(self, new MovePartActivity(
        move_, false,
        WPos::Add(BetweenCells(self.fromCell, self.toCell), Half(AddV(fromSubcellOffset, toSubcellOffset))),
        WPos::Add(CenterOfCell(self.toCell), toSubcellOffset),
        facing, facing, WSub(progress_, distance_), false));
    w.MobileCrush(self, false); // Mobile.EnteringCell: warn what lies in ToCell
    w.SetLocation(self, self.toCell, self.toSub, self.toCell, self.toSub);
    return ret2;
}

// ---------------------------------------------------------------- MoveAdjacentTo / MoveWithinRange

MoveWithinRangeActivity::MoveWithinRangeActivity(SimWorld& w, SimActor& self, const SimTarget& target, int minRange,
                                                 int maxRange, WPos initialTargetPosition)
    : target_(target), lastVisibleTarget_(SimTarget::Invalid()), lastVisibleTargetLocation_(CPos::Make(0, 0, 0)),
      useLastVisibleTarget_(false), minRange_(minRange), maxRange_(maxRange), minCells_(minRange / 1024),
      maxCells_((maxRange + 1023) / 1024), searchCellsTick_(-1)
{
    childHasPriority_ = false;
    // The target may become hidden between the initial order request and the first tick (C#)
    if ((target.type == SimTarget::ACTOR && w.TargetValid(target) && w.CanBeViewedByPlayer(w.Actors()[size_t(target.actor)], self.ownerIndex)) ||
        target.type == SimTarget::FROZEN || target.type == SimTarget::TERRAIN)
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target));
        lastVisibleTargetLocation_ = CellContaining(w.TargetCenter(target));
    }
    else
    {
        lastVisibleTarget_ = SimTarget::FromPos(initialTargetPosition);
        lastVisibleTargetLocation_ = CellContaining(initialTargetPosition);
    }
}

bool MoveWithinRangeActivity::AtCorrectRange(SimWorld& w, WPos origin) const
{
    const SimTarget t = CheckTarget();
    return w.TargetInRange(t, origin, maxRange_) && !w.TargetInRange(t, origin, minRange_);
}

bool MoveWithinRangeActivity::ShouldStop(SimWorld& w, SimActor& self) const
{
    // HACK (C#): This works around the pathfinder not returning the shortest path
    return AtCorrectRange(w, self.pos) && w.CanInteractWithGroundLayer(self) && w.MobileCanStayInCell(self.cell);
}

bool MoveWithinRangeActivity::ShouldRepath(SimWorld& w, SimActor& self, CPos targetLocation) const
{
    return lastVisibleTargetLocation_.bits != targetLocation.bits &&
        (!AtCorrectRange(w, self.pos) || !w.CanInteractWithGroundLayer(self) || !w.MobileCanStayInCell(self.cell));
}

bool MoveWithinRangeActivity::CalculatePath(SimWorld& w, SimActor& self, BlockedByActor check, std::vector<CPos>* path)
{
    path->clear();
    if (lastVisibleTargetLocation_.bits == self.cell.bits)
        return true;

    // PERF (C#): candidate cells don't change within a tick.
    if (searchCellsTick_ != w.WorldTick())
    {
        searchCellsTick_ = w.WorldTick();
        searchCells_.clear();
        std::vector<CPos> annulus;
        w.FindTilesInAnnulus(lastVisibleTargetLocation_, minCells_, maxCells_, &annulus);
        for (size_t i = 0; i < annulus.size(); ++i)
        {
            const CPos c = annulus[i];
            if (w.MobileCanStayInCell(c) && w.CanEnterCell(self, c, BLOCK_ALL) &&
                AtCorrectRange(w, WPos::Add(CenterOfCell(c), w.OffsetOfSubCell(self.fromSub))))
                searchCells_.push_back(c);
        }
    }

    if (searchCells_.empty())
        return false;

    *path = w.FindPathToTargetCells(self, self.cell, searchCells_, check);
    return false;
}

void MoveWithinRangeActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    QueueChild(w.Own(self, new MoveActivity2(this)));
}

bool MoveWithinRangeActivity::Tick(SimWorld& w, SimActor& self)
{
    const CPos oldTargetLocation = lastVisibleTargetLocation_;
    bool targetIsHiddenActor;
    target_ = w.RecalculateTarget(target_, self.ownerIndex, &targetIsHiddenActor);
    if (!targetIsHiddenActor && w.TargetValid(target_) && target_.type == SimTarget::ACTOR)
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_)); // FromTargetPositions: one position
        lastVisibleTargetLocation_ = CellContaining(w.TargetCenter(target_));
    }

    // `Target` still reads the previous tick's useLastVisibleTarget here.
    const bool targetIsValid = w.TargetValidFor(CheckTarget(), self.index);
    useLastVisibleTarget_ = targetIsHiddenActor || !targetIsValid;
    const bool noTarget = useLastVisibleTarget_ && !w.TargetValidFor(lastVisibleTarget_, self.index);

    if (ShouldStop(w, self) || noTarget)
        Cancel(w, self, true);
    else if (!IsCanceling() && targetIsValid && ShouldRepath(w, self, oldTargetLocation))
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

// ---------------------------------------------------------------- Attack.cs

AttackActivity::AttackActivity(SimWorld& w, SimActor& self, const SimTarget& target, bool allowMovement, bool forceAttack)
    : target_(target), lastVisibleTarget_(SimTarget::Invalid()), lastOwner_(-1), lastTypes_(0), lastVisibleMaximumRange_(0), useLastVisibleTarget_(false),
      allowMove_(allowMovement && self.mobileType >= 0), forceAttack_(forceAttack), minRange_(0), maxRange_(0),
      attackStatus_(UNABLE), swallow_(w.IsSwallowAttack(self)), wasMoving_(false), hasRunCooldown_(false), cooldownTicks_(0)
{
    childHasPriority_ = false;
    // The target may become hidden between the initial order request and the first tick (C#)
    if ((target.type == SimTarget::ACTOR && w.TargetValid(target) && w.CanBeViewedByPlayer(w.Actors()[size_t(target.actor)], self.ownerIndex)) ||
        target.type == SimTarget::FROZEN || target.type == SimTarget::TERRAIN)
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target));
        lastVisibleMaximumRange_ = w.MaxRangeVersusTarget(self, target);
        w.TargetOwnerTypes(target, &lastOwner_, &lastTypes_);
    }
}

// MoveCooldownHelper.Tick: false = null (carry on), true = *result holds the return value.
bool AttackActivity::MoveCooldownTick(SimWorld& w, SimActor& self, bool targetIsHiddenActor, bool* result)
{
    if (!wasMoving_)
        return false;

    if (!hasRunCooldown_)
    {
        if (targetIsHiddenActor)
        {
            *result = true;
            return true;
        }

        if (self.mobileType < 0 || self.moveResult == SimWorld::MOVE_CANCELED || self.moveResult == SimWorld::MOVE_REACHED)
        {
            wasMoving_ = false;
            return false;
        }

        // RetryIfDestinationBlocked is false for Attack.
        if (self.moveResult == SimWorld::MOVE_BLOCKED)
        {
            *result = true;
            return true;
        }

        hasRunCooldown_ = true;
        cooldownTicks_ = w.SharedRandom().Next(20, 31);
        *result = false;
        return true;
    }
    else if (self.isBlocking)
        return false;
    else
    {
        if (cooldownTicks_ > 0)
            cooldownTicks_--;
        if (cooldownTicks_ <= 0)
        {
            hasRunCooldown_ = false;
            wasMoving_ = false;
        }
        *result = false;
        return true;
    }
}

bool AttackActivity::Tick(SimWorld& w, SimActor& self)
{
    if (!IsCanceling() && !w.ArmamentValidFor(self, target_, forceAttack_))
        Cancel(w, self, true);

    if (!TickChild(w, self))
        return false;

    if (IsCanceling())
        return true;

    bool targetIsHiddenActor = false;
    // SwallowTarget.RecalculateTarget: worms ignore visibility.
    if (!swallow_)
        target_ = w.RecalculateTarget(target_, self.ownerIndex, &targetIsHiddenActor);
    if (!targetIsHiddenActor && w.TargetValid(target_) && target_.type == SimTarget::ACTOR)
    {
        lastVisibleTarget_ = SimTarget::FromPos(w.TargetCenter(target_));
        lastVisibleMaximumRange_ = w.MaxRangeVersusTarget(self, target_);
        w.TargetOwnerTypes(target_, &lastOwner_, &lastTypes_);
    }

    useLastVisibleTarget_ = targetIsHiddenActor || !w.TargetValidFor(target_, self.index);

    bool result;
    if (MoveCooldownTick(w, self, targetIsHiddenActor, &result))
        return result;

    if (useLastVisibleTarget_ && !w.TargetValidFor(lastVisibleTarget_, self.index))
        return true;

    const WPos pos = self.pos;
    const SimTarget checkTarget = useLastVisibleTarget_ ? lastVisibleTarget_ : target_;

    if (useLastVisibleTarget_)
    {
        if (w.TargetInRange(checkTarget, pos, lastVisibleMaximumRange_) || !allowMove_ || lastVisibleMaximumRange_ == 0)
            return true;

        wasMoving_ = true;
        QueueChild(w.Own(self, new MoveWithinRangeActivity(w, self, target_, 0, lastVisibleMaximumRange_, w.TargetCenter(checkTarget))));
        return false;
    }

    attackStatus_ = UNABLE;
    const int status = TickAttack(w, self); // one AttackFrontal
    w.SetAiming(self, status == ATTACKING || status == NEEDS_TURN);

    if (attackStatus_ >= NEEDS_TURN)
        return false;

    return true;
}

void AttackActivity::OnLastRun(SimWorld& w, SimActor& self)
{
    w.SetAiming(self, false);
}

// Attack.StanceChanged: cancel non-forced targets when switching to a more restrictive stance if they are no longer
// valid for auto-targeting (lastVisibleTarget invalid: it could never be seen, drop it too).
void AttackActivity::StanceChanged(SimWorld& w, SimActor& self, int oldStance, int newStance)
{
    if (newStance > oldStance || forceAttack_)
        return;
    if (!w.TargetValidFor(lastVisibleTarget_, self.index) || !w.HasValidTargetPriority(self, lastOwner_, lastTypes_))
        target_ = SimTarget::Invalid();
}

int AttackActivity::TickAttack(SimWorld& w, SimActor& self)
{
    if (!w.TargetValidFor(target_, self.index))
        return UNABLE;

    // AttackRequiresEnteringCell (AttackSwallow)
    if (swallow_ && !w.SwallowCanEnter(self, target_.actor))
        return UNABLE;

    // !TargetFrozenActors && !forceAttack && frozen target: move within sight range to reveal it.
    if (!w.TargetsFrozenActors(self) && !forceAttack_ && target_.type == SimTarget::FROZEN)
    {
        if (!allowMove_)
            return UNABLE;
        attackStatus_ |= NEEDS_MOVE;
        wasMoving_ = true;
        QueueChild(w.Own(self, new MoveWithinRangeActivity(w, self, target_, 0, w.SightRange(self), w.TargetCenter(target_))));
        return NEEDS_MOVE;
    }

    // Drop the target once none of the weapons are effective against it.
    if (!w.ArmamentValidFor(self, target_, forceAttack_))
        return UNABLE;

    w.ChosenRanges(self, target_, forceAttack_, &minRange_, &maxRange_); // the chosen armaments: max MinRange, min MaxRange

    const WPos pos = self.pos;
    if (!w.TargetInRange(target_, pos, maxRange_) || (minRange_ != 0 && w.TargetInRange(target_, pos, minRange_)))
    {
        if (!allowMove_)
            return UNABLE;

        attackStatus_ |= NEEDS_MOVE;
        wasMoving_ = true;
        const SimTarget checkTarget = useLastVisibleTarget_ ? lastVisibleTarget_ : target_;
        QueueChild(w.Own(self, new MoveWithinRangeActivity(w, self, target_, minRange_, maxRange_, w.TargetCenter(checkTarget))));
        return NEEDS_MOVE;
    }

    if (!w.TargetInFiringArc(self, target_))
    {
        // Don't queue a Turn activity: Executing a child takes an additional tick during which the target may have moved again.
        const WVec d = WPos::Diff(w.AttackTargetPosition(self, target_), pos);
        self.facing = TickFacing(WAngle::Make(self.facing), d.Yaw(), w.TurnSpeed(self)).angle;

        if (!w.TargetInFiringArc(self, target_))
        {
            attackStatus_ |= NEEDS_TURN;
            return NEEDS_TURN;
        }
    }

    attackStatus_ |= ATTACKING;
    if (swallow_)
        w.SwallowDoAttack(self, target_); // SwallowTarget.DoAttack -> AttackSwallow.DoAttack
    else
        w.CheckFire(self, target_, forceAttack_, true); // DoAttack over the chosen armaments (AttackFrontal not paused)
    return ATTACKING;
}

// ---------------------------------------------------------------- plan P7

void DragActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (facing_ >= 0)
        QueueChild(w.Own(self, new TurnActivity(WAngle::Make(facing_))));
}

bool DragActivity::Tick(SimWorld& w, SimActor& self)
{
    const WPos pos = length_ > 1 ? WPos::Lerp(start_, end_, ticks_, length_ - 1) : end_;
    if (facing_ >= 0)
        w.SetCenterPosition(self, pos); // Mobile.SetCenterPosition
    else
        self.pos = pos; // Husk.SetCenterPosition (no UpdateMaps)
    return ++ticks_ >= length_;
}

void DragAndCrushActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (self.pos.z == 0) // self.IsAtGroundLevel()
        w.HuskCrush(self);
}

void NudgeActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (self.mobileType < 0)
        return;
    CPos cell;
    if (w.GetAdjacentCell(self, w.ActorAt(nudger_).cell, &cell))
        QueueChild(w.Own(self, new MoveActivity2(cell, 0, false)));
}

bool CallFuncActivity::Tick(SimWorld& w, SimActor& self)
{
    if (!released_)
    {
        released_ = true;
        if (noArgs_)
            w.ScriptCallLuaFunc(ref_);
        else
            w.ScriptCallFunc(ref_, self);
    }
    return true;
}

void CallFuncActivity::Cancel(SimWorld& w, SimActor& self, bool keepQueue)
{
    Activity::Cancel(w, self, keepQueue);
    if (noArgs_ && !released_)
    {
        released_ = true;
        w.ScriptReleaseRef(ref_); // CallLuaFunc.Dispose
    }
}

AttackMoveActivity::AttackMoveActivity(SimWorld& w, SimActor& self, int huntTarget)
    : huntTarget_(huntTarget), guardTarget_(SimTarget::Invalid()), guardRange_(-1), cell_(CPos::Make(0, 0, 0)), closeEnough_(0),
      evaluateNearest_(false), hasAttackMove_(w.HasAttackMove(self)), runningMoveActivity_(false), token_(false)
{
    childHasPriority_ = false;
}

AttackMoveActivity::AttackMoveActivity(SimWorld& w, SimActor& self, CPos cell, int closeEnough, bool evaluateNearestMovableCell)
    : huntTarget_(-1), guardTarget_(SimTarget::Invalid()), guardRange_(-1), cell_(cell), closeEnough_(closeEnough),
      evaluateNearest_(evaluateNearestMovableCell), hasAttackMove_(w.HasAttackMove(self)), runningMoveActivity_(false), token_(false)
{
    childHasPriority_ = false;
}

AttackMoveActivity::AttackMoveActivity(SimWorld& w, SimActor& self, const SimTarget& guardTarget, int guardRange)
    : huntTarget_(-1), guardTarget_(guardTarget), guardRange_(guardRange), cell_(CPos::Make(0, 0, 0)), closeEnough_(0),
      evaluateNearest_(false), hasAttackMove_(w.HasAttackMove(self)), runningMoveActivity_(false), token_(false)
{
    childHasPriority_ = false;
}

// Hunt's getMove: move.MoveWithinRange(Target.FromCell(self.World, targetActor.Location), WDist.FromCells(2));
// the cell move: mobile.MoveTo(cell, closeEnough, evaluateNearestMovableCell: true); the guard's:
// move.MoveFollow(self, target, WDist.Zero, range).
Activity* AttackMoveActivity::GetMove(SimWorld& w, SimActor& self)
{
    if (guardRange_ >= 0)
        return w.Own(self, new FollowActivity(w, self, guardTarget_, 0, guardRange_));
    if (huntTarget_ < 0)
        return w.Own(self, new MoveActivity2(cell_, closeEnough_, evaluateNearest_));
    const SimTarget t = SimTarget::FromPos(CenterOfCell(w.Actors()[size_t(huntTarget_)].cell));
    return w.Own(self, new MoveWithinRangeActivity(w, self, t, 0, 2 * 1024, w.TargetCenter(t)));
}

void AttackMoveActivity::OnFirstRun(SimWorld& w, SimActor& self)
{
    if (!hasAttackMove_)
    {
        QueueChild(GetMove(w, self));
        return;
    }
    self.attackMoveTokens++; // GrantCondition(AttackMoveCondition)
    token_ = true;
}

void AttackMoveActivity::OnLastRun(SimWorld& w, SimActor& self)
{
    (void)w;
    if (token_)
        self.attackMoveTokens--; // RevokeCondition
    token_ = false;
}

bool AttackMoveActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling() || !hasAttackMove_)
        return TickChild(w, self);

    // We are currently not attacking, so scan for new targets (C#).
    if (ChildActivity() == NULL || runningMoveActivity_)
    {
        const SimTarget target = w.ScanForTarget(self, w.AllowMove(self), true, !runningMoveActivity_);
        if (target.type != SimTarget::INVALID)
        {
            runningMoveActivity_ = false;
            Activity* ca = ChildActivity();
            if (ca != NULL)
                ca->Cancel(w, self);
            if (w.HasAttack(self)) // autoTarget.ActiveAttackBases: AttackFrontal.GetAttackActivity
                QueueChild(w.NewAttackActivity(self, target, w.AllowMove(self), false)); // GetAttackActivity(AttackMove)
        }

        if (ChildActivity() == NULL)
        {
            runningMoveActivity_ = true;
            QueueChild(GetMove(w, self));
        }
    }

    // If the move activity finished, we have reached our destination and there are no more enemies on our path.
    return TickChild(w, self) && runningMoveActivity_;
}

bool HuntActivity::Tick(SimWorld& w, SimActor& self)
{
    if (IsCanceling())
        return true;

    const int targetActor = w.HuntTarget(self); // targets.ClosestToWithPathFrom(self)
    if (targetActor < 0)
        return false;

    // We want to keep 2 cells of distance from the target to prevent the pathfinder from thinking the target position is blocked (C#).
    QueueChild(w.Own(self, new AttackMoveActivity(w, self, targetActor)));
    QueueChild(w.Own(self, new WaitActivity(25, true)));
    return false;
}

} // namespace openra_port
