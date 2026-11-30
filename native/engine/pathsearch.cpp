// engine/pathsearch.cpp -- see pathsearch.h. Each function cites its C# source.
#include "pathsearch.h"

namespace openra_port {

// ---- SparsePathGraph -------------------------------------------------------

SparsePathGraph::SparsePathGraph(EdgesFn edges, void* context)
    : edges_(edges), context_(context), slots_(64), count_(0)
{
    for (size_t i = 0; i < slots_.size(); ++i)
        slots_[i].used = false;
}

void SparsePathGraph::GetConnections(CPos source, std::vector<GraphConnection>* out)
{
    out->clear();
    edges_(context_, source, out); // C#: edges(position) ?? []
}

size_t SparsePathGraph::Find(int32_t key) const
{
    const size_t mask = slots_.size() - 1;
    size_t i = (uint32_t(key) * 2654435761u) & mask;
    while (slots_[i].used && slots_[i].key != key)
        i = (i + 1) & mask;
    return i;
}

CellInfo SparsePathGraph::Get(CPos node) const
{
    const size_t i = Find(node.bits);
    if (slots_[i].used)
        return slots_[i].info;
    CellInfo none = {};
    return none; // default struct = Unvisited
}

void SparsePathGraph::Grow()
{
    std::vector<Slot> old;
    old.swap(slots_);
    slots_.resize(old.size() * 2);
    for (size_t i = 0; i < slots_.size(); ++i)
        slots_[i].used = false;
    for (size_t i = 0; i < old.size(); ++i)
        if (old[i].used)
        {
            const size_t j = Find(old[i].key);
            slots_[j] = old[i];
        }
}

void SparsePathGraph::Set(CPos node, const CellInfo& info)
{
    size_t i = Find(node.bits);
    if (!slots_[i].used)
    {
        if ((count_ + 1) * 2 > slots_.size())
        {
            Grow();
            i = Find(node.bits);
        }
        slots_[i].used = true;
        slots_[i].key = node.bits;
        ++count_;
    }
    slots_[i].info = info;
}

// ---- CostEstimator (PathSearch.DefaultCostEstimator) -----------------------

CostEstimator CostEstimator::Make(int16_t cheapestCellCost, CPos destination)
{
    CostEstimator e;
    e.cellCost = cheapestCellCost;
    e.diagonalCellCost = int32_t(cheapestCellCost) * 46341 / 32768; // Exts.MultiplyBySqrtTwo
    e.destination = destination;
    return e;
}

int32_t CostEstimator::Estimate(CPos here) const
{
    const int32_t dx = here.X() > destination.X() ? here.X() - destination.X() : destination.X() - here.X();
    const int32_t dy = here.Y() > destination.Y() ? here.Y() - destination.Y() : destination.Y() - here.Y();
    const int32_t diag = dx < dy ? dx : dy;
    const int32_t straight = dx + dy;
    return cellCost * straight + (diagonalCellCost - 2 * cellCost) * diag;
}

// ---- PathSearch ------------------------------------------------------------

PathSearch::PathSearch(IPathGraph* graph, const CostEstimator& estimator, int32_t heuristicWeightPercentage,
                       CPos target, IRecorder* recorder)
    : graph_(graph), estimator_(estimator), heuristic_(NULL), weight_(heuristicWeightPercentage), target_(target),
      recorder_(recorder), predicate_(NULL)
{
}

PathSearch::PathSearch(IPathGraph* graph, IHeuristic* heuristic, int32_t heuristicWeightPercentage, CPos target)
    : graph_(graph), heuristic_(heuristic), weight_(heuristicWeightPercentage), target_(target), recorder_(NULL),
      predicate_(NULL)
{
    estimator_ = CostEstimator::Make(0, target);
}

// PathSearch.AddInitialCell (customCost == null)
void PathSearch::AddInitialCell(CPos location)
{
    AddInitialCell(location, 0);
}

// PathSearch.AddInitialCell with the custom cost of the cell (already checked to be valid)
void PathSearch::AddInitialCell(CPos location, int32_t initialCost)
{
    const int32_t heuristicCost = Heuristic(location, false);
    if (heuristicCost == kPathCostForInvalidPath)
        return;

    const int32_t estimatedCost = heuristicCost * weight_ / 100;
    CellInfo info = { CELL_OPEN, initialCost, initialCost + estimatedCost, location };
    graph_->Set(location, info);

    PQItem item = { estimatedCost, location.bits };
    open_.Add(item);
}

// PathSearch.CanExpand: pop Closed cells off the queue, report whether an Open one remains.
bool PathSearch::CanExpand()
{
    uint8_t status;
    do
    {
        PQItem top;
        if (!open_.Peek(&top))
            return false;
        CPos cell;
        cell.bits = top.payload;
        status = graph_->Get(cell).status;
        if (status == CELL_CLOSED)
        {
            PQItem discard;
            open_.Pop(&discard);
        }
    } while (status == CELL_CLOSED);
    return true;
}

// PathSearch.Expand
CPos PathSearch::Expand()
{
    PQItem popped;
    open_.Pop(&popped);
    CPos currentMinNode;
    currentMinNode.bits = popped.payload;

    const CellInfo currentInfo = graph_->Get(currentMinNode);
    CellInfo closed = { CELL_CLOSED, currentInfo.costSoFar, currentInfo.estimatedTotalCost, currentInfo.previousNode };
    graph_->Set(currentMinNode, closed);

    // Member scratch: a heuristic may expand another search, never this one, from inside the loop.
    std::vector<GraphConnection>& connections = connections_;
    graph_->GetConnections(currentMinNode, &connections);
    for (size_t i = 0; i < connections.size(); ++i)
    {
        const GraphConnection connection = connections[i];
        const int32_t costSoFarToNeighbor = currentInfo.costSoFar + connection.cost;
        const CPos neighbor = connection.destination;
        const CellInfo neighborInfo = graph_->Get(neighbor);

        if (neighborInfo.status == CELL_CLOSED ||
            (neighborInfo.status == CELL_OPEN && costSoFarToNeighbor >= neighborInfo.costSoFar))
            continue;

        int32_t estimatedRemainingCostToTarget;
        if (neighborInfo.status == CELL_OPEN)
        {
            estimatedRemainingCostToTarget = neighborInfo.estimatedTotalCost - neighborInfo.costSoFar;
        }
        else
        {
            const int32_t heuristicCost = Heuristic(neighbor, true);
            if (heuristicCost == kPathCostForInvalidPath)
                continue;
            estimatedRemainingCostToTarget = heuristicCost * weight_ / 100;
        }

        if (recorder_)
            recorder_->Add(currentMinNode, neighbor, costSoFarToNeighbor, estimatedRemainingCostToTarget);

        const int32_t estimatedTotalCostToTarget = costSoFarToNeighbor + estimatedRemainingCostToTarget;
        CellInfo open = { CELL_OPEN, costSoFarToNeighbor, estimatedTotalCostToTarget, currentMinNode };
        graph_->Set(neighbor, open);

        PQItem item = { estimatedTotalCostToTarget, neighbor.bits };
        open_.Add(item);
    }

    return currentMinNode;
}

bool PathSearch::ExpandToTarget()
{
    while (CanExpand())
        if (IsTarget(Expand()))
            return true;
    return false;
}

void PathSearch::ExpandAll(std::vector<CPos>* out)
{
    out->clear();
    while (CanExpand())
        out->push_back(Expand());
}

// PathSearch.FindBidiPath + MakeBidiPath
std::vector<CPos> PathSearch::FindBidiPath(PathSearch& first, PathSearch& second)
{
    std::vector<CPos> ret;
    while (first.CanExpand() && second.CanExpand())
    {
        CPos confluence;
        bool met = false;
        const CPos p = first.Expand();
        const CellInfo pInfo = second.graph_->Get(p);
        if (pInfo.status == CELL_CLOSED && pInfo.costSoFar != kPathCostForInvalidPath)
        {
            confluence = p;
            met = true;
        }
        else
        {
            const CPos q = second.Expand();
            const CellInfo qInfo = first.graph_->Get(q);
            if (qInfo.status == CELL_CLOSED && qInfo.costSoFar != kPathCostForInvalidPath)
            {
                confluence = q;
                met = true;
            }
        }

        if (!met)
            continue;

        CPos q = confluence;
        CPos previous = first.graph_->Get(q).previousNode;
        while (previous.bits != q.bits)
        {
            ret.push_back(q);
            q = previous;
            previous = first.graph_->Get(q).previousNode;
        }
        ret.push_back(q);
        for (size_t i = 0, j = ret.size() - 1; i < j; ++i, --j)
        {
            const CPos t = ret[i];
            ret[i] = ret[j];
            ret[j] = t;
        }

        q = confluence;
        previous = second.graph_->Get(q).previousNode;
        while (previous.bits != q.bits)
        {
            q = previous;
            previous = second.graph_->Get(q).previousNode;
            ret.push_back(q);
        }
        return ret;
    }

    return ret; // PathFinder.NoPath
}

// PathSearch.FindPath + MakePath
std::vector<CPos> PathSearch::FindPath()
{
    std::vector<CPos> ret;
    while (CanExpand())
    {
        const CPos p = Expand();
        if (IsTarget(p))
        {
            CPos currentNode = p;
            while (graph_->Get(currentNode).previousNode.bits != currentNode.bits)
            {
                ret.push_back(currentNode);
                currentNode = graph_->Get(currentNode).previousNode;
            }
            ret.push_back(currentNode);
            return ret;
        }
    }

    return ret; // PathFinder.NoPath
}

} // namespace openra_port
