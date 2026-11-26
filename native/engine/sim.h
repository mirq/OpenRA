// engine/sim.h -- the M1 determinism core: fixed ticks + seeded RNG +
// scripted RNG consumption, traced tick by tick.
//
// M1 scope (plan §5): the harness only. No actors yet (M4 adds them to the
// same trace: actor id/position/activity records). The scripted call
// sequence below is byte-for-byte the fixture shared with the C# runner
// (native/tests/traces/csharp) -- both sides must call the exact same ops in
// the exact same order, and both trace every result.

#ifndef OPENRA_NATIVE_ENGINE_SIM_H
#define OPENRA_NATIVE_ENGINE_SIM_H

#include <stdint.h>

namespace openra_port {

// Result of a scripted run.
struct SimRunResult
{
    uint32_t ticksRun;
    uint32_t events;       // RNG calls traced
    uint32_t totalRngCalls; // RNG TotalCount at the end (== events)
    bool traceOk;          // trace written without I/O errors
};

// Run `ticks` scripted ticks with MersenneTwister(seed), tracing every RNG
// call. Deterministic: no wall clock, no platform input, no floats in the
// sim path (NextFloat appears only as the C#-parity fixture op).
SimRunResult RunSimTicks(int ticks, int32_t seed, const char* tracePath);

// One fixed sim tick, called from the main loop at 25 Hz (40 ms, d2k
// default). M1 placeholder: the World/actor state arrives in M4 and keeps
// this exact call shape and budget (no heap allocation per tick in steady
// state, plan §4).
void SimTick();

} // namespace openra_port

#endif // OPENRA_NATIVE_ENGINE_SIM_H
