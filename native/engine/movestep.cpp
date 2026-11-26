// engine/movestep.cpp -- see movestep.h. Functions cite their C# source.
#include "movestep.h"

namespace openra_port {

// Util.TickFacing
WAngle TickFacing(WAngle facing, WAngle desiredFacing, WAngle step)
{
    const int32_t leftTurn = (facing - desiredFacing).angle;
    if (leftTurn < step.angle)
        return desiredFacing;

    const int32_t rightTurn = (desiredFacing - facing).angle;
    if (rightTurn < step.angle)
        return desiredFacing;

    return rightTurn < leftTurn ? facing + step : facing - step;
}

// Util.GetTurnDirection
int32_t GetTurnDirection(WAngle facing, WAngle desiredFacing)
{
    return (facing - desiredFacing).angle < 512 ? -1 : 1;
}

// Map.FacingBetween (rectangular grid)
WAngle FacingBetween(CPos cell, CPos towards, WAngle fallback)
{
    const WVec delta = WPos::Diff(CenterOfCell(towards), CenterOfCell(cell));
    if (delta.HorizontalLengthSquared() == 0)
        return fallback;
    return delta.Yaw();
}

MoveStepper::MoveStepper(const std::vector<CPos>& path, WAngle startFacing, WAngle turnSpeed)
    : path_(path), turnSpeed_(turnSpeed), leg_(1), pos_(CenterOfCell(path[0])), facing_(startFacing),
      distance_(0), progress_(0), movedThisTick_(false)
{
    BeginLeg();
}

// Creates the MovePart for path_[leg_-1] -> path_[leg_] (progress carried by the caller).
void MoveStepper::BeginLeg()
{
    from_ = CenterOfCell(path_[leg_ - 1]);
    to_ = CenterOfCell(path_[leg_]);
    fromFacing_ = facing_;
    toFacing_ = FacingBetween(path_[leg_ - 1], path_[leg_], facing_);
    distance_ = WPos::Diff(to_, from_).Length();
}

// MovePart.Tick (+ MoveSecondHalf.OnComplete carryover into the next leg).
bool MoveStepper::Tick(int32_t speed)
{
    movedThisTick_ = false; // new world tick: lastMovePartCompletedTick < WorldTick
    for (;;)
    {
        if (!movedThisTick_)
            progress_ += speed;

        if (progress_ >= distance_)
        {
            pos_ = to_;
            facing_ = TickFacing(facing_, toFacing_, turnSpeed_);
            movedThisTick_ = true;
            progress_ -= distance_; // carryover = progress - Distance
            if (leg_ + 1 >= path_.size())
                return true;
            ++leg_;
            BeginLeg();
            continue; // the next activity ticks in the same world tick
        }

        pos_ = WPos::Lerp(from_, to_, progress_, distance_);
        facing_ = TickFacing(facing_, toFacing_, turnSpeed_);
        return false;
    }
}

} // namespace openra_port
