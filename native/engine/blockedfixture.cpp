// engine/blockedfixture.cpp -- native side of the M4 blocked-path parity fixture.
//
// MUST match native/tests/blockedmove/csharp/Program.cs: scenario table and order, actor setup
// (kinds/owners/cells), the SharedRandom seed, the event and per-tick line format. The C# side
// runs the genuine Locomotor / PathSearch / MersenneTwister / facing and arc maths over a
// transcription of Move.cs; this side runs the engine port over the same transcription.
#include "blockedfixture.h"
#include "moveact.h"

#include <stdio.h>
#include <vector>

namespace openra_port {
namespace {

struct Blocker
{
    int kind, owner, x, y;
};

struct Scenario
{
    const char* name;
    int gw, gh;
    std::vector<Blocker> blockers;
    int fx, fy, tx, ty;
    int near;        // Move.nearEnough in cells
    bool isBlocking; // Mobile.IsBlocking
    int leaveIndex;  // blocker that leaves the map at leaveTick (-1: none)
    int leaveTick;
};

void Run(FILE* f, const Scenario& sc)
{
    fprintf(f, "blockedmove %s wait=3 near=%d from=%d,%d to=%d,%d\n", sc.name, sc.near, sc.fx, sc.fy, sc.tx, sc.ty);

    // Players: P0 = mover, P1 allied with P0, P2 enemy (as in the C# fixture).
    World world;
    world.players[0].mask = 1; world.players[0].allied = 1 | 2; world.players[0].enemy = 4;
    world.players[1].mask = 2; world.players[1].allied = 1 | 2; world.players[1].enemy = 4;
    world.players[2].mask = 4; world.players[2].allied = 4;     world.players[2].enemy = 1 | 2;
    world.allPlayersMask = 7;
    world.locomotorCrushesEmpty = true; // no crushables

    ActorMap map;
    std::vector<uint32_t> blockerIds;
    std::vector<CPos> blockerCells;
    for (size_t i = 0; i < sc.blockers.size(); ++i)
    {
        const Blocker& b = sc.blockers[i];
        Actor a = {};
        a.owner = b.owner;
        a.kind = b.kind;
        const uint32_t id = map.Add(a);
        const CPos cell = CPos::Make(b.x, b.y, 0);
        map.AddInfluence(id, cell);
        blockerIds.push_back(id);
        blockerCells.push_back(cell);
    }

    const CPos from = CPos::Make(sc.fx, sc.fy, 0);
    const CPos target = CPos::Make(sc.tx, sc.ty, 0);

    Actor moverActor = {};
    moverActor.owner = 0;
    moverActor.kind = MOBILE_STATIONARY;
    const uint32_t moverId = map.Add(moverActor);
    map.AddInfluence(moverId, from);

    std::vector<int16_t> costs(size_t(sc.gw) * sc.gh, 100); // flat "Clear" terrain
    MersenneTwister rng(99107);                             // World.SharedRandom

    MoveWorldCtx ctx;
    ctx.actors = &map;
    ctx.world = &world;
    ctx.moverId = moverId;
    ctx.costs = &costs[0];
    ctx.cols = sc.gw;
    ctx.rows = sc.gh;
    ctx.waitAverage = 3;
    ctx.nearCells = sc.near;
    ctx.isBlocking = sc.isBlocking;
    ctx.sharedRandom = &rng;
    ctx.trace = f;

    // Move.OnFirstRun: PathSearchOrder until a path is found.
    static const BlockedByActor order[4] = { BLOCK_ALL, BLOCK_STATIONARY, BLOCK_IMMOVABLE, BLOCK_NONE };
    static const char* orderName[4] = { "All", "Stationary", "Immovable", "None" };
    std::vector<CPos> initial;
    for (int i = 0; i < 4; ++i)
    {
        initial = MoveEvalPath(ctx, from, target, order[i]);
        fprintf(f, "initial %s -> %d\n", orderName[i], int(initial.size()));
        if (!initial.empty())
            break;
    }

    MoveActivity m(initial, from, WAngle::Make(0), WAngle::Make(64), 100, &ctx);
    for (int t = 0; t < 120 && ctx.result == 0; ++t)
    {
        if (t == sc.leaveTick)
        {
            // A blocker leaves the map (models "see if they leave").
            map.RemoveInfluence(blockerIds[size_t(sc.leaveIndex)], blockerCells[size_t(sc.leaveIndex)]);
            fprintf(f, "leave %d,%d\n", blockerCells[size_t(sc.leaveIndex)].X(), blockerCells[size_t(sc.leaveIndex)].Y());
        }

        const CPos before = m.toCell();
        m.Tick();
        if (m.toCell().bits != before.bits) // SetLocation -> actor map influence
        {
            map.RemoveInfluence(moverId, before);
            map.AddInfluence(moverId, m.toCell());
        }

        const WPos p = m.position();
        fprintf(f, "t%d pos=%d,%d,%d facing=%d cells=%d,%d>%d,%d\n", t, p.x, p.y, p.z, m.facing().angle,
                m.fromCell().X(), m.fromCell().Y(), m.toCell().X(), m.toCell().Y());
    }
}

} // namespace

bool WriteBlockedFixture(FILE* f)
{
    // Blocker kinds: 1 = movable (stationary), 2 = immovable. Owner 1 = ally of the mover, 2 = enemy.
    const std::vector<Scenario> scenarios = {
        { "reach-around", 12, 6, { {2, 2, 5, 1}, {2, 2, 5, 2}, {2, 2, 5, 3} }, 1, 2, 10, 2, 0, false, -1, -1 },
        { "walk-blocked", 12, 6, { {2, 2, 5, 0}, {2, 2, 5, 1}, {2, 2, 5, 2}, {2, 2, 5, 3}, {2, 2, 5, 4}, {2, 2, 5, 5} }, 1, 2, 10, 2, 0, false, -1, -1 },
        { "avoid-fight", 8, 4, { {2, 2, 3, 1} }, 1, 1, 3, 1, 1, false, -1, -1 },
        { "no-nudge", 8, 4, { {2, 2, 2, 1}, {2, 2, 3, 0}, {2, 2, 3, 1}, {2, 2, 3, 2} }, 1, 1, 3, 1, 3, false, -1, -1 },
        { "nudge", 8, 4, { {2, 2, 2, 1}, {2, 2, 3, 1}, {2, 2, 3, 2} }, 1, 1, 3, 1, 3, false, -1, -1 },
        { "dest-fight", 8, 4, { {2, 2, 3, 1} }, 1, 1, 3, 1, 0, false, -1, -1 },
        { "unblock", 12, 6, { {2, 2, 5, 0}, {2, 2, 5, 1}, {2, 2, 5, 3}, {2, 2, 5, 4}, {2, 2, 5, 5}, {1, 2, 5, 2} }, 1, 2, 10, 2, 0, true, -1, -1 },
        { "wait-blocked", 12, 6, { {2, 2, 5, 0}, {2, 2, 5, 1}, {2, 2, 5, 3}, {2, 2, 5, 4}, {2, 2, 5, 5}, {1, 1, 5, 2} }, 1, 2, 10, 2, 0, false, -1, -1 },
        { "wait-unblock", 12, 6, { {2, 2, 5, 0}, {2, 2, 5, 1}, {2, 2, 5, 3}, {2, 2, 5, 4}, {2, 2, 5, 5}, {1, 1, 5, 2} }, 1, 2, 10, 2, 0, true, -1, -1 },
        { "wait-repath", 12, 6, { {2, 2, 5, 0}, {2, 2, 5, 1}, {2, 2, 5, 3}, {2, 2, 5, 5}, {1, 1, 5, 2}, {2, 2, 5, 4} }, 1, 2, 10, 2, 0, false, 5, 33 },
    };

    for (size_t i = 0; i < scenarios.size(); ++i)
        Run(f, scenarios[i]);
    return true;
}

} // namespace openra_port
