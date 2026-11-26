// engine/trace.cpp -- big-endian trace writer; see trace.h for the format.
#include "trace.h"

#include <string.h>

namespace openra_port {

void TraceWriter::Be32(uint8_t* out, uint32_t v)
{
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

bool TraceWriter::Open(const char* path, uint32_t seed)
{
    Close();
    path_ = path;

    uint8_t head[kTraceHeaderSize];
    memcpy(head, kTraceMagic, 4);
    Be32(head + 4, kTraceVersion);
    Be32(head + 8, seed);
    Be32(head + 12, 0); // tickCount, patched by Finish()
    Be32(head + 16, 0); // eventCount, patched by Finish()

    file_ = fopen(path, "wb");
    if (file_ == NULL)
    {
        error_ = true;
        return false;
    }
    // Big buffer: one stdio layer under our own records (manual §Files).
    if (setvbuf(file_, NULL, _IOFBF, 64 * 1024) != 0 ||
        fwrite(head, 1, sizeof(head), file_) != sizeof(head))
    {
        Close();
        error_ = true;
        return false;
    }
    return true;
}

void TraceWriter::Record(uint32_t tick, uint32_t callIndex, uint32_t op,
                         uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    if (file_ == NULL || error_)
        return;

    Be32(rec_ + 0, tick);
    Be32(rec_ + 4, callIndex);
    Be32(rec_ + 8, op);
    Be32(rec_ + 12, a);
    Be32(rec_ + 16, b);
    Be32(rec_ + 20, c);
    Be32(rec_ + 24, d);

    if (fwrite(rec_, 1, sizeof(rec_), file_) != sizeof(rec_))
        error_ = true;
}

bool TraceWriter::Finish(uint32_t tickCount, uint32_t eventCount)
{
    if (file_ == NULL)
        return false;

    if (fseek(file_, 12, SEEK_SET) != 0)
    {
        error_ = true;
        return false;
    }
    uint8_t counts[8];
    Be32(counts, tickCount);
    Be32(counts + 4, eventCount);
    if (fwrite(counts, 1, sizeof(counts), file_) != sizeof(counts))
        error_ = true;

    Close();
    return !error_;
}

void TraceWriter::Close()
{
    if (file_ != NULL)
    {
        if (fclose(file_) != 0)
            error_ = true;
        file_ = NULL;
    }
}

} // namespace openra_port
