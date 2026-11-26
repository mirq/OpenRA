// engine/pathfixture.cpp -- native side of the M4 A* parity fixture.
// Scenarios, LCG and line format MUST match native/tests/path/csharp/Program.cs.
#include "pathfixture.h"
#include "pathsearch.h"

#include <stdio.h>
#include <vector>

namespace openra_port {

namespace {

const int16_t kStraightCost = 100;

uint32_t g_lcg;

uint32_t NextRand()
{
    g_lcg = (g_lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
    return g_lcg >> 8;
}

struct Grid
{
    int w, h;
    const std::vector<char>* blocked;
    int32_t diagCost;
};

void GridEdges(void* context, CPos p, std::vector<GraphConnection>* out)
{
    const Grid* g = static_cast<const Grid*>(context);
    for (int i = 0; i < 8; ++i)
    {
        const CVec d = kCVecDirections[i];
        const CPos n = p + d;
        const int nx = n.X(), ny = n.Y();
        if (nx < 0 || ny < 0 || nx >= g->w || ny >= g->h || (*g->blocked)[size_t(ny) * g->w + nx])
            continue;
        GraphConnection c = { n, (d.x != 0 && d.y != 0) ? g->diagCost : int32_t(kStraightCost) };
        out->push_back(c);
    }
}

class FileRecorder : public IRecorder
{
public:
    explicit FileRecorder(FILE* f) : f_(f) {}
    void Add(CPos s, CPos d, int32_t costSoFar, int32_t est)
    {
        fprintf(f_, "edge %d,%d %d,%d cost=%d est=%d\n", s.X(), s.Y(), d.X(), d.Y(), costSoFar, est);
    }

private:
    FILE* f_;
};

void RunScenario(FILE* f, const char* name, int gw, int gh, const std::vector<char>& blocked,
                 int fx, int fy, int tx, int ty)
{
    fprintf(f, "scenario %s grid=%dx%d from=%d,%d to=%d,%d\n", name, gw, gh, fx, fy, tx, ty);

    Grid grid = { gw, gh, &blocked, int32_t(kStraightCost) * 46341 / 32768 };
    SparsePathGraph graph(&GridEdges, &grid);
    FileRecorder recorder(f);
    const CPos target = CPos::Make(tx, ty, 0);
    PathSearch search(&graph, CostEstimator::Make(kStraightCost, target), 100, target, &recorder);
    search.AddInitialCell(CPos::Make(fx, fy, 0));

    const std::vector<CPos> path = search.FindPath();
    if (path.empty())
        fprintf(f, "path none\n");
    else
    {
        fprintf(f, "path %d", int(path.size()));
        for (size_t i = 0; i < path.size(); ++i)
            fprintf(f, " %d,%d", path[i].X(), path[i].Y());
        fprintf(f, "\n");
    }
}

} // namespace

bool WritePathFixture(FILE* f)
{
    RunScenario(f, "open", 12, 12, std::vector<char>(144, 0), 0, 0, 11, 11);

    std::vector<char> rock(81, 0);
    rock[4 * 9 + 4] = 1;
    RunScenario(f, "rock", 9, 9, rock, 0, 4, 8, 4);

    std::vector<char> wall(36, 0);
    for (int y = 0; y < 6; ++y)
        wall[size_t(y) * 6 + 3] = 1;
    RunScenario(f, "wall", 6, 6, wall, 0, 0, 5, 5);

    g_lcg = 4242;
    for (int sc = 0; sc < 40; ++sc)
    {
        const int gw = 8 + int(NextRand() % 17);
        const int gh = 8 + int(NextRand() % 17);
        std::vector<char> blocked(size_t(gw) * gh, 0);
        for (size_t i = 0; i < blocked.size(); ++i)
            blocked[i] = (NextRand() % 100 < 28) ? 1 : 0;

        int fx, fy, tx, ty;
        do
        {
            fx = int(NextRand() % uint32_t(gw));
            fy = int(NextRand() % uint32_t(gh));
        } while (blocked[size_t(fy) * gw + fx]);

        do
        {
            tx = int(NextRand() % uint32_t(gw));
            ty = int(NextRand() % uint32_t(gh));
        } while (blocked[size_t(ty) * gw + tx]);

        char name[16];
        snprintf(name, sizeof(name), "maze%d", sc);
        RunScenario(f, name, gw, gh, blocked, fx, fy, tx, ty);
    }

    return true;
}

} // namespace openra_port
