// engine/log.h -- buffered in-memory logger (porting manual, §Files).
//
// Never write log lines straight to disk: each stdio write is a dos.library
// trip (60 ms per menu move was measured on WarpOS). Lines are collected in a
// memory buffer and flushed every 2 s and at exit.  The first line of every
// log is the build stamp, so a log from another machine identifies its binary.
//
// No iostream (banned in native/): plain stdio at flush time only.

#ifndef OPENRA_NATIVE_ENGINE_LOG_H
#define OPENRA_NATIVE_ENGINE_LOG_H

#include <stdint.h>

namespace openra_port {

// Signature of the monotone microsecond clock the logger stamps lines with.
typedef uint64_t (*LogClockFn)();

// Create/truncate the log file's memory buffer.  path is opened only at flush
// time.  No "./" prefixes (manual §Files); on WarpOS use a name relative to
// PROGDIR:, e.g. "openra.log".
void LogInit(const char* path, LogClockFn clock);

// Append one formatted line.  Timestamped and newline-terminated here.
// Safe to call at any rate; nothing touches the disk.
void LogLine(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Flush if at least kLogFlushIntervalUs has passed since the last flush.
// Called once per frame from the main loop.
void LogFlushIfDue(uint64_t nowUs);

// Flush and close.  Call on every exit path (also from the abort stubs).
void LogFlushAtExit();

// The simulation reached a path that is not ported (or an impossible state): logs, flushes the log
// and exit()s, so exit handlers release the screen and AHI. abort() skipped them and left the
// board with a dead screen and a held audio device (2026-12-01).
void SimAbort() __attribute__((noreturn));
// An exit handler the program registers once (e.g. the platform shutdown); SimAbort runs it.
void SetSimAbortHandler(void (*handler)());

// Flush cadence (manual: "write it out every 2 s and at exit").
static const uint64_t kLogFlushIntervalUs = 2 * 1000 * 1000;

} // namespace openra_port

#endif // OPENRA_NATIVE_ENGINE_LOG_H
