// platform/platform_m68k.cpp -- the HEADLESS 68k backend (PORTING-WARPOS.md M6 "68k gate").
//
// Only the trace modes (--sim, --simworld, the fixtures) run on this build: no screen, no input,
// no audio. What it provides is the clock (timer.device GetSysTime, microseconds) and the log
// file name. Everything else of the Platform interface answers "not available".
// Built by Makefile.m68k with OPENRA_M68K_BUILD (and never OPENRA_SDL_BUILD).

#if defined(OPENRA_PORTABLE_BUILD) && defined(OPENRA_M68K_BUILD)

#include "platform.h"
#include "platform_frame.h"

#include <exec/types.h>
#include <exec/io.h>
#include <devices/timer.h>
#include <proto/exec.h>
#include <proto/timer.h>

struct Device* TimerBase = NULL;

namespace openra_port {

namespace {

class PlatformM68k : public Platform
{
public:
    PlatformM68k() : port_(NULL), req_(NULL), open_(false), base_(0), haveBase_(false) { OpenTimer(); }
    ~PlatformM68k() { Shutdown(); }

    bool InitScreen(int, int, const char*) { return false; }
    bool ScreenAvailable() const { return false; }

    void Shutdown()
    {
        if (open_)
            CloseDevice((struct IORequest*)req_);
        if (req_)
            DeleteIORequest((struct IORequest*)req_);
        if (port_)
            DeleteMsgPort(port_);
        open_ = false;
        req_ = NULL;
        port_ = NULL;
        TimerBase = NULL;
    }

    uint64_t NowUs()
    {
        if (!open_)
            return 0;
        struct timeval tv;
        GetSysTime(&tv);
        const uint64_t us = uint64_t(tv.tv_secs) * 1000000u + tv.tv_micro;
        if (!haveBase_)
        {
            base_ = us;
            haveBase_ = true;
        }
        return us - base_;
    }

    void SleepUs(uint32_t us)
    {
        const uint64_t end = NowUs() + us;
        while (NowUs() < end) {}
    }

    void Present(const struct FrameBuffer&) {}
    void PollEvents(InputState&) {}
    const char* BackendName() const { return "m68k-headless"; }
    const char* LogFilePath() const { return "PROGDIR:openra.log"; }

private:
    void OpenTimer()
    {
        port_ = CreateMsgPort();
        if (!port_)
            return;
        req_ = (struct timerequest*)CreateIORequest(port_, sizeof(struct timerequest));
        if (!req_)
            return;
        if (OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest*)req_, 0) == 0)
        {
            open_ = true;
            TimerBase = req_->tr_node.io_Device;
        }
    }

    struct MsgPort* port_;
    struct timerequest* req_;
    bool open_;
    uint64_t base_;
    bool haveBase_;
};

} // namespace

unsigned long M68kAvailMem() { return (unsigned long)AvailMem(MEMF_ANY); }

Platform* CreatePlatformM68k() { return new PlatformM68k(); }

} // namespace openra_port

#endif
