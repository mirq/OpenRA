// engine/densegraph.cpp -- see densegraph.h.
#include "densegraph.h"

namespace openra_port {

namespace {

const int32_t kLaneBiasCost = 1;

struct DirSet { int count; CVec v[8]; };

// DensePathGraph.DirectedNeighbors, indexed dy*3+dx+4 of (position - previousNode).
const DirSet kDirected[9] = {
    { 5, { {-1,-1}, {0,-1}, {1,-1}, {-1,0}, {-1,1} } },                // TL
    { 3, { {-1,-1}, {0,-1}, {1,-1} } },                                // T
    { 5, { {-1,-1}, {0,-1}, {1,-1}, {1,0}, {1,1} } },                  // TR
    { 3, { {-1,-1}, {-1,0}, {-1,1} } },                                // L
    { 8, { {-1,-1}, {-1,0}, {-1,1}, {0,-1}, {0,1}, {1,-1}, {1,0}, {1,1} } }, // all (CVec.Directions)
    { 3, { {1,-1}, {1,0}, {1,1} } },                                   // R
    { 5, { {-1,-1}, {-1,0}, {-1,1}, {0,1}, {1,1} } },                  // BL
    { 3, { {-1,1}, {0,1}, {1,1} } },                                   // B
    { 5, { {1,-1}, {1,0}, {-1,1}, {0,1}, {1,1} } },                    // BR
};

} // namespace

GridPathGraph::GridPathGraph(const int16_t* costs, int width, int height, bool laneBias, bool inReverse)
    : costs_(costs), width_(width), height_(height), laneBias_(laneBias), inReverse_(inReverse),
      infos_(size_t(width) * height)
{
    CellInfo none = {};
    for (size_t i = 0; i < infos_.size(); ++i)
        infos_[i] = none;
}

CellInfo GridPathGraph::Get(CPos node) const { return infos_[Index(node)]; }
void GridPathGraph::Set(CPos node, const CellInfo& info) { infos_[Index(node)] = info; }

// DensePathGraph.GetPathCostToNode + CalculateCellPathCost (no customCost, no actors).
int32_t GridPathGraph::PathCostToNode(CPos dest, CVec dir) const
{
    const int16_t movementCost = costs_[Index(dest)];
    if (movementCost == kUnreachableCellCost)
        return kPathCostForInvalidPath;

    int32_t cellCost = (dir.x * dir.y != 0) ? int32_t(movementCost) * 46341 / 32768 : movementCost;

    if (laneBias_)
    {
        const int32_t rev = inReverse_ ? 1 : 0;
        const int32_t ux = (dest.X() + rev) & 1;
        const int32_t uy = (dest.Y() + rev) & 1;
        if ((ux == 0 && dir.y < 0) || (ux == 1 && dir.y > 0))
            cellCost += kLaneBiasCost;
        if ((uy == 0 && dir.x < 0) || (uy == 1 && dir.x > 0))
            cellCost += kLaneBiasCost;
    }

    return cellCost;
}

// DensePathGraph.GetConnections
void GridPathGraph::GetConnections(CPos position, std::vector<GraphConnection>* out)
{
    out->clear();
    const CellInfo info = Get(position);
    const int32_t dx = position.X() - info.previousNode.X();
    const int32_t dy = position.Y() - info.previousNode.Y();
    const DirSet& set = kDirected[dy * 3 + dx + 4];

    for (int i = 0; i < set.count; ++i)
    {
        const CVec dir = set.v[i];
        const CPos neighbor = position + dir;
        if (!Contains(neighbor))
            continue;

        const int32_t pathCost = PathCostToNode(neighbor, dir);
        if (pathCost != kPathCostForInvalidPath && Get(neighbor).status != CELL_CLOSED)
        {
            GraphConnection c = { neighbor, pathCost };
            out->push_back(c);
        }
    }
}

} // namespace openra_port
