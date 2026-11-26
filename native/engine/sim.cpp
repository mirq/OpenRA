// engine/sim.cpp -- M1 determinism harness; see sim.h.
//
// THE SCRIPTED CALL SEQUENCE (fixture, must stay identical to the C# runner
// in native/tests/traces/csharp/Program.cs):
//   every tick:  1x NextUint, 1x Next(0,100), 1x Next(-50,50), 1x Next(17)
//   t % 2 == 0:  +1x Next                       (signed path)
//   t % 3 == 0:  +1x NextUlong                  (64-bit path)
//   t % 4 == 0:  +1x NextFloat                  (float path, fixture only)
// Changing the sequence changes the fixture: bump the trace version and
// regenerate the C# expected file in the same commit (PORTING-TESTS.md rule 1).

#include "sim.h"
#include "random.h"
#include "trace.h"
#include "log.h"

#include <string.h>

namespace openra_port {

SimRunResult RunSimTicks(int ticks, int32_t seed, const char* tracePath)
{
    SimRunResult out;
    out.ticksRun = 0;
    out.events = 0;
    out.totalRngCalls = 0;
    out.traceOk = false;

    TraceWriter trace;
    if (!trace.Open(tracePath, (uint32_t)seed))
    {
        LogLine("sim: cannot open trace '%s'", tracePath);
        return out;
    }

    MersenneTwister rng(seed);
    uint32_t callIndex = 0;

    for (int t = 0; t < ticks; ++t)
    {
        const uint32_t tick = (uint32_t)t;

        // 1) NextUint
        {
            const uint32_t v = rng.NextUint();
            trace.Record(tick, callIndex++, TRACE_OP_NEXT_UINT,
                         v, rng.TotalCount, 0, 0);
        }
        // 2) signed path, even ticks
        if ((t % 2) == 0)
        {
            const int32_t v = rng.Next();
            trace.Record(tick, callIndex++, TRACE_OP_NEXT,
                         (uint32_t)v, rng.TotalCount, 0, 0);
        }
        // 3) Next(0, 100)
        {
            const int32_t v = rng.Next(0, 100);
            trace.Record(tick, callIndex++, TRACE_OP_NEXT_RANGE,
                         0, 100, (uint32_t)v, rng.TotalCount);
        }
        // 4) 64-bit path, ticks divisible by 3
        if ((t % 3) == 0)
        {
            const uint64_t v = rng.NextUlong();
            trace.Record(tick, callIndex++, TRACE_OP_NEXT_ULONG,
                         (uint32_t)(v >> 32), (uint32_t)v, rng.TotalCount, 0);
        }
        // 5) negative range
        {
            const int32_t v = rng.Next(-50, 50);
            trace.Record(tick, callIndex++, TRACE_OP_NEXT_RANGE,
                         (uint32_t)-50, 50, (uint32_t)v, rng.TotalCount);
        }
        // 6) float path, ticks divisible by 4 (fixture only; the sim itself
        //    stays integer-only per plan §3)
        if ((t % 4) == 0)
        {
            const float v = rng.NextFloat();
            uint32_t bits;
            memcpy(&bits, &v, sizeof(bits));  // bit pattern, not a cast of bytes
            trace.Record(tick, callIndex++, TRACE_OP_NEXT_FLOAT,
                         bits, rng.TotalCount, 0, 0);
        }
        // 7) Next(high) sugar
        {
            const int32_t v = rng.Next(17);
            trace.Record(tick, callIndex++, TRACE_OP_NEXT_RANGE,
                         0, 17, (uint32_t)v, rng.TotalCount);
        }

        out.ticksRun = tick + 1;
    }

    out.events = callIndex;
    out.totalRngCalls = rng.TotalCount;
    out.traceOk = trace.Finish(out.ticksRun, out.events) && !trace.Error();
    if (!out.traceOk)
        LogLine("sim: trace '%s' incomplete (I/O error)", tracePath);
    return out;
}

namespace {
uint32_t s_simTicksRun = 0;
} // namespace

void SimTick()
{
    // M1 placeholder: the fixed tick fires; state comes with M4.
    ++s_simTicksRun;
}

} // namespace openra_port
