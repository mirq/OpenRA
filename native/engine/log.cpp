// engine/log.cpp -- buffered in-memory logger. See log.h.
#include "log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace openra_port {

namespace {

const int kLineMax = 512;
// Flush also when the buffer itself grows past this, so a burst of lines
// between the 2 s ticks cannot grow memory without bound.
const size_t kBufferFlushWatermark = 128 * 1024;

const char* g_path = NULL;
LogClockFn g_clock = NULL;
uint64_t g_startUs = 0;
uint64_t g_lastFlushUs = 0;

// Staging buffer for unflushed lines.  std::vector is allowed by the C++
// subset outside hot allocation paths; a logger line is not a hot path.
char g_buf[kBufferFlushWatermark + kLineMax + 1];
size_t g_len = 0;

bool g_fileOk = false;
FILE* g_file = NULL;

void WriteOut()
{
    if (g_len == 0)
        return;
    if (g_file != NULL)
    {
        const size_t written = fwrite(g_buf, 1, g_len, g_file);
        if (written != g_len)
        {
            // Disk went away (or the medium is read-only): drop the buffer
            // rather than retry forever. Logging must never kill the game.
            g_fileOk = false;
        }
        else
        {
            fflush(g_file);
        }
    }
    g_len = 0;
}

} // namespace

void LogInit(const char* path, LogClockFn clock)
{
    g_path = path;
    g_clock = clock;
    g_startUs = g_clock ? g_clock() : 0;
    g_lastFlushUs = g_startUs;
    g_len = 0;
    g_fileOk = true;
    g_file = fopen(path, "w");
}

void LogLine(const char* fmt, ...)
{
    if (g_path == NULL)
        return;

    char line[kLineMax];
    const uint64_t nowUs = g_clock ? g_clock() : 0;
    const uint64_t relUs = nowUs - g_startUs;

    // [sss.mmm] prefix, then the formatted message.
    // Whole seconds fit in a 32-bit unsigned long for over a century.
    // MOS2WOS newlib did not format the prior %llu prefix correctly.
    int n = snprintf(line, sizeof(line), "[%lu.%03u] ",
                     (unsigned long)(relUs / 1000000u),
                     (unsigned)((relUs % 1000000u) / 1000u));
    if (n < 0)
        return;
    if ((size_t)n > sizeof(line) - 1)
        n = sizeof(line) - 1;

    va_list args;
    va_start(args, fmt);
    int m = vsnprintf(line + n, sizeof(line) - n, fmt, args);
    va_end(args);
    if (m < 0)
        return;
    if ((size_t)(n + m) > sizeof(line) - 2)
    {
        n = sizeof(line) - 2;
        m = 0;
    }
    line[n + m] = '\n';
    line[n + m + 1] = '\0';

    // Copy the finished line into the staging buffer.
    const size_t need = strlen(line);
    if (g_len + need > kBufferFlushWatermark)
        WriteOut(); // watermark: flush early rather than drop lines
    if (need <= sizeof(g_buf) - g_len)
    {
        memcpy(g_buf + g_len, line, need);
        g_len += need;
    }
}

void LogFlushIfDue(uint64_t nowUs)
{
    if (g_path == NULL || g_len == 0)
        return;
    if (!g_fileOk && g_file == NULL)
        return;
    if (nowUs - g_lastFlushUs < kLogFlushIntervalUs)
        return;
    g_lastFlushUs = nowUs;
    WriteOut();
}

void LogFlushAtExit()
{
    if (g_path == NULL)
        return;
    WriteOut();
    if (g_file != NULL)
    {
        fclose(g_file);
        g_file = NULL;
    }
    g_path = NULL;
}

namespace {
void (*g_abortHandler)() = 0;
}

void SetSimAbortHandler(void (*handler)())
{
    g_abortHandler = handler;
}

void SimAbort()
{
    LogLine("simworld: stopped at an unported path (see the line above); exiting");
    LogFlushAtExit();
    if (g_abortHandler)
        g_abortHandler();
    exit(3);
}

} // namespace openra_port
