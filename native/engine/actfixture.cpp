// engine/actfixture.cpp -- native side of the Move-activity parity fixture; must match
// native/tests/act/csharp/Program.cs (scenario order, LCG, line format).
#include "actfixture.h"
#include "moveact.h"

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

std::vector<CPos> P(const int (*pts)[2], int n)
{
    std::vector<CPos> v;
    for (int i = 0; i < n; ++i)
        v.push_back(CPos::Make(pts[i][0], pts[i][1], 0));
    return v;
}

void Run(FILE* f, const char* name, const std::vector<CPos>& path, int speed, int turn, int facing0, bool turns)
{
    fprintf(f, "act %s legs=%d speed=%d turn=%d facing0=%d twm=%d\n", name, int(path.size()) - 1, speed, turn, facing0, turns ? 1 : 0);
    MoveActivity m(path, WAngle::Make(facing0), WAngle::Make(turn), turns, speed);
    for (int t = 0; t < 600; ++t)
    {
        const bool done = m.Tick();
        const WPos p = m.position();
        fprintf(f, "t%d pos=%d,%d,%d facing=%d cells=%d,%d>%d,%d done=%d\n", t, p.x, p.y, p.z, m.facing().angle,
                m.fromCell().X(), m.fromCell().Y(), m.toCell().X(), m.toCell().Y(), done ? 1 : 0);
        if (done)
            break;
    }
}

} // namespace

bool WriteActFixture(FILE* f)
{
    for (int a = 0; a < 1024; a += 7)
    {
        const WVec r = RotateYaw(WVec::Make(1024, 0, 0), WAngle::Make(a));
        const WVec r2 = RotateYaw(WVec::Make(-300, 777, 55), WAngle::Make(a));
        fprintf(f, "rot %d %d,%d,%d %d,%d,%d\n", a, r.x, r.y, r.z, r2.x, r2.y, r2.z);
    }

    static const int straight[][2] = { {3,3}, {4,3}, {5,3}, {6,3} };
    static const int diag[][2] = { {3,3}, {4,4}, {5,5}, {6,6} };
    static const int corner[][2] = { {2,2}, {3,2}, {4,2}, {4,3}, {4,4} };
    static const int zig[][2] = { {2,2}, {3,2}, {4,3}, {4,4}, {3,5}, {2,5}, {1,4} };
    static const int uturn[][2] = { {5,5}, {6,5}, {5,5}, {4,5} };
    const std::vector<CPos> paths[5] = { P(straight, 4), P(diag, 4), P(corner, 5), P(zig, 7), P(uturn, 4) };
    const int speeds[] = { 7, 56, 100, 142, 1500 };
    const int turnsv[] = { 20, 64, 512 };
    for (int pi = 0; pi < 5; ++pi)
        for (int si = 0; si < 5; ++si)
            for (int ti = 0; ti < 3; ++ti)
                for (int tw = 0; tw < 2; ++tw)
                {
                    char name[32];
                    snprintf(name, sizeof(name), "p%ds%dt%d", pi, speeds[si], turnsv[ti]);
                    Run(f, name, paths[pi], speeds[si], turnsv[ti], 256, tw != 0);
                }

    g_lcg = 90210;
    for (int sc = 0; sc < 40; ++sc)
    {
        const int n = 3 + int(NextRand() % 10);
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
        const bool turns = NextRand() % 4 == 0;
        char name[16];
        snprintf(name, sizeof(name), "rnd%d", sc);
        Run(f, name, path, speed, turn, face0, turns);
    }

    return true;
}

} // namespace openra_port
