// engine/pathsearch.h -- A* over a sparse graph, ported from
//   OpenRA.Mods.Common/Pathfinder/{PathSearch,SparsePathGraph,CellInfo,IPathGraph}.cs
//
// Scope: the sparse-graph search (ToTargetCellOverGraph) with DefaultCostEstimator. The
// world-bound dense/grid graphs (locomotor costs, actor blocking, layers) and the
// hierarchical finder come later; they plug in behind IPathGraph.
//
// Determinism: expansion order is decided by the exact PriorityQueue port plus the same
// neighbour order, `>=` cost test and open-cell estimate reuse as C#. std::vector use is
// confined to search set-up/results; hot per-tick reuse comes with the sim milestone.
#ifndef OPENRA_NATIVE_ENGINE_PATHSEARCH_H
#define OPENRA_NATIVE_ENGINE_PATHSEARCH_H

#include <stddef.h>
#include <stdint.h>
#include <vector>

#include "prioqueue.h"
#include "wmath.h"

namespace openra_port {

static const int32_t kPathCostForInvalidPath = 0x7FFFFFFF; // int.MaxValue

enum CellStatus { CELL_UNVISITED = 0, CELL_OPEN = 1, CELL_CLOSED = 2 };

struct GraphConnection
{
    CPos destination;
    int32_t cost;
};

// The default (all-zero) CellInfo is Unvisited, like the C# struct default.
struct CellInfo
{
    uint8_t status;
    int32_t costSoFar;
    int32_t estimatedTotalCost;
    CPos previousNode;
};

class IPathGraph
{
public:
    virtual ~IPathGraph() {}
    virtual void GetConnections(CPos source, std::vector<GraphConnection>* out) = 0;
    virtual CellInfo Get(CPos node) const = 0;
    virtual void Set(CPos node, const CellInfo& info) = 0;
};

// Edge provider callback for the sparse graph (context pointer instead of a delegate).
typedef void (*EdgesFn)(void* context, CPos position, std::vector<GraphConnection>* out);

// SparsePathGraph: cell info in an open-addressing hash map keyed by CPos.bits.
class SparsePathGraph : public IPathGraph
{
public:
    SparsePathGraph(EdgesFn edges, void* context);
    void GetConnections(CPos source, std::vector<GraphConnection>* out);
    CellInfo Get(CPos node) const;
    void Set(CPos node, const CellInfo& info);

private:
    struct Slot
    {
        int32_t key;
        bool used;
        CellInfo info;
    };

    size_t Find(int32_t key) const;
    void Grow();

    EdgesFn edges_;
    void* context_;
    std::vector<Slot> slots_;
    size_t count_;
};

class IRecorder
{
public:
    virtual ~IRecorder() {}
    virtual void Add(CPos source, CPos destination, int32_t costSoFar, int32_t estimatedRemainingCost) = 0;
};

// PathSearch.DefaultCostEstimator(locomotor, destination) with the cheapest terrain cost
// supplied directly (the locomotor lookup happens in the world-bound layer).
struct CostEstimator
{
    int32_t cellCost;
    int32_t diagonalCellCost; // Exts.MultiplyBySqrtTwo(cellCost)
    CPos destination;

    static CostEstimator Make(int16_t cheapestCellCost, CPos destination);
    int32_t Estimate(CPos here) const;
};

// A custom heuristic (C# Func<CPos, bool, int>): knownAccessible is false for initial cells.
class IHeuristic
{
public:
    virtual ~IHeuristic() {}
    virtual int32_t Estimate(CPos cell, bool knownAccessible) = 0;
};

// PathSearch.TargetPredicate when it is not "c == target" (ToTargetCellByPredicate).
class ITargetPredicate
{
public:
    virtual ~ITargetPredicate() {}
    virtual bool IsTarget(CPos cell) = 0;
};

class PathSearch
{
public:
    PathSearch(IPathGraph* graph, const CostEstimator& estimator, int32_t heuristicWeightPercentage,
               CPos target, IRecorder* recorder);
    // Custom heuristic form (PathSearch.ToTargetCell with a heuristic); `heuristic` is not owned.
    PathSearch(IPathGraph* graph, IHeuristic* heuristic, int32_t heuristicWeightPercentage, CPos target);

    // ToTargetCellOverGraph: AddInitialCell(from, null customCost).
    void AddInitialCell(CPos location);
    void AddInitialCell(CPos location, int32_t initialCost);
    void SetPredicate(ITargetPredicate* predicate) { predicate_ = predicate; }

    // FindPath: result runs from the target back to the source (as C#); empty = no path.
    std::vector<CPos> FindPath();

    bool CanExpand();
    CPos Expand();
    bool ExpandToTarget();                  // PathSearch.ExpandToTarget
    void ExpandAll(std::vector<CPos>* out); // PathSearch.ExpandAll
    void SetTarget(CPos target) { target_ = target; } // TargetPredicate = c => c == target
    IPathGraph* Graph() const { return graph_; }

    // PathSearch.FindBidiPath: from the source of `first` to the source of `second`.
    static std::vector<CPos> FindBidiPath(PathSearch& first, PathSearch& second);

private:
    bool IsTarget(CPos p) const { return predicate_ ? predicate_->IsTarget(p) : p.bits == target_.bits; }
    int32_t Heuristic(CPos cell, bool knownAccessible)
    {
        return heuristic_ ? heuristic_->Estimate(cell, knownAccessible) : estimator_.Estimate(cell);
    }

    IPathGraph* graph_;
    CostEstimator estimator_;
    IHeuristic* heuristic_;
    int32_t weight_;
    CPos target_;
    IRecorder* recorder_;
    ITargetPredicate* predicate_;
    PriorityQueue open_;
    std::vector<GraphConnection> connections_; // Expand scratch
};

} // namespace openra_port

#endif
