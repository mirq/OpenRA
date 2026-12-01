// engine/hpf.cpp -- see hpf.h. Each piece cites its C# source; statement order follows it wherever
// the order decides which equal-cost node is expanded or which edge comes first.
#include "hpf.h"
#include <stdio.h> // TEMP

#include "log.h"
#include "moveact.h"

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

inline CPos Cell(int32_t bits)
{
    CPos c;
    c.bits = bits;
    return c;
}

inline int32_t LengthSquared(CPos a, CPos b)
{
    const int32_t dx = a.X() - b.X(), dy = a.Y() - b.Y();
    return dx * dx + dy * dy;
}

bool ContainsCell(const std::vector<CPos>* list, CPos c)
{
    if (!list)
        return false;
    for (size_t i = 0; i < list->size(); ++i)
        if ((*list)[i].bits == c.bits)
            return true;
    return false;
}

// DensePathGraph over the world (Locomotor.MovementCostToEnterCell with the mover and `check`),
// either bounded by a Grid (GridPathGraph) or over the whole map (MapPathGraph). No customCost,
// no ignoreActor, flat map (DirectedNeighbors, never the conservative set).
class WorldPathGraph : public IPathGraph
{
public:
    WorldPathGraph(const MoveWorldCtx& world, const PathMapInfo& map, BlockedByActor check, bool laneBias,
                   bool inReverse, CPos target)
        : world_(world), map_(map), check_(check), laneBias_(laneBias), inReverse_(inReverse), target_(target),
          hasGrid_(false), x0_(0), y0_(0), w_(map.width), h_(map.height), infos_(size_t(map.width) * map.height),
          custom_(NULL)
    {
    }

    void SetCustomCost(PathCellCallback* custom) { custom_ = custom; }

    WorldPathGraph(const MoveWorldCtx& world, const PathMapInfo& map, BlockedByActor check, bool laneBias,
                   bool inReverse, CPos target, int x0, int y0, int x1, int y1)
        : world_(world), map_(map), check_(check), laneBias_(laneBias), inReverse_(inReverse), target_(target),
          hasGrid_(true), x0_(x0), y0_(y0), w_(x1 - x0), h_(y1 - y0), infos_(size_t(x1 - x0) * (y1 - y0)),
          custom_(NULL)
    {
    }

    CellInfo Get(CPos node) const { return infos_[Index(node)]; }
    void Set(CPos node, const CellInfo& info) { infos_[Index(node)] = info; }

    // Locomotor.MovementCostToEnterCell(actor, dest, check, null): cost, or 0x7FFF when blocked.
    int16_t MovementCostToEnterCell(CPos dest) const
    {
        const int16_t cost = map_.CostForCell(dest);
        if (cost == kUnreachableCellCost || !MoveCanEnter(world_, dest, check_))
            return kUnreachableCellCost;
        return cost;
    }

    // DensePathGraph.GetConnections
    void GetConnections(CPos position, std::vector<GraphConnection>* out)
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
            if (hasGrid_ && !GridContains(neighbor)) // GridPathGraph.IsValidNeighbor
                continue;

            const int32_t pathCost = PathCostToNode(neighbor, dir);
            if (pathCost != kPathCostForInvalidPath && Get(neighbor).status != CELL_CLOSED)
            {
                GraphConnection c = { neighbor, pathCost };
                out->push_back(c);
            }
        }
    }

private:
    bool GridContains(CPos p) const { return p.X() >= x0_ && p.X() < x0_ + w_ && p.Y() >= y0_ && p.Y() < y0_ + h_; }
    size_t Index(CPos p) const { return size_t(p.Y() - y0_) * w_ + size_t(p.X() - x0_); }

    // DensePathGraph.GetPathCostToNode + CalculateCellPathCost
    int32_t PathCostToNode(CPos dest, CVec dir) const
    {
        int16_t movementCost = MovementCostToEnterCell(dest);
        // A reversed search may move onto an inaccessible target: it is really the source.
        if (movementCost == kUnreachableCellCost && inReverse_ && dest.bits == target_.bits)
            movementCost = 0;
        if (movementCost == kUnreachableCellCost)
            return kPathCostForInvalidPath;

        int32_t cellCost = (dir.x * dir.y != 0) ? int32_t(movementCost) * 46341 / 32768 : movementCost;
        if (custom_)
        {
            const int32_t customCellCost = custom_->CustomCost(dest);
            if (customCellCost == kPathCostForInvalidPath)
                return kPathCostForInvalidPath;
            cellCost += customCellCost;
        }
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

    const MoveWorldCtx& world_;
    const PathMapInfo& map_;
    BlockedByActor check_;
    bool laneBias_, inReverse_;
    CPos target_;
    bool hasGrid_;
    int x0_, y0_, w_, h_;
    std::vector<CellInfo> infos_;
    PathCellCallback* custom_;
};

class ZeroHeuristic : public IHeuristic
{
public:
    int32_t Estimate(CPos cell, bool knownAccessible) { (void)cell; (void)knownAccessible; return 0; }
};

// PathSearch.ToTargetCell (graph + heuristic + AddInitialCells), as GetLocalPathSearch builds it.
struct LocalSearch
{
    WorldPathGraph graph;
    PathSearch search;

    // Default heuristic: DefaultCostEstimator(locomotor, target).
    LocalSearch(const MoveWorldCtx& world, const PathMapInfo& map, BlockedByActor check, bool laneBias, bool inReverse,
                CPos target, int weight)
        : graph(world, map, check, laneBias, inReverse, target),
          search(&graph, CostEstimator::Make(map.cheapestCost, target), weight, target, NULL)
    {
    }
    LocalSearch(const MoveWorldCtx& world, const PathMapInfo& map, BlockedByActor check, bool laneBias, bool inReverse,
                CPos target, int weight, int x0, int y0, int x1, int y1)
        : graph(world, map, check, laneBias, inReverse, target, x0, y0, x1, y1),
          search(&graph, CostEstimator::Make(map.cheapestCost, target), weight, target, NULL)
    {
    }
    LocalSearch(const MoveWorldCtx& world, const PathMapInfo& map, BlockedByActor check, bool laneBias, bool inReverse,
                CPos target, int weight, IHeuristic* heuristic)
        : graph(world, map, check, laneBias, inReverse, target), search(&graph, heuristic, weight, target)
    {
    }

    // PathSearch.AddInitialCells. A reversed search's source is really a target and must be
    // enterable; C# asks with ignoreSelf = true, which only differs in the mover's own cell, and the
    // reversed sources here are targets that never are that cell (the adjacent shortcut handles it).
    void AddInitialCells(const PathMapInfo& map, const std::vector<CPos>& froms, bool inReverse,
                         PathCellCallback* custom = NULL)
    {
        for (size_t i = 0; i < froms.size(); ++i)
        {
            // CellAllowsMovement (Map.Contains, the custom cost not invalid)
            const int32_t cost = custom && map.Contains(froms[i]) ? custom->CustomCost(froms[i]) : 0;
            if (map.Contains(froms[i]) && cost != kPathCostForInvalidPath &&
                (!inReverse || graph.MovementCostToEnterCell(froms[i]) != kUnreachableCellCost))
                search.AddInitialCell(froms[i], cost);
        }
    }
};

// HierarchicalPathFinder.AbstractGraphWithInsertedEdges: the abstract graph plus bidirectional
// edges between local cells and their abstract nodes, as a supplemental table of changed lists.
class InsertedEdgesGraph
{
public:
    InsertedEdgesGraph(const HierarchicalPathFinder& hpf) : hpf_(hpf) {}

    void InsertEdgeAsBidirectional(CPos localCell, CPos abstractCell)
    {
        static const std::vector<GraphConnection> kEmpty;
        const std::vector<GraphConnection>* found = hpf_.AbstractEdges(abstractCell);
        const std::vector<GraphConnection>& edges = found ? *found : kEmpty;

        std::vector<GraphConnection> local;
        for (size_t i = 0; i < edges.size(); ++i)
        {
            GraphConnection c = { edges[i].destination, hpf_.Estimate(localCell, edges[i].destination) };
            local.push_back(c);
        }
        GraphConnection toAbstract = { abstractCell, hpf_.Estimate(localCell, abstractCell) };
        local.push_back(toAbstract);
        Assign(localCell, local);

        std::vector<GraphConnection> abstractChanged = Changed(abstractCell) ? *Changed(abstractCell) : edges;
        GraphConnection toLocal = { localCell, hpf_.Estimate(abstractCell, localCell) };
        abstractChanged.push_back(toLocal);
        Assign(abstractCell, abstractChanged);

        for (size_t i = 0; i < edges.size(); ++i)
        {
            const CPos dest = edges[i].destination;
            std::vector<GraphConnection> connChanged = Changed(dest) ? *Changed(dest) : *hpf_.AbstractEdges(dest);
            GraphConnection back = { localCell, hpf_.Estimate(dest, localCell) };
            connChanged.push_back(back);
            Assign(dest, connChanged);
        }
    }

    // GetConnections
    static void Edges(void* context, CPos position, std::vector<GraphConnection>* out)
    {
        const InsertedEdgesGraph* g = static_cast<const InsertedEdgesGraph*>(context);
        const std::vector<GraphConnection>* changed = g->Changed(position);
        if (changed)
            *out = *changed;
        else if (const std::vector<GraphConnection>* edges = g->hpf_.AbstractEdges(position))
            *out = *edges;
    }

private:
    const std::vector<GraphConnection>* Changed(CPos c) const
    {
        for (size_t i = 0; i < keys_.size(); ++i)
            if (keys_[i].bits == c.bits)
                return &lists_[i];
        return NULL;
    }
    void Assign(CPos c, const std::vector<GraphConnection>& list)
    {
        for (size_t i = 0; i < keys_.size(); ++i)
            if (keys_[i].bits == c.bits)
            {
                lists_[i] = list;
                return;
            }
        keys_.push_back(c);
        lists_.push_back(list);
    }

    const HierarchicalPathFinder& hpf_;
    std::vector<CPos> keys_;
    std::vector<std::vector<GraphConnection> > lists_;
};

// HierarchicalPathFinder.Heuristic: the cost along an abstract search running the other way.
class AbstractHeuristic : public IHeuristic
{
public:
    AbstractHeuristic(const HierarchicalPathFinder& hpf, PathSearch& abstractSearch,
                      const std::vector<CPos>* sources, const std::vector<CPos>* unpathableNodes)
        : hpf_(hpf), search_(abstractSearch), sources_(sources), unpathable_(unpathableNodes)
    {
    }

    int32_t Estimate(CPos cell, bool knownAccessible)
    {
        // An unreachable source's neighbour may lead into an area cut off from the target.
        if (ContainsCell(unpathable_, cell))
            return kPathCostForInvalidPath;

        int32_t maybeAbstractCell = hpf_.AbstractCellForLocalCell(cell, !knownAccessible);
        if (maybeAbstractCell == HierarchicalPathFinder::kNone)
        {
            // An unreachable source cell: use one of its reachable neighbours instead.
            if (ContainsCell(sources_, cell))
            {
                for (int i = 0; i < 8; ++i)
                {
                    const CPos adjacentCell = cell + kCVecDirections[i];
                    if (!hpf_.MovementAllowedBetweenCells(cell, adjacentCell) || ContainsCell(unpathable_, adjacentCell))
                        continue;
                    maybeAbstractCell = hpf_.AbstractCellForLocalCell(adjacentCell, true);
                    if (maybeAbstractCell != HierarchicalPathFinder::kNone)
                        break;
                }
            }

            if (maybeAbstractCell == HierarchicalPathFinder::kNone)
            {
                // C# throws: the abstract graph and the local search disagree about reachability.
                LogLine("hpf: cell %d,%d failed lookup for an abstract cell", cell.X(), cell.Y());
                return kPathCostForInvalidPath;
            }
        }

        const CPos abstractCell = Cell(maybeAbstractCell);
        IPathGraph* graph = search_.Graph();
        CellInfo info = graph->Get(abstractCell);

        // Expand the abstract search only if we have yet to get a route to the abstract cell.
        if (info.status != CELL_CLOSED)
        {
            search_.SetTarget(abstractCell);
            if (!search_.ExpandToTarget())
            {
                LogLine("hpf: abstract cell %d,%d failed to route", abstractCell.X(), abstractCell.Y());
                return kPathCostForInvalidPath;
            }
            info = graph->Get(abstractCell);
        }

        const CPos abstractNode = info.previousNode; // single layer: never a layer transition

        // nodeForCostLookup: the first abstract cell to ask for a node decides its cached answer.
        CPos abstractNodeForCost;
        bool cached = false;
        for (size_t i = 0; i < memoKeys_.size() && !cached; ++i)
            if (memoKeys_[i].bits == abstractNode.bits)
            {
                abstractNodeForCost = memoValues_[i];
                cached = true;
            }
        if (!cached)
        {
            abstractNodeForCost = AbstractNodeForCost(graph, abstractCell, abstractNode);
            memoKeys_.push_back(abstractNode);
            memoValues_.push_back(abstractNodeForCost);
        }

        return graph->Get(abstractNodeForCost).costSoFar + hpf_.Estimate(cell, abstractNodeForCost);
    }

private:
    // HierarchicalPathFinder.AbstractNodeForCost: the furthest node along the abstract path that
    // can be reached in a straight line without leaving the grids of the path so far.
    CPos AbstractNodeForCost(IPathGraph* graph, CPos abstractCell, CPos abstractNode) const
    {
        std::vector<CPos> abstractNodesAlongPath;
        for (;;)
        {
            const CPos previousAbstractNode = graph->Get(abstractNode).previousNode;
            if (previousAbstractNode.bits == abstractNode.bits)
                break;

            bool intersectsAllNodes = true;
            abstractNodesAlongPath.push_back(abstractNode);
            for (size_t i = 0; i < abstractNodesAlongPath.size(); ++i)
                if (!hpf_.GridIntersectsLine(abstractNodesAlongPath[i], abstractCell, previousAbstractNode))
                {
                    intersectsAllNodes = false;
                    break;
                }

            if (!intersectsAllNodes)
                break;

            abstractNode = previousAbstractNode;
        }
        return abstractNode;
    }

    const HierarchicalPathFinder& hpf_;
    PathSearch& search_;
    const std::vector<CPos>* sources_;
    const std::vector<CPos>* unpathable_;
    std::vector<CPos> memoKeys_, memoValues_;
};

// Exts.WindingDirectionTest / LinesIntersect
int WindingDirection(int v0x, int v0y, int v1x, int v1y, int px, int py)
{
    const int32_t v = (v1x - v0x) * (py - v0y) - (px - v0x) * (v1y - v0y);
    return v > 0 ? 1 : v < 0 ? -1 : 0;
}

bool LinesIntersect(int ax, int ay, int bx, int by, int cx, int cy, int dx, int dy)
{
    return WindingDirection(cx, cy, dx, dy, ax, ay) != WindingDirection(cx, cy, dx, dy, bx, by) &&
           WindingDirection(ax, ay, bx, by, cx, cy) != WindingDirection(ax, ay, bx, by, dx, dy);
}

} // namespace

int16_t PathMapInfo::CostForCell(CPos c) const
{
    if (c.Layer() != 0 || c.X() < 0 || c.Y() < 0 || c.X() >= width || c.Y() >= height || !Contains(c))
        return kUnreachableCellCost; // Locomotor.MovementCostForCell: !Map.Contains
    return costs[size_t(c.Y()) * width + c.X()];
}

const int HierarchicalPathFinder::kGridSize;
const int32_t HierarchicalPathFinder::kNone;

// ---- construction (HierarchicalPathFinder ctor, BuildGrids, BuildCostTable, RebuildDomains) ----

HierarchicalPathFinder::HierarchicalPathFinder(const PathMapInfo& map, const std::vector<CPos>* blockingCells)
    : map_(map)
{
    const size_t cells = size_t(map.width) * map.height;
    if (blockingCells)
    {
        blocking_.assign(cells, 0);
        for (size_t i = 0; i < blockingCells->size(); ++i)
            blocking_[size_t((*blockingCells)[i].Y()) * map.width + (*blockingCells)[i].X()] = 1;
    }

    // BuildGrids: mapBounds = (0,0)..MapSize on a rectangular grid.
    gridXs_ = (map.width + kGridSize - 1) / kGridSize; // Exts.IntegerDivisionRoundingAwayFromZero
    gridYs_ = (map.height + kGridSize - 1) / kGridSize;
    grids_.resize(size_t(gridXs_) * gridYs_);
    gridDirty_.assign(grids_.size(), 0);
    localToAbstract_.assign(cells, kNone);
    for (int gridX = 0; gridX < map.width; gridX += kGridSize)
        for (int gridY = 0; gridY < map.height; gridY += kGridSize)
            BuildGrid(gridX, gridY);

    // BuildCostTable
    edgeSlot_.assign(cells, -1);
    for (int gridX = 0; gridX < map.width; gridX += kGridSize)
        for (int gridY = 0; gridY < map.height; gridY += kGridSize)
            AddAbstractEdgesForGrid(gridX, gridY, NULL);

    BuildDomains();
}

// ---- incremental update (RequireBlockingRefreshInCell, RequireCostRefreshInCell, RebuildDirtyGrids) ----

void HierarchicalPathFinder::SetCellBlocking(CPos cell, bool blocking)
{
    if (blocking_.empty())
        return;
    uint8_t& b = blocking_[size_t(cell.Y()) * map_.width + cell.X()];
    if (b == (blocking ? 1 : 0))
        return;
    b = blocking ? 1 : 0;
    const int g = GridIndex(cell);
    if (!gridDirty_[size_t(g)])
    {
        gridDirty_[size_t(g)] = 1;
        dirtyGrids_.push_back(g);
    }
}

void HierarchicalPathFinder::RequireCostRefreshInCell(CPos cell, int16_t oldCost, int16_t newCost)
{
    if ((oldCost == kUnreachableCellCost) == (newCost == kUnreachableCellCost))
        return;
    const int g = GridIndex(cell);
    if (!gridDirty_[size_t(g)])
    {
        gridDirty_[size_t(g)] = 1;
        dirtyGrids_.push_back(g);
    }
}

// HierarchicalPathFinder.RebuildDirtyGrids, then RebuildDomains (C# runs it lazily at the next domain
// lookup; the domains depend only on the graph, and only their equality is used).
void HierarchicalPathFinder::RebuildDirty()
{
    std::vector<int32_t> oldNodes;
    for (size_t d = 0; d < dirtyGrids_.size(); ++d)
    {
        const int g = dirtyGrids_[d];
        GridNodes(g, &oldNodes);
        const int gridX = g % gridXs_ * kGridSize, gridY = g / gridXs_ * kGridSize;
        BuildGrid(gridX, gridY);
        RebuildCostTable(gridX, gridY, oldNodes);
        gridDirty_[size_t(g)] = 0;
    }
    dirtyGrids_.clear();
    BuildDomains();
    SelfCheck(); // TEMP
}

// TEMP: the incremental state equals a fresh build
void HierarchicalPathFinder::SelfCheck() const
{
    static long checks = 0, bad = 0;
    std::vector<CPos> cells;
    for (int y = 0; y < map_.height; ++y)
        for (int x = 0; x < map_.width; ++x)
            if (IsBlocking(CPos::Make(x, y, 0)))
                cells.push_back(CPos::Make(x, y, 0));
    HierarchicalPathFinder f(map_, blocking_.empty() ? NULL : &cells);
    bool ok = true;
    for (size_t g = 0; g < grids_.size(); ++g)
        if (grids_[g].hasSingle != f.grids_[g].hasSingle || (grids_[g].hasSingle && grids_[g].single.bits != f.grids_[g].single.bits))
            ok = false;
    std::vector<int32_t> dmap(f.domain_.size() + 1, -2), rmap(f.domain_.size() + 1, -2);
    for (size_t c = 0; c < localToAbstract_.size(); ++c)
    {
        if (localToAbstract_[c] != f.localToAbstract_[c])
            ok = false;
        const std::vector<GraphConnection>* a = (edgeSlot_[c] < 0) ? NULL : &edges_[size_t(edgeSlot_[c])];
        const std::vector<GraphConnection>* b = (f.edgeSlot_[c] < 0) ? NULL : &f.edges_[size_t(f.edgeSlot_[c])];
        if ((a == NULL) != (b == NULL))
            ok = false;
        else if (a)
        {
            if (a->size() != b->size())
                ok = false;
            else
                for (size_t e = 0; e < a->size(); ++e)
                    if ((*a)[e].destination.bits != (*b)[e].destination.bits || (*a)[e].cost != (*b)[e].cost)
                        ok = false;
        }
        if ((domain_[c] < 0) != (f.domain_[c] < 0))
            ok = false;
        else if (domain_[c] >= 0)
        {
            if (dmap[size_t(domain_[c])] == -2)
                dmap[size_t(domain_[c])] = f.domain_[c];
            else if (dmap[size_t(domain_[c])] != f.domain_[c])
                ok = false;
            if (rmap[size_t(f.domain_[c])] == -2)
                rmap[size_t(f.domain_[c])] = domain_[c];
            else if (rmap[size_t(f.domain_[c])] != domain_[c])
                ok = false;
        }
    }
    ++checks;
    if (!ok)
        ++bad;
    fprintf(stderr, "HPFCHECK %ld checks %ld bad\n", checks, bad);
}

// HierarchicalPathFinder.RebuildCostTable: drop the grid's old abstract nodes, add the grid's edges,
// then recompute the edges of the 8 adjacent grids (nodes left without edges leave the graph).
void HierarchicalPathFinder::RebuildCostTable(int gridX, int gridY, const std::vector<int32_t>& oldNodes)
{
    for (size_t n = 0; n < oldNodes.size(); ++n)
        RemoveEdges(oldNodes[n]);

    AddAbstractEdgesForGrid(gridX, gridY, NULL);

    std::vector<int32_t> nodes, keys;
    for (int d = 0; d < 8; ++d)
    {
        const CPos adjacentGrid = CPos::Make(gridX, gridY, 0) + CVec::Make(kGridSize * kCVecDirections[d].x, kGridSize * kCVecDirections[d].y);
        if (adjacentGrid.X() < 0 || adjacentGrid.Y() < 0 || adjacentGrid.X() >= map_.width || adjacentGrid.Y() >= map_.height)
            continue; // mapBounds.Contains

        GridNodes(GridIndex(adjacentGrid), &nodes);
        keys.clear();
        AddAbstractEdgesForGrid(adjacentGrid.X(), adjacentGrid.Y(), &keys);
        for (size_t n = 0; n < nodes.size(); ++n)
        {
            bool connected = false;
            for (size_t k = 0; k < keys.size() && !connected; ++k)
                connected = keys[k] == nodes[n];
            if (!connected)
                RemoveEdges(nodes[n]);
        }
    }
}

// GridInfo.CopyAbstractCellsInto (as a list; only membership is used)
void HierarchicalPathFinder::GridNodes(int gridIndex, std::vector<int32_t>* out) const
{
    out->clear();
    const GridInfo& info = grids_[size_t(gridIndex)];
    if (info.hasSingle)
    {
        out->push_back(info.single.bits);
        return;
    }
    const int gridX = gridIndex % gridXs_ * kGridSize, gridY = gridIndex / gridXs_ * kGridSize;
    for (int y = gridY; y < gridY + kGridSize && y < map_.height; ++y)
        for (int x = gridX; x < gridX + kGridSize && x < map_.width; ++x)
        {
            const int32_t node = localToAbstract_[size_t(y) * map_.width + x];
            if (node == kNone)
                continue;
            bool seen = false;
            for (size_t n = 0; n < out->size() && !seen; ++n)
                seen = (*out)[n] == node;
            if (!seen)
                out->push_back(node);
        }
}

// abstractGraph[key] = list (Add or replace)
void HierarchicalPathFinder::SetEdges(CPos key, const std::vector<GraphConnection>& list)
{
    int32_t& slot = edgeSlot_[size_t(key.Y()) * map_.width + key.X()];
    if (slot < 0)
    {
        if (!freeSlots_.empty())
        {
            slot = freeSlots_.back();
            freeSlots_.pop_back();
        }
        else
        {
            slot = int32_t(edges_.size());
            edges_.push_back(std::vector<GraphConnection>());
        }
    }
    edges_[size_t(slot)] = list;
}

// abstractGraph.Remove(key)
void HierarchicalPathFinder::RemoveEdges(int32_t key)
{
    const CPos c = Cell(key);
    int32_t& slot = edgeSlot_[size_t(c.Y()) * map_.width + c.X()];
    if (slot < 0)
        return;
    edges_[size_t(slot)].clear();
    freeSlots_.push_back(slot);
    slot = -1;
}

// HierarchicalPathFinder.CellIsAccessible
bool HierarchicalPathFinder::CellIsAccessible(CPos cell) const
{
    return map_.CostForCell(cell) != kUnreachableCellCost && !IsBlocking(cell);
}

// HierarchicalPathFinder.MovementAllowedBetweenCells (flat map: only the destination matters)
bool HierarchicalPathFinder::MovementAllowedBetweenCells(CPos accessibleSrc, CPos dest) const
{
    (void)accessibleSrc;
    return CellIsAccessible(dest);
}

int32_t HierarchicalPathFinder::Estimate(CPos a, CPos b) const
{
    return CostEstimator::Make(map_.cheapestCost, b).Estimate(a);
}

const std::vector<GraphConnection>* HierarchicalPathFinder::AbstractEdges(CPos node) const
{
    if (node.X() < 0 || node.Y() < 0 || node.X() >= map_.width || node.Y() >= map_.height)
        return NULL;
    const int32_t slot = edgeSlot_[size_t(node.Y()) * map_.width + node.X()];
    return slot < 0 ? NULL : &edges_[size_t(slot)];
}

// GridInfo.AbstractCellForLocalCell (accessibleCheck false = the NoAccessibleCheck variant).
int32_t HierarchicalPathFinder::AbstractCellForLocalCell(CPos cell, bool accessibleCheck) const
{
    const GridInfo& grid = grids_[size_t(GridIndex(cell))];
    if (grid.hasSingle)
    {
        if (accessibleCheck && !CellIsAccessible(cell))
            return kNone;
        return grid.single.bits;
    }
    return localToAbstract_[size_t(cell.Y()) * map_.width + cell.X()];
}

// HierarchicalPathFinder.BuildGrid. The C# region search (ExpandAll of a None-blocked local
// search over the grid) reaches exactly the 8-connected accessible cells: costs depend only on the
// destination on a flat map, so the directed-neighbour pruning loses no cell. The abstract cell
// choice is order independent, so a plain flood fill gives the same regions and nodes.
void HierarchicalPathFinder::BuildGrid(int gridX, int gridY)
{
    const int x1 = gridX + kGridSize < map_.width ? gridX + kGridSize : map_.width;
    const int y1 = gridY + kGridSize < map_.height ? gridY + kGridSize : map_.height;
    GridInfo& info = grids_[size_t(GridIndex(CPos::Make(gridX, gridY, 0)))];
    info.hasSingle = false;
    for (int y = gridY; y < y1; ++y) // a rebuilt grid starts with an empty localCellToAbstractCell
        for (int x = gridX; x < x1; ++x)
            localToAbstract_[size_t(y) * map_.width + x] = kNone;

    std::vector<CPos> accessible; // insertion order (y, then x): HashSet.First() = earliest remaining
    for (int y = gridY; y < y1; ++y)
        for (int x = gridX; x < x1; ++x)
            if (CellIsAccessible(CPos::Make(x, y, 0)))
                accessible.push_back(CPos::Make(x, y, 0));

    const int gw = x1 - gridX;
    std::vector<uint8_t> done(size_t(gw) * (y1 - gridY), 0); // in a region already
    size_t remaining = accessible.size();
    bool hasPopulated = false;
    for (size_t first = 0; remaining > 0; ++first)
    {
        const CPos src = accessible[first];
        if (done[size_t(src.Y() - gridY) * gw + (src.X() - gridX)])
            continue;

        std::vector<CPos> region(1, src);
        done[size_t(src.Y() - gridY) * gw + (src.X() - gridX)] = 1;
        for (size_t r = 0; r < region.size(); ++r)
            for (int d = 0; d < 8; ++d)
            {
                const CPos n = region[r] + kCVecDirections[d];
                if (n.X() < gridX || n.X() >= x1 || n.Y() < gridY || n.Y() >= y1)
                    continue;
                uint8_t& seen = done[size_t(n.Y() - gridY) * gw + (n.X() - gridX)];
                if (!seen && CellIsAccessible(n))
                {
                    seen = 1;
                    region.push_back(n);
                }
            }
        remaining -= region.size();

        // AbstractCellForLocalCells: the region cell nearest the middle of its bounding box,
        // ties to the leftmost, then topmost.
        int minX = 0x7FFFFFFF, minY = 0x7FFFFFFF, maxX = -0x7FFFFFFF - 1, maxY = -0x7FFFFFFF - 1;
        for (size_t r = 0; r < region.size(); ++r)
        {
            minX = region[r].X() < minX ? region[r].X() : minX;
            minY = region[r].Y() < minY ? region[r].Y() : minY;
            maxX = region[r].X() > maxX ? region[r].X() : maxX;
            maxY = region[r].Y() > maxY ? region[r].Y() : maxY;
        }
        const CPos desired = CPos::Make(minX + (maxX - minX) / 2, minY + (maxY - minY) / 2, 0);
        CPos abstractCell = desired;
        int32_t distance = 0x7FFFFFFF;
        for (size_t r = 0; r < region.size(); ++r)
        {
            const CPos cell = region[r];
            const int32_t newDistance = LengthSquared(cell, desired);
            if (distance > newDistance || (distance == newDistance && abstractCell.X() > cell.X()) ||
                (distance == newDistance && abstractCell.X() == cell.X() && abstractCell.Y() > cell.Y()))
            {
                distance = newDistance;
                abstractCell = cell;
            }
        }

        if (!hasPopulated && remaining == 0)
        {
            info.hasSingle = true;
            info.single = abstractCell;
        }
        else
        {
            hasPopulated = true;
            for (size_t r = 0; r < region.size(); ++r)
                localToAbstract_[size_t(region[r].Y()) * map_.width + region[r].X()] = abstractCell.bits;
        }
    }
}

// HierarchicalPathFinder.GetAbstractEdgesForGrid + BuildCostTable's abstractGraph.Add: the edges
// in HashSet insertion order, grouped by source in first-occurrence order (GroupBy).
void HierarchicalPathFinder::AddAbstractEdgesForGrid(int gridX, int gridY, std::vector<int32_t>* keys)
{
    std::vector<int32_t> src, dst; // the ordered (Src, Dst) set

    // Top, Left, Bottom, Right: AddAbstractEdges(xIncrement, yIncrement, adjacentVec, offset)
    static const int kSides[4][6] = {
        { 1, kGridSize, 0, -1, 0, 0 },
        { kGridSize, 1, -1, 0, 0, 0 },
        { 1, kGridSize, 0, 1, 0, kGridSize - 1 },
        { kGridSize, 1, 1, 0, kGridSize - 1, 0 },
    };
    for (int s = 0; s < 4; ++s)
    {
        const int xIncrement = kSides[s][0], yIncrement = kSides[s][1];
        const CVec adjacentVec = CVec::Make(kSides[s][2], kSides[s][3]);
        const int startX = gridX + kSides[s][4], startY = gridY + kSides[s][5];
        for (int y = startY; y < startY + kGridSize; y += yIncrement)
            for (int x = startX; x < startX + kGridSize; x += xIncrement)
            {
                const CPos cell = CPos::Make(x, y, 0);
                if (!CellIsAccessible(cell))
                    continue;

                const CPos adjacentCell = cell + adjacentVec;
                for (int i = -1; i <= 1; ++i)
                {
                    const CPos candidateCell = adjacentCell + CVec::Make(i * adjacentVec.y, i * adjacentVec.x);
                    // AddEdgesIfMovementAllowedBetweenCells
                    if (!MovementAllowedBetweenCells(cell, candidateCell))
                        continue;
                    const int32_t abstractCell = AbstractCellForLocalCell(cell, false);
                    if (abstractCell == kNone)
                        continue;
                    const int32_t abstractCellAdjacent = AbstractCellForLocalCell(candidateCell, false);
                    if (abstractCellAdjacent == kNone)
                        continue;
                    bool present = false;
                    for (size_t e = 0; e < src.size() && !present; ++e)
                        present = src[e] == abstractCell && dst[e] == abstractCellAdjacent;
                    if (!present)
                    {
                        src.push_back(abstractCell);
                        dst.push_back(abstractCellAdjacent);
                    }
                }
            }
    }

    std::vector<uint8_t> grouped(src.size(), 0);
    for (size_t e = 0; e < src.size(); ++e)
    {
        if (grouped[e])
            continue;
        const CPos key = Cell(src[e]);
        std::vector<GraphConnection> list;
        for (size_t f = e; f < src.size(); ++f)
            if (src[f] == src[e])
            {
                grouped[f] = 1;
                GraphConnection c = { Cell(dst[f]), Estimate(key, Cell(dst[f])) };
                list.push_back(c);
            }
        SetEdges(key, list);
        if (keys)
            keys->push_back(key.bits);
    }
}

// HierarchicalPathFinder.RebuildDomains: abstract nodes connected through the abstract graph
// share a domain (the numbering differs from C#; only equality is ever used).
void HierarchicalPathFinder::BuildDomains()
{
    domain_.assign(size_t(map_.width) * map_.height, -1);
    std::vector<CPos> nodes;
    for (size_t g = 0; g < grids_.size(); ++g)
        if (grids_[g].hasSingle)
            nodes.push_back(grids_[g].single);
    for (size_t c = 0; c < localToAbstract_.size(); ++c)
        if (localToAbstract_[c] != kNone)
            nodes.push_back(Cell(localToAbstract_[c]));

    int32_t next = 0;
    for (size_t n = 0; n < nodes.size(); ++n)
    {
        const size_t start = size_t(nodes[n].Y()) * map_.width + nodes[n].X();
        if (domain_[start] >= 0)
            continue;
        std::vector<CPos> queue(1, nodes[n]);
        domain_[start] = next;
        for (size_t q = 0; q < queue.size(); ++q)
        {
            const std::vector<GraphConnection>* edges = AbstractEdges(queue[q]);
            for (size_t e = 0; edges && e < edges->size(); ++e)
            {
                const CPos d = (*edges)[e].destination;
                int32_t& dom = domain_[size_t(d.Y()) * map_.width + d.X()];
                if (dom < 0)
                {
                    dom = next;
                    queue.push_back(d);
                }
            }
        }
        ++next;
    }
}

// Grid.IntersectsLine of GetGrid(nodeInGrid, mapBounds)
bool HierarchicalPathFinder::GridIntersectsLine(CPos nodeInGrid, CPos start, CPos end) const
{
    const int tlx = nodeInGrid.X() / kGridSize * kGridSize, tly = nodeInGrid.Y() / kGridSize * kGridSize;
    const int brx = tlx + (map_.width - tlx < kGridSize ? map_.width - tlx : kGridSize);
    const int bry = tly + (map_.height - tly < kGridSize ? map_.height - tly : kGridSize);
    const int sx = start.X(), sy = start.Y(), ex = end.X(), ey = end.Y();
    return LinesIntersect(sx, sy, ex, ey, tlx, tly, brx, tly) || LinesIntersect(sx, sy, ex, ey, tlx, tly, tlx, bry) ||
           LinesIntersect(sx, sy, ex, ey, tlx, bry, brx, bry) || LinesIntersect(sx, sy, ex, ey, brx, tly, brx, bry);
}

// ---- searches ----

// HierarchicalPathFinder.FindPath(self, sources, target, ...): unidirectional, guided by an
// abstract search from the target.
bool HierarchicalPathFinder::PathExists(CPos source, CPos target) const
{
    if (!map_.Contains(source) || !map_.Contains(target))
        return false;
    RebuildDirtyGrids(); // RebuildDomains
    const int32_t targetAbstractCell = AbstractCellForLocalCell(target, true);
    if (targetAbstractCell == kNone)
        return false;
    const CPos ta = Cell(targetAbstractCell);
    const int32_t targetDomain = domain_[size_t(ta.Y()) * map_.width + ta.X()];
    const int32_t sourceAbstractCell = AbstractCellForLocalCell(source, true);
    if (sourceAbstractCell != kNone)
    {
        const CPos sa = Cell(sourceAbstractCell);
        return domain_[size_t(sa.Y()) * map_.width + sa.X()] == targetDomain;
    }
    for (int d = 0; d < 8; ++d)
    {
        const CPos adjacentSource = source + kCVecDirections[d];
        if (!MovementAllowedBetweenCells(source, adjacentSource))
            continue;
        const int32_t adjacentAbstractCell = AbstractCellForLocalCell(adjacentSource, true);
        if (adjacentAbstractCell == kNone)
            continue;
        const CPos aa = Cell(adjacentAbstractCell);
        if (domain_[size_t(aa.Y()) * map_.width + aa.X()] == targetDomain)
            return true;
    }
    return false;
}

std::vector<CPos> HierarchicalPathFinder::FindPath(const MoveWorldCtx& world, const std::vector<CPos>& sources,
                                                   CPos target, BlockedByActor check, int heuristicWeightPercentage,
                                                   bool laneBias, bool inReverse, PathCellCallback* custom) const
{
    std::vector<CPos> noPath;
    if (!map_.Contains(target))
        return noPath;

    RebuildDirtyGrids();
    const int32_t targetAbstractCell = AbstractCellForLocalCell(target, true);
    if (targetAbstractCell == kNone)
        return noPath;
    const int32_t targetDomain = domain_[size_t(Cell(targetAbstractCell).Y()) * map_.width + Cell(targetAbstractCell).X()];

    std::vector<CPos> sourcesWithPathableNodes; // HashSet, insertion order
    std::vector<CPos> sourceEdgeLocal, sourceEdgeAbstract;
    std::vector<CPos> unpathableNodes;
    bool haveUnpathable = false;
    for (size_t s = 0; s < sources.size(); ++s)
    {
        const CPos source = sources[s];
        if (!map_.Contains(source))
            continue;

        const int32_t sourceAbstractCell = AbstractCellForLocalCell(source, true);
        if (sourceAbstractCell != kNone)
        {
            const CPos sa = Cell(sourceAbstractCell);
            if (domain_[size_t(sa.Y()) * map_.width + sa.X()] != targetDomain)
                continue;
            if (!ContainsCell(&sourcesWithPathableNodes, source))
                sourcesWithPathableNodes.push_back(source);
            if (source.bits != sa.bits)
            {
                sourceEdgeLocal.push_back(source);
                sourceEdgeAbstract.push_back(sa);
            }
            continue;
        }

        // An unreachable source: edges from its reachable neighbours instead.
        for (int d = 0; d < 8; ++d)
        {
            const CPos adjacentSource = source + kCVecDirections[d];
            if (!MovementAllowedBetweenCells(source, adjacentSource))
                continue;
            const int32_t adjacentAbstractCell = AbstractCellForLocalCell(adjacentSource, true);
            if (adjacentAbstractCell == kNone)
                continue;
            const CPos aa = Cell(adjacentAbstractCell);
            if (domain_[size_t(aa.Y()) * map_.width + aa.X()] != targetDomain)
            {
                haveUnpathable = true;
                unpathableNodes.push_back(adjacentSource);
                continue;
            }
            if (!ContainsCell(&sourcesWithPathableNodes, source))
                sourcesWithPathableNodes.push_back(source);
            if (adjacentSource.bits != aa.bits)
            {
                sourceEdgeLocal.push_back(adjacentSource);
                sourceEdgeAbstract.push_back(aa);
            }
        }
    }

    if (sourcesWithPathableNodes.empty())
        return noPath;

    InsertedEdgesGraph fullGraph(*this);
    for (size_t e = 0; e < sourceEdgeLocal.size(); ++e)
        fullGraph.InsertEdgeAsBidirectional(sourceEdgeLocal[e], sourceEdgeAbstract[e]);
    if (target.bits != targetAbstractCell)
        fullGraph.InsertEdgeAsBidirectional(target, Cell(targetAbstractCell));

    SparsePathGraph reverseGraph(&InsertedEdgesGraph::Edges, &fullGraph);
    PathSearch reverseAbstractSearch(&reverseGraph, CostEstimator::Make(map_.cheapestCost, target), 100, target, NULL);
    reverseAbstractSearch.AddInitialCell(target);

    AbstractHeuristic heuristic(*this, reverseAbstractSearch, &sourcesWithPathableNodes,
                                haveUnpathable ? &unpathableNodes : NULL);
    LocalSearch fromSrc(world, map_, check, laneBias, inReverse, target, heuristicWeightPercentage, &heuristic);
    fromSrc.graph.SetCustomCost(custom);
    fromSrc.AddInitialCells(map_, sourcesWithPathableNodes, inReverse, custom);
    return fromSrc.search.FindPath();
}

// HierarchicalPathFinder.FindPath(self, source, target, ...): a local search when close, else
// a bidirectional search guided by abstract searches in both directions.
std::vector<CPos> HierarchicalPathFinder::FindPath(const MoveWorldCtx& world, CPos source, CPos target,
                                                   BlockedByActor check, int heuristicWeightPercentage,
                                                   bool laneBias, bool inReverse) const
{
    std::vector<CPos> noPath;
    const int CloseGridDistance = 2;
    if (LengthSquared(target, source) < kGridSize * kGridSize * CloseGridDistance * CloseGridDistance &&
        source.Layer() == target.Layer())
    {
        const int x0 = (source.X() < target.X() ? source.X() : target.X()) - kGridSize / 2;
        const int y0 = (source.Y() < target.Y() ? source.Y() : target.Y()) - kGridSize / 2;
        const int x1 = (source.X() > target.X() ? source.X() : target.X()) + kGridSize / 2;
        const int y1 = (source.Y() > target.Y() ? source.Y() : target.Y()) + kGridSize / 2;

        // Short paths use weight 100: the shortest path within the area.
        LocalSearch search(world, map_, check, laneBias, inReverse, target, 100, x0, y0, x1, y1);
        search.AddInitialCells(map_, std::vector<CPos>(1, source), inReverse);
        const std::vector<CPos> localPath = search.search.FindPath();
        if (!localPath.empty())
            return localPath;
    }

    RebuildDirtyGrids();
    const int32_t targetAbstractCell = AbstractCellForLocalCell(target, true);
    if (targetAbstractCell == kNone)
        return noPath;

    // An unreachable source may still have a path from a neighbour: the other overload.
    const int32_t sourceAbstractCell = AbstractCellForLocalCell(source, true);
    if (sourceAbstractCell == kNone)
        return FindPath(world, std::vector<CPos>(1, source), target, check, heuristicWeightPercentage, laneBias, inReverse);

    const CPos ta = Cell(targetAbstractCell), sa = Cell(sourceAbstractCell);
    if (domain_[size_t(ta.Y()) * map_.width + ta.X()] != domain_[size_t(sa.Y()) * map_.width + sa.X()])
        return noPath;

    InsertedEdgesGraph fullGraph(*this);
    if (source.bits != sa.bits)
        fullGraph.InsertEdgeAsBidirectional(source, sa);
    if (target.bits != ta.bits)
        fullGraph.InsertEdgeAsBidirectional(target, ta);

    SparsePathGraph forwardGraph(&InsertedEdgesGraph::Edges, &fullGraph);
    PathSearch forwardAbstractSearch(&forwardGraph, CostEstimator::Make(map_.cheapestCost, target), 100, target, NULL);
    forwardAbstractSearch.AddInitialCell(source);
    if (!forwardAbstractSearch.ExpandToTarget())
        return noPath;

    SparsePathGraph reverseGraph(&InsertedEdgesGraph::Edges, &fullGraph);
    PathSearch reverseAbstractSearch(&reverseGraph, CostEstimator::Make(map_.cheapestCost, source), 100, source, NULL);
    reverseAbstractSearch.AddInitialCell(target);
    reverseAbstractSearch.ExpandToTarget();

    AbstractHeuristic fromSrcHeuristic(*this, reverseAbstractSearch, NULL, NULL);
    AbstractHeuristic fromDestHeuristic(*this, forwardAbstractSearch, NULL, NULL);
    LocalSearch fromSrc(world, map_, check, laneBias, inReverse, target, heuristicWeightPercentage, &fromSrcHeuristic);
    fromSrc.AddInitialCells(map_, std::vector<CPos>(1, source), inReverse);
    LocalSearch fromDest(world, map_, check, laneBias, !inReverse, source, heuristicWeightPercentage, &fromDestHeuristic);
    fromDest.AddInitialCells(map_, std::vector<CPos>(1, target), !inReverse);
    return PathSearch::FindBidiPath(fromDest.search, fromSrc.search);
}

// PathFinder.FindPathToTarget, single source, inReverse false.
std::vector<CPos> FindPathToTargetCell(const MoveWorldCtx& world, CPos source, CPos target, BlockedByActor check,
                                       bool laneBias)
{
    std::vector<CPos> noPath;
    const HierarchicalPathFinder* hpf = check == BLOCK_NONE ? world.hpfNone : world.hpfImmovable;
    const PathMapInfo& map = hpf->Map();

    // An inaccessible target: bail early.
    if (!map.Contains(target) || map.CostForCell(target) == kUnreachableCellCost || !MoveCanEnter(world, target, check))
        return noPath;

    // Adjacent cells on the same layer need no search.
    const int32_t dx = source.X() - target.X(), dy = source.Y() - target.Y();
    if (source.Layer() == target.Layer() && dx * dx + dy * dy < 3)
    {
        if (!map.Contains(source))
            return noPath;
        noPath.push_back(target);
        noPath.push_back(source);
        return noPath;
    }

    return hpf->FindPath(world, source, target, check, world.heuristicWeight, laneBias);
}

std::vector<CPos> FindPathToTargetCellByPredicate(const MoveWorldCtx& world, const PathMapInfo& map,
                                                  const std::vector<CPos>& sources, PathCellCallback* callback,
                                                  BlockedByActor check, bool laneBias)
{
    WorldPathGraph graph(world, map, check, laneBias, false, CPos::Make(0, 0, 0));
    graph.SetCustomCost(callback);
    ZeroHeuristic zero;
    PathSearch search(&graph, &zero, 0, CPos::Make(0, 0, 0));
    search.SetPredicate(callback);
    // AddInitialCells: CellAllowsMovement (Map.Contains, custom cost valid), not reversed.
    for (size_t i = 0; i < sources.size(); ++i)
    {
        if (!map.Contains(sources[i]))
            continue;
        const int32_t cost = callback->CustomCost(sources[i]);
        if (cost == kPathCostForInvalidPath)
            continue;
        search.AddInitialCell(sources[i], cost);
    }
    return search.FindPath();
}

} // namespace openra_port
