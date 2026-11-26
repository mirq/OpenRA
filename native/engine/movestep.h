// engine/movestep.h -- straight-leg unit movement, ported from
//   OpenRA.Mods.Common/Activities/Move/Move.cs (MovePart.Tick, non-arc, flat terrain) and
//   OpenRA.Mods.Common/Util.cs (TickFacing, GetTurnDirection) and Map.FacingBetween.
//
// Scope: TurnsWhileMoving = true, legs from cell centre to cell centre, no arcs, no terrain
// orientation, no sub-cells. A unit follows a cell path; leftover progress carries into the next
// leg within the same tick (Move.lastMovePartCompletedTick semantics).
#ifndef OPENRA_NATIVE_ENGINE_MOVESTEP_H
#define OPENRA_NATIVE_ENGINE_MOVESTEP_H

#include <stddef.h>
#include <vector>
#include "wmath.h"

namespace openra_port {

WAngle TickFacing(WAngle facing, WAngle desiredFacing, WAngle step);
int32_t GetTurnDirection(WAngle facing, WAngle desiredFacing);
WAngle FacingBetween(CPos cell, CPos towards, WAngle fallback);

class MoveStepper
{
public:
    // path[0] is the cell the unit starts on; it moves through path[1..].
    MoveStepper(const std::vector<CPos>& path, WAngle startFacing, WAngle turnSpeed);

    // One world tick at the given terrain speed (Mobile.MovementSpeedForCell). Returns true once
    // the final cell is reached.
    bool Tick(int32_t speed);

    WPos position() const { return pos_; }
    WAngle facing() const { return facing_; }
    size_t leg() const { return leg_; }

private:
    void BeginLeg();

    std::vector<CPos> path_;
    WAngle turnSpeed_;
    size_t leg_;           // index of the destination cell in path_
    WPos pos_;
    WAngle facing_;
    WPos from_, to_;
    WAngle fromFacing_, toFacing_;
    int32_t distance_;
    int32_t progress_;
    bool movedThisTick_;
};

} // namespace openra_port

#endif
