// engine/random.cpp -- MT19937 port; see random.h for the C# source of truth.
#include "random.h"

#include "log.h"

namespace openra_port {

MersenneTwister::MersenneTwister(int32_t seed)
    : Last(0), TotalCount(0), index_(0)
{
    mt_[0] = (uint32_t)seed;
    for (uint32_t i = 1; i < 624; ++i)
    {
        const uint32_t prev = mt_[i - 1];
        mt_[i] = 1812433253u * (prev ^ (prev >> 30)) + i;
    }
}

uint32_t MersenneTwister::NextUint()
{
    if (index_ == 0)
        Generate();

    uint32_t y = mt_[index_];
    y ^= y >> 11;
    y ^= (y << 7) & 2636928640u;
    y ^= (y << 15) & 4022730752u;
    y ^= y >> 18;

    index_ = (index_ + 1) % 624;
    ++TotalCount;
    Last = (int32_t)(y % 2147483647u);  // int.MaxValue, per the C# reference
    return y;
}

uint64_t MersenneTwister::NextUlong()
{
    return ((uint64_t)NextUint() << 32) | (uint64_t)NextUint();
}

int32_t MersenneTwister::Next()
{
    NextUint();
    return Last;
}

int32_t MersenneTwister::Next(int32_t low, int32_t high)
{
    if (high < low)
    {
        // C# throws ArgumentOutOfRangeException; we log and return low.
        // The fixture and the sim must never rely on this path.
        LogLine("rng: Next(%d, %d) high < low (C# would throw); returning low",
                low, high);
        return low;
    }

    const int32_t diff = high - low;
    if (diff <= 1)
        return low;

    return low + Next() % diff;
}

float MersenneTwister::NextFloat()
{
    // C#: Math.Abs(Next() / (float)0x7fffffff). Both sides IEEE binary32.
    const float v = (float)Next() / 2147483647.0f;
    return v < 0.0f ? -v : v;
}

void MersenneTwister::Generate()
{
    for (uint32_t i = 0; i < 624; ++i)
    {
        const uint32_t y =
            (mt_[i] & 0x80000000u) | (mt_[(i + 1) % 624] & 0x7fffffffu);
        mt_[i] = mt_[(i + 397) % 624] ^ (y >> 1);
        if ((y & 1u) == 1u)
            mt_[i] ^= 2567483615u;
    }
}

} // namespace openra_port
