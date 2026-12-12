// engine/botkit.h -- the LINQ / .NET collection semantics the ModularBot modules depend on, as small portable pieces
// (PORTING-WARPOS.md §10, skirmish AI plan: determinism rules). Each one is the exact behaviour of the C# construct it
// is named after, because the bot's random draws and the order of its orders follow it:
//
//   BotShuffle           OpenRA.Mods.Common Util.Shuffle: a lazy Fisher-Yates, ONE draw per element taken, the last element
//                        of the sequence without a draw. Take / foreach-with-break consume only what they read.
//   BotRandomIndex       Exts.Random / RandomOrDefault: one draw of Next(count); none for an empty collection.
//   BotMinBy / MaxBy     Exts.MinBy / MaxBy (CompareBy): the FIRST of equal keys wins (strict comparison).
//   BotDivAway           Exts.IntegerDivisionRoundingAwayFromZero.
//   DotNetSet            System.Collections.Generic.HashSet<int> enumeration order: insertion order, a freed slot is
//                        reused by the next Add, most recently freed first (ActorIndex.Actors).
//   DotNetDict<V>        Dictionary<int, V> (actor / cell keys) enumeration order, the same free-list rule (Remove puts the
//                        slot on a LIFO list, Add takes it).
//   BotStableOrder       Enumerable.OrderBy / OrderByDescending: a stable sort by key.
#ifndef OPENRA_NATIVE_ENGINE_BOTKIT_H
#define OPENRA_NATIVE_ENGINE_BOTKIT_H

#include <stdint.h>
#include <algorithm>
#include <utility>
#include <vector>

#include "random.h"

namespace openra_port {

// The lazy Fisher-Yates over `items` (shuffled in place as it advances): call Next() for each element wanted.
template <class T>
class BotShuffle
{
public:
    BotShuffle(std::vector<T>* items, MersenneTwister* rng) : items_(items), rng_(rng), i_(0) {}
    bool Next(T* out)
    {
        std::vector<T>& v = *items_;
        if (i_ >= v.size())
            return false;
        if (i_ + 1 < v.size())
        {
            const size_t j = size_t(rng_->Next(int32_t(v.size() - i_)));
            std::swap(v[i_], v[i_ + j]);
        }
        *out = v[i_++];
        return true;
    }
    // A fully consumed shuffle (ToArray / ToList): every draw is made.
    void All()
    {
        T t;
        while (Next(&t))
        {
        }
    }

private:
    std::vector<T>* items_;
    MersenneTwister* rng_;
    size_t i_;
};

// Exts.Random(OrDefault) over `count` elements: the picked index, -1 for an empty collection (no draw).
inline int BotRandomIndex(MersenneTwister& rng, size_t count)
{
    return count == 0 ? -1 : int(rng.Next(int32_t(count)));
}

inline int BotDivAway(int dividend, int divisor)
{
    const int q = dividend / divisor, r = dividend % divisor;
    if (r == 0)
        return q;
    const int sd = dividend > 0 ? 1 : dividend < 0 ? -1 : 0, sv = divisor > 0 ? 1 : divisor < 0 ? -1 : 0;
    return q + (sd == sv ? 1 : -1);
}

// MinBy / MaxBy over keys[0..n): the first element with the smallest / largest key; -1 when n == 0.
template <class K>
int BotMinBy(const std::vector<K>& keys)
{
    int best = -1;
    for (size_t i = 0; i < keys.size(); ++i)
        if (best < 0 || keys[i] < keys[size_t(best)])
            best = int(i);
    return best;
}

template <class K>
int BotMaxBy(const std::vector<K>& keys)
{
    int best = -1;
    for (size_t i = 0; i < keys.size(); ++i)
        if (best < 0 || keys[size_t(best)] < keys[i])
            best = int(i);
    return best;
}

// Stable ordering permutation of keys (ascending, or descending): out[k] = the index of the k-th element.
template <class K>
struct BotKeyLess
{
    const std::vector<K>* keys;
    bool descending;
    bool operator()(int a, int b) const { return descending ? (*keys)[size_t(b)] < (*keys)[size_t(a)] : (*keys)[size_t(a)] < (*keys)[size_t(b)]; }
};

template <class K>
void BotStableOrder(const std::vector<K>& keys, bool descending, std::vector<int>* out)
{
    out->resize(keys.size());
    for (size_t i = 0; i < out->size(); ++i)
        (*out)[i] = int(i);
    BotKeyLess<K> less = { &keys, descending };
    std::stable_sort(out->begin(), out->end(), less);
}

// HashSet<int>: see the header comment. entries holds -1 in a free slot.
struct DotNetSet
{
    std::vector<int> entries;
    std::vector<int> freeList;
    void Add(int v)
    {
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i] == v)
                return;
        if (!freeList.empty())
        {
            entries[size_t(freeList.back())] = v;
            freeList.pop_back();
        }
        else
            entries.push_back(v);
    }
    void Remove(int v)
    {
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i] == v)
            {
                entries[i] = -1;
                freeList.push_back(int(i));
                return;
            }
    }
    bool Contains(int v) const
    {
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i] == v)
                return true;
        return false;
    }
    int Count() const { return int(entries.size() - freeList.size()); }
    // The n-th live element in enumeration order (ElementAt), -1 out of range.
    int ElementAt(int n) const
    {
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i] >= 0 && n-- == 0)
                return entries[i];
        return -1;
    }
};

// Dictionary<int, V> with .NET's entry-array enumeration order. Keys are never -1.
template <class V>
struct DotNetDict
{
    struct Entry { int key; V value; };
    std::vector<Entry> entries; // key == -1: free
    std::vector<int> freeList;
    int Find(int key) const
    {
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i].key == key)
                return int(i);
        return -1;
    }
    // dict[key] = value: an existing key is overwritten in place, a new one takes the free slot (LIFO) or is appended.
    V* Set(int key, const V& value)
    {
        const int at = Find(key);
        if (at >= 0)
        {
            entries[size_t(at)].value = value;
            return &entries[size_t(at)].value;
        }
        Entry e = { key, value };
        if (!freeList.empty())
        {
            const int slot = freeList.back();
            freeList.pop_back();
            entries[size_t(slot)] = e;
            return &entries[size_t(slot)].value;
        }
        entries.push_back(e);
        return &entries.back().value;
    }
    void Remove(int key)
    {
        const int at = Find(key);
        if (at < 0)
            return;
        entries[size_t(at)].key = -1;
        freeList.push_back(at);
    }
    int Count() const { return int(entries.size() - freeList.size()); }
};

} // namespace openra_port

#endif
