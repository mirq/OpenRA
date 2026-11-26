// engine/prioqueue.h -- binary min-heap, ported from OpenRA.Game/Primitives/PriorityQueue.cs.
//
// Determinism-critical: the heap's tie-breaking decides which of several equally
// cheap routes A* explores first, so the level/index layout and every comparison
// are reproduced exactly (including `Compare(...) > 0` on add and `>= 0` / `<= 0`
// in BubbleInto). Items are ordered by `priority` only; equal priorities pop in the
// order the C# structure yields, not FIFO.
#ifndef OPENRA_NATIVE_ENGINE_PRIOQUEUE_H
#define OPENRA_NATIVE_ENGINE_PRIOQUEUE_H

#include <stdint.h>

namespace openra_port {

struct PQItem
{
    int32_t priority;
    int32_t payload;
};

class PriorityQueue
{
public:
    PriorityQueue();
    ~PriorityQueue();

    void Add(const PQItem& item);
    bool Empty() const { return level == 0; }
    // Peek/Pop on an empty queue return false (C# throws; no exceptions here).
    bool Peek(PQItem* out) const;
    bool Pop(PQItem* out);

private:
    static int Compare(const PQItem& a, const PQItem& b) { return a.priority < b.priority ? -1 : (a.priority > b.priority ? 1 : 0); }
    static int Index(int level, int index) { return (1 << level) - 1 + index; }
    static int AboveIndex(int level, int index) { return (1 << (level - 1)) - 1 + (index >> 1); }
    int IndexLast() const;
    void BubbleInto(int intoLevel, int intoIndex, PQItem val);

    PQItem* items;
    int capacity;
    int level;
    int index;
};

} // namespace openra_port

#endif
