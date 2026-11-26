// engine/movefixture.cpp -- native side of the movement parity fixture; must match
// native/tests/move/csharp/Program.cs (scenarios, LCG, line format).
#include "movefixture.h"
#include "movestep.h"

#include <stdio.h>
#include <vector>

namespace openra_port {
namespace {

uint32_t g_lcg;

uint32_t NextRand()
{
    g_lcg = (g_lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
    return g_lcg >> 8;
}

void Run(FILE* f, const char* name, const std::vector<CPos>& path, int speed, int turn, int startFacing)
{
    fprintf(f, "move %s legs=%d speed=%d turn=%d facing0=%d\n", name, int(path.size()) - 1, speed, turn, startFacing);
    MoveStepper m(path, WAngle::Make(startFacing), WAngle::Make(turn));
    for (int t = 0; t < 400; ++t)
    {
        const bool done = m.Tick(speed);
        const WPos p = m.position();
        fprintf(f, "t%d pos=%d,%d,%d facing=%d leg=%d done=%d\n", t, p.x, p.y, p.z, m.facing().angle, int(m.leg()), done ? 1 : 0);
        if (done)
            break;
    }
}

std::vector<CPos> P(const int (*pts)[2], int n)
{
    std::vector<CPos> v;
    for (int i = 0; i < n; ++i)
        v.push_back(CPos::Make(pts[i][0], pts[i][1], 0));
    return v;
}

} // namespace

bool WriteMoveFixture(FILE* f)
{
    const int steps[] = { 1, 20, 40, 256, 512, 1023 };
    for (int s = 0; s < 6; ++s)
        for (int fa = 0; fa < 1024; fa += 37)
            for (int d = 0; d < 1024; d += 53)
            {
                const WAngle r = TickFacing(WAngle::Make(fa), WAngle::Make(d), WAngle::Make(steps[s]));
                fprintf(f, "tick %d %d %d = %d dir=%d\n", fa, d, steps[s], r.angle,
                        GetTurnDirection(WAngle::Make(fa), WAngle::Make(d)));
            }

    static const int straight[][2] = { {3,3}, {4,3}, {5,3}, {6,3} };
    static const int diag[][2] = { {3,3}, {4,4}, {5,5}, {6,6} };
    static const int zig[][2] = { {2,2}, {3,2}, {4,3}, {4,4}, {3,5}, {2,5}, {1,4} };
    const std::vector<CPos> paths[3] = { P(straight, 4), P(diag, 4), P(zig, 7) };
    const int speeds[] = { 3, 56, 100, 142, 1500, 4000 };
    const int turns[] = { 20, 64, 512 };
    int i = 0;
    for (int pi = 0; pi < 3; ++pi)
        for (int si = 0; si < 6; ++si)
            for (int ti = 0; ti < 3; ++ti)
            {
                char name[32];
                snprintf(name, sizeof(name), "p%ds%dt%d", i++ / 18, speeds[si], turns[ti]);
                Run(f, name, paths[pi], speeds[si], turns[ti], 256);
            }

    g_lcg = 31337;
    for (int sc = 0; sc < 30; ++sc)
    {
        const int n = 3 + int(NextRand() % 12);
        std::vector<CPos> path;
        const int sx = 20 + int(NextRand() % 20);
        const int sy = 20 + int(NextRand() % 20);
        path.push_back(CPos::Make(sx, sy, 0));
        for (int k = 1; k < n; ++k)
            path.push_back(path.back() + kCVecDirections[NextRand() % 8]);

        const int sp[] = { 40, 56, 100, 142, 300 };
        const int speed = sp[NextRand() % 5];
        const int turn = 8 + int(NextRand() % 100);
        const int face0 = int(NextRand() % 1024);
        char name[16];
        snprintf(name, sizeof(name), "rnd%d", sc);
        Run(f, name, path, speed, turn, face0);
    }

    return true;
}

} // namespace openra_port
