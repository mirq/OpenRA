// engine/prioqueue.cpp -- see prioqueue.h (OpenRA.Game/Primitives/PriorityQueue.cs).
#include "log.h"
#include "prioqueue.h"

#include <stdlib.h>
#include <string.h>

namespace openra_port {

PriorityQueue::PriorityQueue() : items(NULL), capacity(1), level(0), index(0)
{
    items = static_cast<PQItem*>(malloc(sizeof(PQItem) * size_t(capacity)));
}

PriorityQueue::~PriorityQueue() { free(items); }

void PriorityQueue::Add(const PQItem& item)
{
    int addLevel = level;
    int addIndex = index;
    while (addLevel >= 1)
    {
        const PQItem above = items[AboveIndex(addLevel, addIndex)];
        if (Compare(above, item) > 0)
        {
            items[Index(addLevel, addIndex)] = above;
            --addLevel;
            addIndex >>= 1;
        }
        else
            break;
    }

    items[Index(addLevel, addIndex)] = item;

    if (++index >= (1 << level))
    {
        index = 0;
        ++level;
        const int count = 2 * (1 << level);
        if (count - 1 >= capacity)
        {
            PQItem* grown = static_cast<PQItem*>(realloc(items, sizeof(PQItem) * size_t(count)));
            if (grown == NULL)
                SimAbort(); // allocation failure is fatal (no exceptions)
            items = grown;
            capacity = count;
        }
    }
}

int PriorityQueue::IndexLast() const
{
    int lastLevel = level;
    int lastIndex = index;
    if (--lastIndex < 0)
        lastIndex = (1 << --lastLevel) - 1;
    return Index(lastLevel, lastIndex);
}

bool PriorityQueue::Peek(PQItem* out) const
{
    if (level <= 0 && index <= 0)
        return false;
    *out = items[Index(0, 0)];
    return true;
}

bool PriorityQueue::Pop(PQItem* out)
{
    PQItem ret;
    if (!Peek(&ret))
        return false;
    BubbleInto(0, 0, items[IndexLast()]);
    if (--index < 0)
        index = (1 << --level) - 1;
    *out = ret;
    return true;
}

void PriorityQueue::BubbleInto(int intoLevel, int intoIndex, PQItem val)
{
    for (;;)
    {
        const int downLevel = intoLevel + 1;
        int downIndex = intoIndex << 1;
        if (downLevel > level || (downLevel == level && downIndex >= index))
        {
            items[Index(intoLevel, intoIndex)] = val;
            return;
        }

        PQItem down = items[Index(downLevel, downIndex)];
        if (downLevel < level || (downLevel == level && downIndex < index - 1))
        {
            const PQItem downRight = items[Index(downLevel, downIndex + 1)];
            if (Compare(down, downRight) >= 0)
            {
                down = downRight;
                ++downIndex;
            }
        }

        if (Compare(val, down) <= 0)
        {
            items[Index(intoLevel, intoIndex)] = val;
            return;
        }

        items[Index(intoLevel, intoIndex)] = down;
        intoLevel = downLevel;
        intoIndex = downIndex;
    }
}

} // namespace openra_port
