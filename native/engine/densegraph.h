// engine/densegraph.h -- GridPathGraph / DensePathGraph port.
//   OpenRA.Mods.Common/Pathfinder/{DensePathGraph,GridPathGraph}.cs
//
// Scope: single ground layer (no custom movement layers), flat terrain (the
// checkTerrainHeight=false neighbour table), BlockedByActor.None, no customCost. Per-cell
// movement cost comes from a flat cost array (Locomotor.cellsCost[0]); 0x7FFF = unreachable.
// Actor blocking, custom layers and height discontinuities extend this later.
#ifndef OPENRA_NATIVE_ENGINE_DENSEGRAPH_H
#define OPENRA_NATIVE_ENGINE_DENSEGRAPH_H

#include "pathsearch.h"

namespace openra_port {

static const int16_t kUnreachableCellCost = 0x7FFF; // short.MaxValue

class GridPathGraph : public IPathGraph
{
public:
    // costs: width*height movement costs for the grid [0,width)x[0,height) (TopLeft = 0,0).
    GridPathGraph(const int16_t* costs, int width, int height, bool laneBias, bool inReverse);
    void GetConnections(CPos source, std::vector<GraphConnection>* out);
    CellInfo Get(CPos node) const;
    void Set(CPos node, const CellInfo& info);

private:
    bool Contains(CPos p) const { return p.X() >= 0 && p.X() < width_ && p.Y() >= 0 && p.Y() < height_ && p.Layer() == 0; }
    size_t Index(CPos p) const { return size_t(p.Y()) * width_ + p.X(); }
    int32_t PathCostToNode(CPos dest, CVec dir) const;

    const int16_t* costs_;
    int width_, height_;
    bool laneBias_, inReverse_;
    std::vector<CellInfo> infos_;
};

} // namespace openra_port

#endif
