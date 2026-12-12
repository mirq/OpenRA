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

// uint32 -> binary32, round to nearest even, done in integers. The 68k FPU's integer-to-single
// conversion (fsmove.l, in Amiberry's 68060 at least) came out one ulp low for some values, and its
// extended-precision registers make a plain (float) cast depend on the FPU control word; the C#
// reference rounds to nearest even. Found by the M6 68k gate, 2026-12-12.
static float U32ToFloat(uint32_t v)
{
    if (v < (1u << 24))
        return (float)v; // exact in binary32 on every FPU
    int top = 31;
    while (!(v >> top))
        --top;
    const int shift = top - 23;                // the dropped low bits
    uint32_t mant = v >> shift;                // 24 significant bits
    const uint32_t rem = v & ((1u << shift) - 1u);
    const uint32_t half = 1u << (shift - 1);
    if (rem > half || (rem == half && (mant & 1u)))
        ++mant;                                 // may reach 2^24: still exact below
    return (float)mant * (float)(1u << shift); // both exact, the product is a power-of-two scaling
}

float MersenneTwister::NextFloat()
{
    // C#: Math.Abs(Next() / (float)0x7fffffff). Both sides IEEE binary32 ((float)0x7fffffff is 2^31).
    const int32_t n = Next();
    const uint32_t mag = n < 0 ? 0u - (uint32_t)n : (uint32_t)n;
    return U32ToFloat(mag) / 2147483647.0f; // the divisor is exactly 2^31: the division is exact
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
