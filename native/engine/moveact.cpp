// engine/moveact.cpp -- see moveact.h. Functions cite their C# source (Move.cs unless noted).
#include "moveact.h"

#include "hpf.h"

#include <stdarg.h>
#include "movestep.h"
#include "densegraph.h"

namespace openra_port {

namespace {
// The fixtures log Move's branch events; the game passes no trace file.
void TraceLine(FILE* f, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void TraceLine(FILE* f, const char* fmt, ...)
{
    if (!f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
}
}

namespace {
inline int32_t AbsI32(int32_t v) { return v < 0 ? -v : v; }
inline int32_t WMul(int32_t a, int32_t b) { return int32_t(uint32_t(a) * uint32_t(b)); }
inline int32_t WAdd(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }
inline int32_t WSub(int32_t a, int32_t b) { return int32_t(uint32_t(a) - uint32_t(b)); }
}

// WVec.Rotate(WRot.FromYaw(yaw)): the quaternion has x == y == 0 (roll == pitch == 0).
WVec RotateYaw(const WVec& v, WAngle yaw)
{
    const int64_t cr = WAngle::Make(0).Cos(), sr = WAngle::Make(0).Sin();
    const int64_t cp = cr, sp = sr;
    const WAngle qy = WAngle::Make(-yaw.angle / 2); // C# int division truncates toward zero
    const int64_t cy = qy.Cos(), sy = qy.Sin();
    const int32_t x = int32_t((sr * cp * cy - cr * sp * sy) / 1048576);
    const int32_t y = int32_t((cr * sp * cy + sr * cp * sy) / 1048576);
    const int32_t z = int32_t((cr * cp * sy - sr * sp * cy) / 1048576);
    const int32_t w = int32_t((cr * cp * cy + sr * sp * sy) / 1048576);

    const int32_t lsq = WAdd(WAdd(WMul(x, x), WMul(y, y)), WAdd(WMul(z, z), WMul(w, w)));
    const int32_t m11 = WSub(lsq, WMul(2, WAdd(WMul(y, y), WMul(z, z))));
    const int32_t m12 = WMul(2, WAdd(WMul(x, y), WMul(z, w)));
    const int32_t m13 = WMul(2, WSub(WMul(x, z), WMul(y, w)));
    const int32_t m21 = WMul(2, WSub(WMul(x, y), WMul(z, w)));
    const int32_t m22 = WSub(lsq, WMul(2, WAdd(WMul(x, x), WMul(z, z))));
    const int32_t m23 = WMul(2, WAdd(WMul(y, z), WMul(x, w)));
    const int32_t m31 = WMul(2, WAdd(WMul(x, z), WMul(y, w)));
    const int32_t m32 = WMul(2, WSub(WMul(y, z), WMul(x, w)));
    const int32_t m33 = WSub(lsq, WMul(2, WAdd(WMul(x, x), WMul(y, y))));
    const int32_t m44 = lsq;

    const int64_t lx = v.x, ly = v.y, lz = v.z;
    return WVec::Make(int32_t((lx * m11 + ly * m21 + lz * m31) / m44),
                      int32_t((lx * m12 + ly * m22 + lz * m32) / m44),
                      int32_t((lx * m13 + ly * m23 + lz * m33) / m44));
}

// WRot.FromYaw(local).Rotate(WRot.FromYaw(outer)).Yaw: Turreted.WorldOrientation composes the turret's LocalOrientation with
// the body's by quaternion product (WRot.Rotate), whose integer rounding can land a unit or two off local + outer
// (and so on the other side of a quantization step). WRot.None operands return the other one exactly.
WAngle ComposeYaw(WAngle local, WAngle outer)
{
    if (local.angle == 0)
        return outer;
    if (outer.angle == 0)
        return local;
    // yaw-only quaternions: (0, 0, Sin(-yaw/2), Cos(-yaw/2)) (WRot constructor, cr = cp = 1024, sr = sp = 0)
    const WAngle ql = WAngle::Make(-local.angle / 2), qo = WAngle::Make(-outer.angle / 2);
    const int64_t zt = ql.Sin(), wt = ql.Cos(), zr = qo.Sin(), wr = qo.Cos();
    const int32_t rz = int32_t((wr * zt + zr * wt) / 1024);
    const int32_t rw = int32_t((wr * wt - zr * zt) / 1024);
    // QuaternionToEuler: yaw = -ArcTan(2 * (w * z), lsq - 2 * z * z)
    const int32_t lsq = rz * rz + rw * rw;
    const int32_t sycp = 2 * (rw * rz);
    const int32_t cycp = lsq - 2 * (rz * rz);
    return WAngle::Make(-WAngle::ArcTan(sycp, cycp).angle);
}

// WVec.Rotate(new WRot(roll, pitch, yaw)): the WRot constructor's quaternion, WRot.AsMatrix, WVec.Rotate (Missile).
WVec RotateEuler(const WVec& v, WAngle roll, WAngle pitch, WAngle yaw)
{
    const WAngle qr = WAngle::Make(-roll.angle / 2), qp = WAngle::Make(-pitch.angle / 2), qy = WAngle::Make(-yaw.angle / 2);
    const int64_t cr = qr.Cos(), sr = qr.Sin(), cp = qp.Cos(), sp = qp.Sin(), cy = qy.Cos(), sy = qy.Sin();
    const int32_t x = int32_t((sr * cp * cy - cr * sp * sy) / 1048576);
    const int32_t y = int32_t((cr * sp * cy + sr * cp * sy) / 1048576);
    const int32_t z = int32_t((cr * cp * sy - sr * sp * cy) / 1048576);
    const int32_t w = int32_t((cr * cp * cy + sr * sp * sy) / 1048576);

    const int32_t lsq = WAdd(WAdd(WMul(x, x), WMul(y, y)), WAdd(WMul(z, z), WMul(w, w)));
    const int32_t m11 = WSub(lsq, WMul(2, WAdd(WMul(y, y), WMul(z, z))));
    const int32_t m12 = WMul(2, WAdd(WMul(x, y), WMul(z, w)));
    const int32_t m13 = WMul(2, WSub(WMul(x, z), WMul(y, w)));
    const int32_t m21 = WMul(2, WSub(WMul(x, y), WMul(z, w)));
    const int32_t m22 = WSub(lsq, WMul(2, WAdd(WMul(x, x), WMul(z, z))));
    const int32_t m23 = WMul(2, WAdd(WMul(y, z), WMul(x, w)));
    const int32_t m31 = WMul(2, WAdd(WMul(x, z), WMul(y, w)));
    const int32_t m32 = WMul(2, WSub(WMul(y, z), WMul(x, w)));
    const int32_t m33 = WSub(lsq, WMul(2, WAdd(WMul(x, x), WMul(y, y))));
    const int32_t m44 = lsq;

    const int64_t lx = v.x, ly = v.y, lz = v.z;
    return WVec::Make(int32_t((lx * m11 + ly * m21 + lz * m31) / m44),
                      int32_t((lx * m12 + ly * m22 + lz * m32) / m44),
                      int32_t((lx * m13 + ly * m23 + lz * m33) / m44));
}

WPos MoveActivity::BetweenCells(CPos a, CPos b)
{
    return WPos::Lerp(CenterOfCell(a), CenterOfCell(b), 1, 2); // Util.BetweenCells
}

MoveActivity::MoveActivity(const std::vector<CPos>& path, WAngle facing, WAngle turnSpeed, bool turnsWhileMoving, int32_t speed)
    : destination_(path[0]), destinationSet_(false), fromCell_(path[0]), toCell_(path[0]), pos_(CenterOfCell(path[0])),
      facing_(facing), turnSpeed_(turnSpeed), turnTarget_(facing), turnsWhileMoving_(turnsWhileMoving), speed_(speed),
      carryover_(0), lastCompletedTick_(0), worldTick_(0), child_(CHILD_NONE), ctx_(NULL)
{
    for (size_t i = path.size(); i-- > 1;)
        path_.push_back(path[i]); // reversed: back() is the first cell to enter
}

// Blocked-branches form: `initialPath` is the C# FindPath order (target first). The cell the
// unit stands on (initialPath.back()) must equal path[0]'s cell of the plain ctor usage.
MoveActivity::MoveActivity(const std::vector<CPos>& initialPath, CPos from, WAngle facing, WAngle turnSpeed, int32_t speed, MoveWorldCtx* ctx)
    : destination_(initialPath[0]), destinationSet_(true),
      fromCell_(from), toCell_(from), pos_(CenterOfCell(from)),
      facing_(facing), turnSpeed_(turnSpeed), turnTarget_(facing), turnsWhileMoving_(false), speed_(speed),
      carryover_(0), lastCompletedTick_(0), worldTick_(0), child_(CHILD_NONE), ctx_(ctx)
{
    // C# order kept: path_.front() = destination (C# path[0]), path_.back() = next cell to enter
    path_ = initialPath;
    if (ctx_)
        ctx_->result = 0;
}

// MovePart constructor (arc set-up included).
void MoveActivity::MakePart(Part* p, bool firstHalf, WPos from, WPos to, WAngle fromFacing, WAngle toFacing,
                            int32_t carry, bool shouldArc)
{
    p->firstHalf = firstHalf;
    p->from = from;
    p->to = to;
    p->fromFacing = fromFacing;
    p->toFacing = toFacing;
    p->progress = carry;
    p->distance = WPos::Diff(to, from).Length();
    p->enableArc = false;
    p->arcCenter = WPos::Make(0, 0, 0);
    p->arcFromLength = p->arcToLength = 0;
    p->arcFromAngle = p->arcToAngle = WAngle::Make(0);

    if (shouldArc)
    {
        const WVec u = RotateYaw(WVec::Make(1024, 0, 0), fromFacing);
        const WVec v = RotateYaw(WVec::Make(1024, 0, 0), toFacing);
        if (WMul(v.x, u.y) != WMul(v.y, u.x))
        {
            const WVec w = WPos::Diff(from, to);
            const int32_t num = WMul(WSub(WMul(v.y, w.x), WMul(v.x, w.y)), 1024);
            const int32_t den = WSub(WMul(v.x, u.y), WMul(v.y, u.x));
            const int32_t s = num / den;
            const int32_t x = WAdd(from.x, WMul(s, u.x) / 1024);
            const int32_t y = WAdd(from.y, WMul(s, u.y) / 1024);
            p->arcCenter = WPos::Make(x, y, 0);
            const WVec cf = WPos::Diff(p->arcCenter, from);
            const WVec ct = WPos::Diff(p->arcCenter, to);
            p->arcFromLength = cf.HorizontalLength();
            p->arcFromAngle = cf.Yaw();
            p->arcToLength = ct.HorizontalLength();
            p->arcToAngle = ct.Yaw();
            p->enableArc = true;
        }
    }
}

// MovePart.Tick. *completed = true when the part finished this tick.
bool MoveActivity::PartTick(Part* p, bool* completed)
{
    *completed = false;
    if (lastCompletedTick_ < worldTick_)
    {
        // Util.ApplyPercentageModifiers(Speed, [terrain speed]): one percentage, truncated.
        const int32_t speed = ctx_ && ctx_->terrainSpeed
            ? int32_t(int64_t(ctx_->baseSpeed) *
                      ctx_->terrainSpeed[size_t(toCell_.Y()) * ctx_->cols + toCell_.X()] / 100)
            : speed_;
        p->progress = WAdd(p->progress, speed);
    }

    if (p->progress >= p->distance)
    {
        pos_ = p->to;
        facing_ = turnsWhileMoving_ ? TickFacing(facing_, p->toFacing, turnSpeed_) : p->toFacing;
        lastCompletedTick_ = worldTick_;
        *completed = true;
        return true;
    }

    if (p->enableArc)
    {
        const int64_t mul = p->progress, div = p->distance;
        const WAngle angle = WAngle::Lerp(p->arcFromAngle, p->arcToAngle, p->progress, p->distance);
        // int2.Lerp(int,int,int,int): a + (b - a) * mul / div (32-bit wrapping)
        const int32_t length = WAdd(p->arcFromLength, WMul(WSub(p->arcToLength, p->arcFromLength), p->progress) / p->distance);
        const int32_t height = WAdd(p->from.z, WMul(WSub(p->to.z, p->from.z), p->progress) / p->distance);
        (void)mul; (void)div;
        const WVec off = RotateYaw(WVec::Make(0, length, height), angle);
        pos_ = WPos::Add(p->arcCenter, off);
    }
    else
        pos_ = WPos::Lerp(p->from, p->to, p->progress, p->distance);

    facing_ = turnsWhileMoving_ ? TickFacing(facing_, p->toFacing, turnSpeed_)
                                : WAngle::Lerp(p->fromFacing, p->toFacing, p->progress, p->distance);
    return false;
}

// Move.PopPath, happy path (next cell adjacent and enterable).
bool MoveActivity::PopPath(CPos* next)
{
    if (path_.empty())
        return false;
    *next = path_.back();
    path_.pop_back();
    return true;
}

// MoveFirstHalf.IsTurn (AlwaysTurnInPlace and backward modifier off).
bool MoveActivity::IsTurn(CPos nextCell) const
{
    if (turnsWhileMoving_)
        return false;
    const WAngle nextFacing = FacingBetween(nextCell, toCell_, facing_);
    const WAngle currentFacing = FacingBetween(toCell_, fromCell_, facing_);
    const int32_t delta = (nextFacing - currentFacing).angle;
    return delta != 0 && (delta < 384 || delta > 640);
}

// Runs the active child like ActivityUtils.RunActivity; returns true when no child remains.
bool MoveActivity::RunChild()
{
    if (child_ == CHILD_NONE)
        return true;

    if (child_ == CHILD_TURN) // Turn.Tick
    {
        if (turnTarget_.angle == facing_.angle)
        {
            child_ = CHILD_NONE;
            return true;
        }
        facing_ = TickFacing(facing_, turnTarget_, turnSpeed_);
        return false;
    }

    for (;;)
    {
        bool completed;
        PartTick(&part_, &completed);
        if (!completed)
            return false;

        const Part old = part_;
        if (old.firstHalf)
        {
            CPos next;
            bool popped = false;
            if (ctx_ == NULL)
                popped = PopPath(&next);
            else
            {
                bool again;
                popped = PopPathCtx(&next, &again); // branches may wait/repath mid-chain
            }
            if (popped)
            {
                if (IsTurn(next))
                {
                    Part arc;
                    MakePart(&arc, true, BetweenCells(fromCell_, toCell_), BetweenCells(toCell_, next), facing_,
                             FacingBetween(toCell_, next, facing_), WSub(old.progress, old.distance), true);
                    fromCell_ = toCell_; // mobile.SetLocation(ToCell, ToCell, next)
                    toCell_ = next;
                    part_ = arc;
                    continue;
                }
                path_.push_back(next); // parent.path.Add(nextCell)
            }

            Part second;
            MakePart(&second, false, BetweenCells(fromCell_, toCell_), CenterOfCell(toCell_), facing_,
                     turnsWhileMoving_ ? FacingBetween(fromCell_, toCell_, facing_) : facing_,
                     WSub(old.progress, old.distance), false);
            fromCell_ = toCell_; // SetLocation(ToCell, ToCell)
            part_ = second;
            continue;
        }

        // MoveSecondHalf.OnComplete
        pos_ = CenterOfCell(toCell_);
        fromCell_ = toCell_;
        carryover_ = WSub(old.progress, old.distance);
        child_ = CHILD_NONE;
        return true;
    }
}

// Move.Tick. Returns true when the whole activity is complete.
bool MoveActivity::MoveTick()
{
    if (destinationSet_ && destination_.bits == toCell_.bits)
        return true; // MoveResult.CompleteDestinationReached

    CPos next;
    if (path_.empty())
        return true; // (blocked / no-path handling needs the live actor map)
    destination_ = path_[0];
    destinationSet_ = true;
    PopPath(&next);

    const WAngle firstFacing = FacingBetween(fromCell_, next, facing_);
    if (!turnsWhileMoving_ && firstFacing.angle != facing_.angle)
    {
        path_.push_back(next);
        child_ = CHILD_TURN;
        turnTarget_ = firstFacing;
        return false;
    }

    toCell_ = next; // mobile.SetLocation(FromCell, FromCell, next)
    MakePart(&part_, true, CenterOfCell(fromCell_), BetweenCells(fromCell_, toCell_), facing_, firstFacing, carryover_, false);
    carryover_ = 0;
    child_ = CHILD_PART;
    return false;
}

// Activity.TickOuter for the Move activity (ChildHasPriority).
bool MoveActivity::Tick()
{
    ++worldTick_;
    if (!RunChild())
        return false;                // a child is still running: the parent does not tick

    if (ctx_ != NULL ? MoveTickCtx() : MoveTick())
        return true;

    // "Avoid a single tick delay if the child activity was just queued."
    if (child_ != CHILD_NONE)
        RunChild();
    return false;
}

// ---- blocked-path branches (Move.PopPath with a world) ----
//
// Transcribed statement by statement from OpenRA.Mods.Common/Activities/Move/Move.cs (PopPath,
// Tick, EvalPath, UnblockDestination), re-checked 2026-11-26 against the C# fixture
// native/tests/blockedmove. Not modelled (no observable effect in the fixture, documented there):
// temporary blockers, CellIsEvacuating, the mover's influence remove/add around the final repath.

bool MoveCanEnter(const MoveWorldCtx& ctx, CPos cell, BlockedByActor check)
{
    if (cell.X() < 0 || cell.Y() < 0 || cell.X() >= ctx.cols || cell.Y() >= ctx.rows)
        return false; // world.Map.Contains
    if (ctx.costs[size_t(cell.Y()) * ctx.cols + cell.X()] == kUnreachableCellCost)
        return false; // Locomotor.MovementCostForCell
    const CellCache cache = UpdateCellBlocking(*ctx.world, *ctx.actors, cell, ctx.sharesCell, ctx.subCellCount);
    return !IsBlockedForEntry(*ctx.world, *ctx.actors, cache, cell, ctx.actors->Get(ctx.moverId), check, 0);
}

// MoveCanEnter with ignoreSelf = true (Locomotor.MovementCostToEnterCell(self, cell, check, ignoreActor, true)): a reversed
// search's sources are really targets and the mover's own cell is one of them (the harvester bot's resource search).
bool MoveCanEnterIgnoreSelf(const MoveWorldCtx& ctx, CPos cell, BlockedByActor check)
{
    if (cell.X() < 0 || cell.Y() < 0 || cell.X() >= ctx.cols || cell.Y() >= ctx.rows)
        return false;
    if (ctx.costs[size_t(cell.Y()) * ctx.cols + cell.X()] == kUnreachableCellCost)
        return false;
    const CellCache cache = UpdateCellBlocking(*ctx.world, *ctx.actors, cell, ctx.sharesCell, ctx.subCellCount);
    return !IsBlockedForEntrySub(*ctx.world, *ctx.actors, cache, cell, ctx.actors->Get(ctx.moverId), check, 0, 0, true);
}

namespace {

// World-graph edges: DensePathGraph.GetPathCostToNode + CalculateCellPathCost with laneBias false
// and no customCost, limited to cells the mover can enter under `check`.
struct MovePathGraphCtx
{
    const MoveWorldCtx* world;
    BlockedByActor check;
};

void MovePathEdges(void* context, CPos position, std::vector<GraphConnection>* out)
{
    const MovePathGraphCtx* g = static_cast<const MovePathGraphCtx*>(context);
    out->clear();
    for (int i = 0; i < 8; ++i)
    {
        const CVec d = kCVecDirections[i];
        const CPos n = position + d;
        if (n.X() < 0 || n.Y() < 0 || n.X() >= g->world->cols || n.Y() >= g->world->rows)
            continue;
        const int16_t mc = g->world->costs[size_t(n.Y()) * g->world->cols + n.X()];
        if (mc == kUnreachableCellCost || !MoveCanEnter(*g->world, n, g->check))
            continue; // MovementCostForUnreachableCell / PathCostForInvalidPath
        GraphConnection c = { n, (d.x * d.y != 0) ? int32_t(mc) * 46341 / 32768 : int32_t(mc) };
        out->push_back(c);
    }
}

inline bool AreAdjacentCells(const CPos& a, const CPos& b)
{
    return AbsI32(b.X() - a.X()) < 2 && AbsI32(b.Y() - a.Y()) < 2; // Util.AreAdjacentCells
}

inline int32_t DistSq(const CVec& v) { return v.x * v.x + v.y * v.y; }

} // namespace

std::vector<CPos> MoveEvalPath(const MoveWorldCtx& ctx, CPos from, CPos target, BlockedByActor check)
{
    std::vector<CPos> path; // destination first, source last
    if (ctx.hpfImmovable)
        path = FindPathToTargetCell(ctx, from, target, check, true); // Move(self, cell, nearEnough): lane bias on
    else
    {
        MovePathGraphCtx g = { &ctx, check };
        SparsePathGraph graph(&MovePathEdges, &g); // keeps per-cell search state (Open/Closed)
        PathSearch search(&graph, CostEstimator::Make(100, target), 100, target, NULL);
        search.AddInitialCell(from);
        path = search.FindPath();
    }
    std::vector<CPos> ret;
    for (size_t i = 0; i < path.size(); ++i)
    {
        if (path[i].bits == from.bits)
            break; // path.TakeWhile(a => a != mobile.ToCell)
        ret.push_back(path[i]);
    }
    return ret;
}

bool MoveActivity::CanEnter(CPos cell, BlockedByActor check) const
{
    return ctx_ != NULL && MoveCanEnter(*ctx_, cell, check);
}

// mobile.CanStayInCell (no transit-only actors in this model): world.Map.Contains.
bool MoveActivity::CanStay(CPos cell) const
{
    return ctx_ != NULL && cell.X() >= 0 && cell.Y() >= 0 && cell.X() < ctx_->cols && cell.Y() < ctx_->rows;
}

// EvalPath(check) from the current cell; `path` is replaced and the trace line is emitted.
void MoveActivity::Repath(BlockedByActor check)
{
    path_ = MoveEvalPath(*ctx_, toCell_, destination_, check);
    TraceLine(ctx_->trace, "repath %s -> %d\n", check == BLOCK_IMMOVABLE ? "Immovable" : "All", int(path_.size()));
}

// Move.UnblockDestination -> Mobile.GetAdjacentEnterableCell: the cells around ToCell we can
// enter and stay in, one picked with World.SharedRandom.
bool MoveActivity::UnblockDestination(CPos* out)
{
    CPos avail[8];
    int n = 0;
    for (int i = 0; i < 8; ++i)
    {
        const CPos c = toCell_ + kCVecDirections[i];
        if (CanEnter(c, BLOCK_ALL) && CanStay(c))
            avail[n++] = c;
    }
    if (n == 0)
        return false;
    *out = avail[ctx_->sharedRandom->Next(n)];
    return true;
}

// Move.PopPath. Returns whether a next cell was produced (C# Next != null).
bool MoveActivity::PopPathCtx(CPos* next, bool* shouldTryAgain)
{
    *shouldTryAgain = false;
    if (path_.empty())
        return false;
    *next = path_.back();

    // Something else might have moved us, so the path is no longer valid.
    if (!AreAdjacentCells(toCell_, *next))
    {
        Repath(BLOCK_IMMOVABLE);
        return false;
    }

    // Next cell in the move is blocked by another actor (no temporary blockers in this model).
    if (!CanEnter(*next, BLOCK_ALL))
    {
        // Are we close enough?
        const int32_t cellRange = ctx_->nearCells;
        if (DistSq(CPosDiff(toCell_, destination_)) <= cellRange * cellRange && CanStay(toCell_))
        {
            // Avoid fighting over the destination cell.
            if (path_.size() < 2)
            {
                path_.clear();
                TraceLine(ctx_->trace, "clear-path avoid-fight\n");
                return false;
            }

            // Nudge or repath: a free cell next to the blocker at least as close to the destination.
            const int32_t blockerDistSq = DistSq(CPosDiff(*next, destination_));
            bool nudgeOrRepath = false;
            for (int i = 0; i < 8 && !nudgeOrRepath; ++i)
            {
                const CPos c = *next + kCVecDirections[i];
                if (c.bits == toCell_.bits) // c != self.Location
                    continue;
                if (DistSq(CPosDiff(c, destination_)) <= blockerDistSq && CanEnter(c, BLOCK_ALL))
                    nudgeOrRepath = true;
            }
            if (!nudgeOrRepath)
            {
                path_.clear();
                TraceLine(ctx_->trace, "clear-path no-nudge\n");
                return false;
            }
        }

        // There is no point in waiting for the other actor to move if it is incapable of moving.
        if (!CanEnter(*next, BLOCK_IMMOVABLE))
        {
            Repath(BLOCK_IMMOVABLE);
            return false;
        }

        // See if they will move.
        TraceLine(ctx_->trace, "notify %d,%d\n", next->X(), next->Y()); // self.NotifyBlocker(nextCell)

        // Wait a bit to see if they leave.
        if (!ctx_->hasWaited)
        {
            ctx_->waitTicksRemaining = ctx_->waitAverage;
            ctx_->hasWaited = true;
            TraceLine(ctx_->trace, "wait %d\n", ctx_->waitTicksRemaining);
            *shouldTryAgain = true;
            return false;
        }
        if (--ctx_->waitTicksRemaining >= 0)
        {
            TraceLine(ctx_->trace, "wait %d\n", ctx_->waitTicksRemaining);
            *shouldTryAgain = true;
            return false;
        }
        ctx_->hasWaited = false;

        // (CellIsEvacuating is not modelled.)

        // Calculate a new path.
        Repath(BLOCK_ALL);
        if (!path_.empty())
        {
            const CPos newCell = path_.back();
            path_.pop_back();
            *next = newCell;
            *shouldTryAgain = true;
            return true;
        }

        // If there is no way around the blocker and we are blocking others, back up.
        if (ctx_->isBlocking && UnblockDestination(next))
        {
            TraceLine(ctx_->trace, "unblock %d,%d\n", next->X(), next->Y());
            *shouldTryAgain = true;
            return true;
        }

        return false;
    }

    ctx_->hasWaited = false;
    path_.pop_back();
    return true;
}

// Move.Tick with a world.
bool MoveActivity::MoveTickCtx()
{
    if (destinationSet_ && destination_.bits == toCell_.bits)
    {
        ctx_->result = ctx_->hadNoPath ? 2 : 1;
        TraceLine(ctx_->trace, "blocked %s\n", ctx_->result == 2 ? "CompleteDestinationBlocked" : "CompleteDestinationReached");
        return true;
    }

    CPos next;
    bool shouldTryAgain = false;
    bool haveNext = false;
    if (!path_.empty())
    {
        // Continue with the path to our destination.
        destination_ = path_.front();
        destinationSet_ = true;
        haveNext = PopPathCtx(&next, &shouldTryAgain);
    }
    else if (ctx_->isBlocking)
    {
        // We are blocked from our destination, but we're also blocking others. Move out of their way.
        haveNext = UnblockDestination(&next);
        if (haveNext)
        {
            TraceLine(ctx_->trace, "unblock %d,%d\n", next.X(), next.Y());
            shouldTryAgain = true;
        }
    }
    else
    {
        // We're blocked and nothing alternative we can do.
        ctx_->hadNoPath = true;
        destination_ = toCell_;
        destinationSet_ = true;
        return false;
    }

    if (!haveNext)
    {
        if (!shouldTryAgain)
        {
            ctx_->result = 2; // MoveResult.CompleteDestinationBlocked
            TraceLine(ctx_->trace, "blocked CompleteDestinationBlocked\n");
            return true;
        }
        return false;
    }

    const WAngle firstFacing = FacingBetween(fromCell_, next, facing_);
    if (!turnsWhileMoving_ && firstFacing.angle != facing_.angle) // QueueChild(new Turn(self, firstFacing))
    {
        path_.push_back(next);
        child_ = CHILD_TURN;
        turnTarget_ = firstFacing;
        return false;
    }

    toCell_ = next; // mobile.SetLocation(FromCell, FromCell, nextCell)
    MakePart(&part_, true, CenterOfCell(fromCell_), BetweenCells(fromCell_, toCell_), facing_, firstFacing, carryover_, false);
    carryover_ = 0;
    child_ = CHILD_PART;
    return false;
}

} // namespace openra_port
