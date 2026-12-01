// engine/hpf.h -- OpenRA's path finder as a Move order uses it, ported from
//   OpenRA.Mods.Common/Traits/World/PathFinder.cs (FindPathToTargetCell / FindPathToTarget,
//     single source, not reversed, no customCost / ignoreActor)
//   OpenRA.Mods.Common/Pathfinder/HierarchicalPathFinder.cs (grids, abstract graph, domains,
//     AbstractGraphWithInsertedEdges, both FindPath overloads, Heuristic, AbstractNodeForCost)
//   OpenRA.Mods.Common/Pathfinder/{DensePathGraph,GridPathGraph,MapPathGraph}.cs with the world:
//     Locomotor.MovementCostToEnterCell (cost + actor blocking), lane bias, inReverse targets.
//
// Scope: rectangular flat map (MaximumTerrainHeight 0), ground layer only (no custom movement
// layers). Blocker and cost changes mark grids dirty; the next query rebuilds only those
// (RequireBlockingRefreshInCell, RequireCostRefreshInCell, RebuildDirtyGrids, RebuildCostTable).
//
// Parity: native/tests/hpf (the real PathFinder on atreides-01a at tick 0).
#ifndef OPENRA_NATIVE_ENGINE_HPF_H
#define OPENRA_NATIVE_ENGINE_HPF_H

#include <stdint.h>
#include <vector>

#include "blocking.h"
#include "densegraph.h"
#include "pathsearch.h"
#include "wmath.h"

namespace openra_port {

struct MoveWorldCtx;

// The map and one locomotor, as the path finder sees them.
struct PathMapInfo
{
    int width, height;                  // Map.MapSize
    int boundsX, boundsY, boundsW, boundsH; // Map.Bounds (Map.Contains on a flat rectangular map)
    const int16_t* costs;               // Locomotor.MovementCostForCell, width*height
    int16_t cheapestCost;               // min LocomotorInfo.TerrainSpeeds cost (DefaultCostEstimator)

    bool Contains(CPos c) const
    {
        return c.X() >= boundsX && c.X() < boundsX + boundsW && c.Y() >= boundsY && c.Y() < boundsY + boundsH;
    }
    int16_t CostForCell(CPos c) const; // MovementCostForCell (0x7FFF off the map)
};

class HierarchicalPathFinder
{
public:
    // blockingCells: the cells of HierarchicalPathFinder.cellsWithBlockingActor (BlockedByActor.
    // Immovable), or NULL for BlockedByActor.None.
    HierarchicalPathFinder(const PathMapInfo& map, const std::vector<CPos>* blockingCells);

    // HierarchicalPathFinder.FindPath(self, source, target, ...), no customCost.
    std::vector<CPos> FindPath(const MoveWorldCtx& world, CPos source, CPos target, BlockedByActor check,
                               int heuristicWeightPercentage, bool laneBias, bool inReverse = false) const;
    // The multi-source overload (unidirectional, guided by a reverse abstract search); `custom`: the
    // search's customCost (NULL: none; DockExts.ClosestDock's occupancy cost).
    std::vector<CPos> FindPath(const MoveWorldCtx& world, const std::vector<CPos>& sources, CPos target,
                               BlockedByActor check, int heuristicWeightPercentage, bool laneBias,
                               bool inReverse = false, class PathCellCallback* custom = NULL) const;

    // HierarchicalPathFinder.PathExists(source, target): target reachable from source (or from a
    // reachable neighbour of an unreachable source), by the abstract domains.
    bool PathExists(CPos source, CPos target) const;

    const PathMapInfo& Map() const { return map_; }

    // HierarchicalPathFinder.RequireBlockingRefreshInCell after the caller evaluated the cell's actors
    // (ActorIsBlocking && ActorCellIsBlocking): cellsWithBlockingActor.Add / Remove, the cell's grid
    // dirty when the set changed. BlockedByActor.Immovable finders only.
    void SetCellBlocking(CPos cell, bool blocking);
    // HierarchicalPathFinder.RequireCostRefreshInCell (Locomotor.CellCostChanged): the grid is dirty
    // when the cell's reachability flipped. map.costs must already hold the new cost.
    void RequireCostRefreshInCell(CPos cell, int16_t oldCost, int16_t newCost);

    // --- internals shared with the heuristic (hpf.cpp) ---
    static const int kGridSize = 10;
    static const int32_t kNone = -1; // "CPos? == null" in the cell lookups below

    int32_t AbstractCellForLocalCell(CPos cell, bool accessibleCheck) const; // CPos bits or kNone
    bool CellIsAccessible(CPos cell) const;
    bool MovementAllowedBetweenCells(CPos accessibleSrc, CPos dest) const;
    int32_t Estimate(CPos a, CPos b) const; // PathSearch.DefaultCostEstimator(locomotor)(a, b)
    const std::vector<GraphConnection>* AbstractEdges(CPos node) const;
    bool GridIntersectsLine(CPos nodeInGrid, CPos start, CPos end) const; // GetGrid(node).IntersectsLine

private:
    struct GridInfo
    {
        bool hasSingle;
        CPos single; // singleAbstractCellForLayer[0]
    };

    int GridIndex(CPos c) const { return c.Y() / kGridSize * gridXs_ + c.X() / kGridSize; }
    bool IsBlocking(CPos c) const { return !blocking_.empty() && blocking_[size_t(c.Y()) * map_.width + c.X()] != 0; }
    void BuildGrid(int gridX, int gridY);
    void AddAbstractEdgesForGrid(int gridX, int gridY, std::vector<int32_t>* keys);
    void BuildDomains();
    void GridNodes(int gridIndex, std::vector<int32_t>* out) const; // GridInfo.CopyAbstractCellsInto
    void SetEdges(CPos key, const std::vector<GraphConnection>& list);
    void RemoveEdges(int32_t key);
    void RebuildCostTable(int gridX, int gridY, const std::vector<int32_t>& oldNodes);
    // Queries are const; the lazy rebuild (C# RebuildDirtyGrids + RebuildDomains) is not.
    void RebuildDirtyGrids() const { if (!dirtyGrids_.empty()) const_cast<HierarchicalPathFinder*>(this)->RebuildDirty(); }
    void RebuildDirty();
    void SelfCheck() const; // TEMP

    PathMapInfo map_;
    std::vector<uint8_t> blocking_;   // per cell, empty for BlockedByActor.None
    int gridXs_, gridYs_;
    std::vector<GridInfo> grids_;
    std::vector<int32_t> localToAbstract_; // per cell: localCellToAbstractCell, kNone if absent
    std::vector<int32_t> edgeSlot_;        // per cell: index into edges_, -1 = no entry in abstractGraph
    std::vector<std::vector<GraphConnection> > edges_;
    std::vector<int32_t> freeSlots_;       // edges_ entries of removed abstract nodes
    std::vector<int32_t> dirtyGrids_;      // dirtyGridIndexes (HashSet<int>: insertion order)
    std::vector<uint8_t> gridDirty_;       // per grid: in dirtyGrids_
    std::vector<int32_t> domain_;          // per cell: abstractDomains of an abstract node
};

// PathFinder.FindPathToTargetCell(self, [source], target, check) with customCost/ignoreActor null:
// the path from target back to source (empty: none). Uses world.hpfNone / world.hpfImmovable.
std::vector<CPos> FindPathToTargetCell(const MoveWorldCtx& world, CPos source, CPos target, BlockedByActor check,
                                       bool laneBias);

// A search's target predicate plus its customCost (C# Func<CPos, int>; kPathCostForInvalidPath = invalid).
class PathCellCallback : public ITargetPredicate
{
public:
    virtual int32_t CustomCost(CPos cell) = 0;
};

// PathFinder.FindPathToTargetCellByPredicate (PathSearch.ToTargetCellByPredicate: a MapPathGraph
// with the custom cost, no heuristic, AddInitialCells): the path from the found target back to a
// source; empty if none.
std::vector<CPos> FindPathToTargetCellByPredicate(const MoveWorldCtx& world, const PathMapInfo& map,
                                                  const std::vector<CPos>& sources, PathCellCallback* callback,
                                                  BlockedByActor check, bool laneBias);

} // namespace openra_port

#endif
