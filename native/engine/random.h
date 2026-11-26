// engine/random.h -- Mersenne Twister MT19937, ported from the pinned C#
// reference `OpenRA.Game/Support/MersenneTwiper.cs` (sic: MersenneTwister.cs).
//
// Determinism contract (plan §3, PORTING-TESTS.md M1): the port must be
// trace-compatible with the C# implementation -- every method reproduces the
// C# result exactly for the same seed and call sequence. The C# file cites:
//   mt[i] = 1812433253u * (mt[i-1] ^ (mt[i-1] >> 30)) + i   (init, i as uint)
//   tempering: y^=y>>11; y^=(y<<7)&0x9D2C5680; y^=(y<<15)&0xEFC60000; y^=y>>18
//   Last = (int)(y % int.MaxValue)   -- NOT y & 0x7fffffff!
// 32-bit unsigned wraparound is required (uint arithmetic in C#).

#ifndef OPENRA_NATIVE_ENGINE_RANDOM_H
#define OPENRA_NATIVE_ENGINE_RANDOM_H

#include <stdint.h>

namespace openra_port {

class MersenneTwister
{
public:
    // int seed, exactly as the C# ctor takes an int and casts to uint.
    explicit MersenneTwister(int32_t seed);

    // Unsigned 32-bit result.
    uint32_t NextUint();

    // Unsigned 64-bit: (NextUint() << 32) | NextUint().
    uint64_t NextUlong();

    // Signed in [-0x7fffffff, 0x7fffffff]; 0 twice as likely as any other
    // value (C# quirk kept: it is NextUint() discarding the return for Last).
    int32_t Next();

    // C# Next(low, high): high < low is an ArgumentOutOfRange in C#; there is
    // no throwing here (plan §4), so it logs an error and returns low --
    // fixtures never hit it, the sim must not either.
    int32_t Next(int32_t low, int32_t high);
    int32_t Next(int32_t high) { return Next(0, high); }

    // |Next() / (float)0x7fffffff| in [0, 1]. IEEE binary32 on both sides;
    // PRESENTATION ONLY (plan §3: integer math in the simulation).
    float NextFloat();

    // Observable C# state, part of the trace.
    int32_t Last;
    uint32_t TotalCount;

private:
    void Generate();

    uint32_t mt_[624];
    int index_;  // C# keeps int, cycles via % 624
};

} // namespace openra_port

#endif // OPENRA_NATIVE_ENGINE_RANDOM_H
