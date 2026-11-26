// engine/trace.h -- the determinism trace format shared by C# and C++
// runners (PORTING-WARPOS.md §2 native/tests/traces, PORTING-TESTS.md M1+).
//
// All integers BIG-ENDIAN on disk (plan §1: shared binary formats are
// big-endian, read/written only through explicit helpers -- never host-endian
// casts). One record per RNG call; every result is recorded, never a
// checksum, so the comparator can name the first divergent call.
//
// File: header, then eventCount records of 28 bytes:
//   header:  magic "ORT1" | u32 version=1 | u32 seed | u32 tickCount
//            | u32 eventCount                          (20 bytes)
//   record:  u32 tick | u32 callIndex | u32 op | u32 a | u32 b | u32 c | u32 d
// Ops (payload per op):
//   1 NextUint          a=result        b=TotalCount after
//   2 Next              a=Last as bits  b=TotalCount after
//   3 Next(low,high)    a=low b=high    c=result  d=TotalCount after
//   4 NextUlong         a=hi word       b=lo word c=TotalCount after
//   5 NextFloat         a=float bits (IEEE binary32)

#ifndef OPENRA_NATIVE_ENGINE_TRACE_H
#define OPENRA_NATIVE_ENGINE_TRACE_H

#include <stdint.h>
#include <stdio.h>

namespace openra_port {

static const char kTraceMagic[4] = {'O', 'R', 'T', '1'};
static const uint32_t kTraceVersion = 1;
static const uint32_t kTraceHeaderSize = 20;
static const uint32_t kTraceRecordSize = 28;

enum TraceOp
{
    TRACE_OP_NEXT_UINT = 1,
    TRACE_OP_NEXT = 2,
    TRACE_OP_NEXT_RANGE = 3,
    TRACE_OP_NEXT_ULONG = 4,
    TRACE_OP_NEXT_FLOAT = 5
};

class TraceWriter
{
public:
    ~TraceWriter() { Close(); }

    // Opens (truncates), writes the header with placeholder counts.
    bool Open(const char* path, uint32_t seed);

    void Record(uint32_t tick, uint32_t callIndex, uint32_t op,
                uint32_t a, uint32_t b, uint32_t c, uint32_t d);

    // Patches tickCount/eventCount into the header and closes.
    // Returns false on I/O error; check via Error().
    bool Finish(uint32_t tickCount, uint32_t eventCount);
    bool Error() const { return error_; }

private:
    void Close();
    static void Be32(uint8_t* out, uint32_t v);

    FILE* file_ = NULL;
    const char* path_ = NULL;
    uint8_t rec_[kTraceRecordSize];
    bool error_ = false;
};

} // namespace openra_port

#endif // OPENRA_NATIVE_ENGINE_TRACE_H
