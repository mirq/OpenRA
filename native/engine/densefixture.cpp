// engine/densefixture.cpp -- native side of the dense-graph parity fixture.
// Must match native/tests/dense/csharp/Program.cs (scenarios, LCG, line format).
#include "densefixture.h"
#include "densegraph.h"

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

class FileRecorder : public IRecorder
{
public:
    explicit FileRecorder(FILE* f) : f_(f) {}
    void Add(CPos s, CPos d, int32_t c, int32_t e)
    {
        fprintf(f_, "edge %d,%d %d,%d cost=%d est=%d\n", s.X(), s.Y(), d.X(), d.Y(), c, e);
    }

private:
    FILE* f_;
};

void Run(FILE* f, const char* name, int gw, int gh, const std::vector<int16_t>& costs,
         int fx, int fy, int tx, int ty, bool lane)
{
    fprintf(f, "scenario %s grid=%dx%d from=%d,%d to=%d,%d lane=%d\n", name, gw, gh, fx, fy, tx, ty, lane ? 1 : 0);
    GridPathGraph graph(&costs[0], gw, gh, lane, false);
    FileRecorder rec(f);
    const CPos target = CPos::Make(tx, ty, 0);
    // Heuristic uses the cheapest terrain cost over the locomotor's TerrainSpeeds (80, Road).
    PathSearch search(&graph, CostEstimator::Make(80, target), 100, target, &rec);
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

bool WriteDenseFixture(FILE* f)
{
    std::vector<int16_t> open(144, 100);
    Run(f, "open", 12, 12, open, 0, 0, 11, 11, true);
    Run(f, "open-nolane", 12, 12, open, 0, 0, 11, 11, false);

    g_lcg = 777;
    const int16_t palette[7] = { 100, 100, 100, 80, 120, kUnreachableCellCost, kUnreachableCellCost };
    for (int sc = 0; sc < 40; ++sc)
    {
        const int gw = 8 + int(NextRand() % 17);
        const int gh = 8 + int(NextRand() % 17);
        std::vector<int16_t> costs(size_t(gw) * gh);
        for (size_t i = 0; i < costs.size(); ++i)
            costs[i] = palette[NextRand() % 7u];

        int fx, fy, tx, ty;
        do
        {
            fx = int(NextRand() % uint32_t(gw));
            fy = int(NextRand() % uint32_t(gh));
        } while (costs[size_t(fy) * gw + fx] == kUnreachableCellCost);
        do
        {
            tx = int(NextRand() % uint32_t(gw));
            ty = int(NextRand() % uint32_t(gh));
        } while (costs[size_t(ty) * gw + tx] == kUnreachableCellCost);

        char name[16];
        snprintf(name, sizeof(name), "map%d", sc);
        Run(f, name, gw, gh, costs, fx, fy, tx, ty, sc % 4 != 3);
    }

    return true;
}

} // namespace openra_port
