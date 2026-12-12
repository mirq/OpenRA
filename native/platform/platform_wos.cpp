// platform/platform_wos.cpp -- WarpOS backend.
//
// Manual rules encoded here:
//  - Every Amiga OS header inside #pragma pack(push, 2)/(pop) (§Toolchain:
//    AmigaOS structs are 2-byte aligned; PPC GCC would align to 4).
//  - Clock is the PPC time base calibrated against DateStamp (wos_clock.c).
//  - Short waits spin on the clock; never WaitTOF/WaitBOOP (§Timing: the RTG
//    display is not the chipset's).
//  - Input: one signal snapshot per frame, then drain the port if signalled.
//  - No "./" path prefixes; the log path is a bare name beside the program.

#if defined(OPENRA_PORTABLE_BUILD) && !defined(OPENRA_SDL_BUILD)

#include "platform.h"
#include "platform_frame.h"
#include "input_wos.h"
#include "wos_frame_probe.h"
#include "wos_clock.h"
#include "wos_ahi.h"
#include "../engine/log.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma pack(push, 2)
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <dos/dosextens.h>
#include <dos/dos.h>          // SIGBREAKF_CTRL_C
#include <dos/var.h>
#include <devices/timer.h>    // struct timeval, Amiga layout (tv_secs/tv_micro)
#include <devices/inputevent.h>
#include <intuition/intuition.h>
#include <graphics/displayinfo.h>
#include <libraries/asl.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>       // SetSignal
#include <proto/asl.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <powerup/ppcproto/cybergraphics.h>
#include <powerup/ppcproto/keymap.h>   // MapRawKey (gaps-ui text input)
#include <powerpc/powerpc.h>
#include <powerpc/powerpc_protos.h>  // WaitTime, CreateTaskPPC
#include <powerpc/tasksPPC.h>        // TASKATTR_* tags
#pragma pack(pop)

struct IntuitionBase* IntuitionBase;
struct GfxBase* GfxBase;
struct Library* CyberGfxBase;
struct Library* AslBase;
struct Library* KeymapBase; // keymap.library: typed characters in the user's keymap (optional)

#ifndef IEQUALIFIER_REPEAT
#define IEQUALIFIER_REPEAT 0x0200
#endif

namespace openra_port {

namespace {
FILE* frameProbe = NULL;
unsigned probeFrame = 0;
}

void StartWosFrameProbe()
{
    const char* enabled = getenv("OPENRA_FRAME_PROBE");
    if (enabled && strcmp(enabled, "1") == 0)
    {
        frameProbe = fopen("PROGDIR:openra-frame-probe.log", "w");
        if (frameProbe)
            MarkWosFrameProbe("probe opened");
        else
            LogLine("wos: could not open frame probe");
    }
}

void MarkWosFrameProbe(const char* stage)
{
    if (frameProbe)
    {
        fprintf(frameProbe, "%u %s\n", probeFrame, stage);
        fflush(frameProbe);
    }
}

void SetWosProbeFrame(unsigned frame) { probeFrame = frame; }

void StopWosFrameProbe()
{
    if (frameProbe)
    {
        MarkWosFrameProbe("probe closing");
        fclose(frameProbe);
        frameProbe = NULL;
    }
}

namespace {
// gaps-ui, text input: the printable ASCII characters a key press types. keymap.library's MapRawKey gives them in the
// user's keymap (a German keyboard types its own layout); without the library, or for a key it maps to nothing printable,
// the fixed US table of input_wos.cpp stands in. Dead keys are not composed (ie_EventAddress stays NULL). Backspace is 8.
// The InputEvent and the buffer are static: the 68k side reads and writes them (the inline call flushes the caches).
void TypedChars(uint16_t code, uint16_t qualifier, InputState& in)
{
    if (code & IECODE_UP_PREFIX)
        return;
    const uint8_t raw = uint8_t(code & 0x7f);
    if (raw == 0x41) // Backspace (rawkey; MapRawKey would return 0x08 as well)
    {
        in.PushText(8);
        return;
    }
    if (qualifier & (IEQUALIFIER_CONTROL | IEQUALIFIER_LALT | IEQUALIFIER_RALT | IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND))
        return; // shortcuts type nothing
    if (KeymapBase)
    {
        static struct InputEvent ie;
        static char buf[12];
        memset(&ie, 0, sizeof(ie));
        ie.ie_Class = IECLASS_RAWKEY;
        ie.ie_Code = code;
        ie.ie_Qualifier = qualifier & ~IEQUALIFIER_REPEAT;
        const WORD n = MapRawKey(&ie, buf, sizeof(buf), NULL);
        if (n > 0)
        {
            for (WORD i = 0; i < n; ++i)
                if (buf[i] >= 32 && buf[i] < 127)
                    in.PushText(buf[i]);
            return; // function / cursor keys map to escape sequences (CSI 0x9B ...): no text
        }
    }
    const char c = InputWosUsChar(raw, (qualifier & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) != 0, (qualifier & IEQUALIFIER_CAPSLOCK) != 0);
    if (c)
        in.PushText(c);
}

uint64_t NowUsPPC()
{
    // The time base (OpenCMR2's wos_clock): spinning on GetSysTimePPC hung the
    // A4000 within seconds on 2026-11-28 (frozen screen, 68k side dead).
    return WosClock_Micros();
}

void FlushCache(const void* data, size_t size)
{
    const uintptr_t start = reinterpret_cast<uintptr_t>(data);
    for (uintptr_t p = start & ~uintptr_t(31); p < start + size; p += 32)
        __asm__ __volatile__("dcbf 0,%0" : : "r"(p) : "memory");
    __asm__ __volatile__("sync" : : : "memory");
}

// The waker (civctp2 amiga_clock.c, porting notes item 4). In Amiberry's PPC
// emulation a PPC with no ready task naps, and then a task waiting for a 68k
// call can stall for about a minute; our frame loop's clock and RTG writes
// froze exactly that way, intermittently. A PPC task at pri -100 that wakes
// the scheduler every 2 ms keeps the PPC serviced. It touches nothing but
// these flags: no C library, no heap.
volatile int g_wakerQuit;
volatile int g_wakerRunning;

void Waker(void)
{
    while (!g_wakerQuit)
        WaitTime(0, 2000);
    g_wakerRunning = 0;
}

} // namespace

// Named (not static): wos_waker.h exposes these to every entry point.
void StartWaker()
{
    if (g_wakerRunning)
        return;
    const char* waker = getenv("OPENRA_WAKER");
    if (waker && strcmp(waker, "0") == 0)
        return;
    TagItem tags[] = {
        {TASKATTR_CODE,      reinterpret_cast<ULONG>(&Waker)},
        {TASKATTR_NAME,      reinterpret_cast<ULONG>("OpenRA waker")},
        {TASKATTR_PRI,       static_cast<ULONG>(-100)},
        {TASKATTR_NICE,      20},
        {TASKATTR_INHERITR2, TRUE},
        {TAG_DONE,           0}
    };
    g_wakerQuit = 0;
    g_wakerRunning = 1;
    if (!CreateTaskPPC(tags))
        g_wakerRunning = 0;
    LogLine("wos: waker task %s", g_wakerRunning ? "started" : "FAILED to start");
}

void StopWaker()
{
    if (!g_wakerRunning)
        return;
    g_wakerQuit = 1;
    // Its last instructions after the flag, then it is gone.
    for (int i = 0; g_wakerRunning && i < 500; ++i)
        WaitTime(0, 2000);
    WaitTime(0, 2000);
}

bool ModeFits(ULONG id, int width, int height)
{
    return id != INVALID_ID && IsCyberModeID(id)
        && GetCyberIDAttr(CYBRIDATTR_DEPTH, id) == 8
        && GetCyberIDAttr(CYBRIDATTR_BPPIX, id) == 1
        && GetCyberIDAttr(CYBRIDATTR_PIXFMT, id) == PIXFMT_LUT8
        && GetCyberIDAttr(CYBRIDATTR_WIDTH, id) >= static_cast<ULONG>(width)
        && GetCyberIDAttr(CYBRIDATTR_HEIGHT, id) >= static_cast<ULONG>(height);
}

ULONG ReadMode(const char* value)
{
    if (!value || !*value)
        return INVALID_ID;
    char* end;
    errno = 0;
    const ULONG id = strtoul(value, &end, 0);
    if (errno != 0 || end == value)
        return INVALID_ID;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')
        ++end;
    return *end == '\0' ? id : INVALID_ID;
}

ULONG RequestMode(int width, int height)
{
    AslBase = OpenLibrary("asl.library", 38);
    if (!AslBase)
        return INVALID_ID;
    TagItem tags[] = {
        {ASLSM_MinWidth, static_cast<ULONG>(width)},
        {ASLSM_MinHeight, static_cast<ULONG>(height)},
        {ASLSM_MinDepth, 8}, {ASLSM_MaxDepth, 8}, {TAG_DONE, 0}
    };
    auto* req = static_cast<ScreenModeRequester*>(AllocAslRequest(ASL_ScreenModeRequest, tags));
    ULONG id = INVALID_ID;
    if (req)
    {
        if (AslRequest(req, NULL))
            id = req->sm_DisplayID;
        FreeAslRequest(req);
    }
    CloseLibrary(AslBase);
    AslBase = NULL;
    return id;
}

ULONG ChooseMode(int width, int height, bool& saveChoice)
{
    const char* ask = getenv("OPENRA_REQUEST_MODE");
    if (ask && strcmp(ask, "1") == 0)
    {
        const ULONG id = RequestMode(width, height);
        if (ModeFits(id, width, height))
        {
            saveChoice = true;
            return id;
        }
        LogLine("wos: no valid RTG mode selected in ASL; trying defaults");
    }

    const char* value = getenv("OPENRA_MODE");
    const ULONG envMode = ReadMode(value);
    if (ModeFits(envMode, width, height))
        return envMode;
    if (value && *value)
        LogLine("wos: ignoring invalid OPENRA_MODE");

    if (FILE* config = fopen("PROGDIR:openra.mode", "r"))
    {
        char line[64];
        const bool complete = fgets(line, sizeof(line), config)
            && (strchr(line, '\n') || feof(config));
        const ULONG id = complete ? ReadMode(line) : INVALID_ID;
        fclose(config);
        if (ModeFits(id, width, height))
            return id;
        LogLine("wos: ignoring invalid openra.mode");
    }
    const int sizes[][2] = {{width, height}, {800, 600}, {1024, 768}};
    for (const auto& size : sizes)
    {
        if (size[0] < width || size[1] < height)
            continue;
        TagItem tags[] = {
            {CYBRBIDTG_Depth, 8},
            {CYBRBIDTG_NominalWidth, static_cast<ULONG>(size[0])},
            {CYBRBIDTG_NominalHeight, static_cast<ULONG>(size[1])},
            {TAG_DONE, 0}
        };
        const ULONG id = BestCModeIDTagList(tags);
        if (ModeFits(id, width, height))
            return id;
    }
    return INVALID_ID;
}

class PlatformWos : public Platform
{
public:
    ~PlatformWos() override { Shutdown(); }

    bool InitScreen(int width, int height, const char* title) override
    {
        // Start the waker before anything can stall on a 68k call (Amiberry
        // PPC nap; see Waker above). Cheap on real hardware.
        StartWaker();
        IntuitionBase = reinterpret_cast<struct IntuitionBase*>(OpenLibrary("intuition.library", 39));
        GfxBase = reinterpret_cast<struct GfxBase*>(OpenLibrary("graphics.library", 39));
        CyberGfxBase = OpenLibrary("cybergraphics.library", 41);
        KeymapBase = OpenLibrary("keymap.library", 36); // optional: the fixed US table is the fallback
        if (!IntuitionBase || !GfxBase || !CyberGfxBase)
        {
            LogLine("wos: required RTG libraries unavailable");
            return false;
        }
        bool saveChoice = false;
        const ULONG id = ChooseMode(width, height, saveChoice);
        if (id == INVALID_ID)
        {
            LogLine("wos: no LUT8 RTG mode fits %dx%d", width, height);
            return false;
        }
        const ULONG sw = GetCyberIDAttr(CYBRIDATTR_WIDTH, id);
        const ULONG sh = GetCyberIDAttr(CYBRIDATTR_HEIGHT, id);
        TagItem screenTags[] = {
            {SA_DisplayID, id}, {SA_Width, sw}, {SA_Height, sh}, {SA_Depth, 8},
            {SA_Quiet, TRUE}, {SA_ShowTitle, FALSE}, {SA_Draggable, FALSE},
            {SA_Title, reinterpret_cast<ULONG>(title)}, {SA_Type, CUSTOMSCREEN}, {TAG_DONE, 0}
        };
        screen = OpenScreenTagList(NULL, screenTags);
        if (!screen)
        {
            LogLine("wos: OpenScreen failed for mode 0x%08lx", id);
            return false;
        }
        TagItem windowTags[] = {
            {WA_CustomScreen, reinterpret_cast<ULONG>(screen)}, {WA_Width, sw}, {WA_Height, sh},
            {WA_Backdrop, TRUE}, {WA_Borderless, TRUE}, {WA_Activate, TRUE},
            {WA_SimpleRefresh, TRUE}, {WA_NoCareRefresh, TRUE}, {WA_RMBTrap, TRUE},
            // No MOUSEMOVE: each message costs three 68k trips; the position is read once a poll.
            {WA_IDCMP, IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW},
            {TAG_DONE, 0}
        };
        window = OpenWindowTagList(NULL, windowTags);
        if (!window)
        {
            LogLine("wos: OpenWindow failed");
            return false;
        }
        port = window->UserPort;
        portSignal = 1UL << port->mp_SigBit;
        x = (sw - width) / 2;
        y = (sh - height) / 2;
        SetRast(&screen->RastPort, 0);
        Forbid();
        driverCopy = FindName(&SysBase->LibList, "uaegfx.card") != NULL;
        Permit();
        const char* copyMode = getenv("OPENRA_RTG_COPY");
        if (copyMode && strcmp(copyMode, "driver") == 0)
            driverCopy = true;
        else if (copyMode && strcmp(copyMode, "direct") == 0)
        {
            driverCopy = false;
            directOnly = true;
        }
        else if (copyMode && *copyMode)
            LogLine("wos: ignoring invalid OPENRA_RTG_COPY");
        if (!driverCopy)
        {
            shadow = static_cast<uint8_t*>(malloc(size_t(width) * height));
            dirty = static_cast<uint8_t*>(malloc(height));
            if (!shadow || !dirty)
                LogLine("wos: no row shadow; copying all rows");
        }
        if (saveChoice)
        {
            char mode[16];
            const int len = snprintf(mode, sizeof(mode), "0x%08lx", id);
            if (!SetVar("OPENRA_MODE", mode, len, GVF_GLOBAL_ONLY | GVF_SAVE_VAR))
                LogLine("wos: could not save OPENRA_MODE to ENV/ENVARC");
        }
        ScreenToFront(screen);
        ActivateWindow(window);
        // The engine draws its own pointer: give the window an empty sprite (chip memory).
        blankPointer = static_cast<UWORD*>(AllocVec(6 * sizeof(UWORD), MEMF_CHIP | MEMF_CLEAR));
        if (blankPointer)
            SetPointer(window, blankPointer, 1, 16, 0, 0);
        LogLine("wos: LUT8 mode 0x%08lx %lux%lu, %s", id, sw, sh,
                driverCopy ? "driver copy" : directOnly ? "bitmap lock (no fallback)" : "bitmap lock");
        return true;
    }

    bool ScreenAvailable() const override { return window != NULL; }

    bool OpenAudio(uint32_t* rate, uint32_t mode, AudioRender render) override
    {
        // 20 ms blocks (one frame), OpenCMR2's ring.
        if (!AmigaAhi_Open(rate, mode, 20, 2048, render))
        {
            LogLine("wos: no sound: %s", AmigaAhi_Message());
            return false;
        }
        LogLine("wos: %s (latency %lu ms)", AmigaAhi_Message(), (unsigned long)AmigaAhi_GetLatencyMs());
        audioOpen = true;
        return true;
    }

    void PumpAudio() override
    {
        if (audioOpen)
            AmigaAhi_Pump();
    }

    void Shutdown() override
    {
        if (audioOpen)
            AmigaAhi_Close();
        audioOpen = false;
        StopWaker();
        if (window)
        {
            ClearPointer(window);
            CloseWindow(window);
        }
        if (blankPointer) FreeVec(blankPointer);
        blankPointer = NULL;
        if (screen) CloseScreen(screen);
        if (KeymapBase) CloseLibrary(KeymapBase);
        KeymapBase = NULL;
        if (CyberGfxBase) CloseLibrary(CyberGfxBase);
        if (GfxBase) CloseLibrary(reinterpret_cast<Library*>(GfxBase));
        if (IntuitionBase) CloseLibrary(reinterpret_cast<Library*>(IntuitionBase));
        free(shadow);
        free(dirty);
        shadow = dirty = NULL;
        shadowValid = paletteLoaded = copyFailed = false;
        directOnly = false;
        portSignal = 0;
        window = NULL;
        screen = NULL;
        port = NULL;
        CyberGfxBase = NULL;
        GfxBase = NULL;
        IntuitionBase = NULL;
    }

    uint64_t NowUs() override { return NowUsPPC(); }

    void SleepUs(uint32_t us) override
    {
        // Spin on the PPC timebase (manual §Timing: WaitTime overslept ~13 ms).
        const uint64_t deadline = NowUsPPC() + us;
        while (NowUsPPC() < deadline)
        {
        }
    }

    void Present(const FrameBuffer& fb) override
    {
        if (!window)
            return;
        if (!paletteLoaded || lastPalette != fb.paletteGen)
        {
            ULONG colors[1 + 3 * kFramePaletteSize + 1];
            colors[0] = static_cast<ULONG>(kFramePaletteSize) << 16;
            for (int i = 0; i < kFramePaletteSize; ++i)
                for (int c = 0; c < 3; ++c)
                    colors[1 + 3 * i + c] = ((fb.palette[i] >> (16 - c * 8)) & 255u) * 0x01010101u;
            colors[1 + 3 * kFramePaletteSize] = 0;
            MarkWosFrameProbe("LoadRGB32 enter");
            LoadRGB32(&screen->ViewPort, colors);
            MarkWosFrameProbe("LoadRGB32 return");
            lastPalette = fb.paletteGen;
            paletteLoaded = true;
        }

        if (!driverCopy)
        {
            const bool trackRows = shadow && dirty;
            if (trackRows)
            {
                bool any = false;
                for (int row = 0; row < fb.height; ++row)
                {
                    const size_t offset = size_t(row) * fb.width;
                    dirty[row] = !shadowValid || memcmp(shadow + offset, fb.pixels + offset, fb.width) != 0;
                    any |= dirty[row] != 0;
                }
                if (!any)
                    return;
            }
            APTR base = NULL;
            ULONG pitch = 0;
            ULONG format = ~0UL;
            TagItem tags[] = {
                {LBMI_BASEADDRESS, reinterpret_cast<ULONG>(&base)},
                {LBMI_BYTESPERROW, reinterpret_cast<ULONG>(&pitch)},
                {LBMI_PIXFMT, reinterpret_cast<ULONG>(&format)}, {TAG_DONE, 0}
            };
            MarkWosFrameProbe("LockBitMapTagList enter");
            APTR lock = LockBitMapTagList(screen->RastPort.BitMap, tags);
            // No probe I/O while the bitmap is locked.
            if (lock)
            {
                const bool valid = base && format == PIXFMT_LUT8 && pitch >= x + fb.width;
                if (valid)
                    for (int row = 0; row < fb.height; ++row)
                        if (!trackRows || dirty[row])
                            memcpy(static_cast<uint8_t*>(base) + (y + row) * pitch + x,
                                   fb.pixels + row * fb.width, fb.width);
                UnLockBitMap(lock);
                MarkWosFrameProbe("UnLockBitMap return");
                if (valid)
                {
                    if (trackRows)
                    {
                        for (int row = 0; row < fb.height; ++row)
                            if (dirty[row])
                            {
                                const size_t offset = size_t(row) * fb.width;
                                memcpy(shadow + offset, fb.pixels + offset, fb.width);
                            }
                        shadowValid = true;
                    }
                    return;
                }
            }
            shadowValid = false;
            if (directOnly)
            {
                if (!copyFailed)
                    LogLine("wos: direct bitmap lock unavailable; no fallback requested");
                copyFailed = true;
                return;
            }
        }
        // Indexed source and destination: preserve pen numbers, not RGB values.
        MarkWosFrameProbe("WritePixelArray enter");
        const ULONG written = WritePixelArray(fb.pixels, 0, 0, fb.width, &screen->RastPort, x, y,
                                              fb.width, fb.height, RECTFMT_LUT8);
        MarkWosFrameProbe("WritePixelArray return");
        if (written !=
            static_cast<ULONG>(fb.width * fb.height) && !copyFailed)
        {
            LogLine("wos: indexed driver copy incomplete");
            copyFailed = true;
        }
    }

    void PollEvents(InputState& in) override
    {
        // Snapshot Ctrl-C and clear only the port bit before draining the queue.
        MarkWosFrameProbe("SetSignal enter");
        const ULONG signals = SetSignal(0, portSignal);
        MarkWosFrameProbe("SetSignal return");
        if (signals & SIGBREAKF_CTRL_C)
            in.quit = true;
        if (window)
        {
            // One 68k call: Intuition keeps these current. Copied, not read directly (68k memory).
            WORD pos[8] __attribute__((aligned(32))) = {0};
            FlushCache(pos, sizeof(pos));
            CopyMem(&window->MouseY, pos, 2 * sizeof(WORD));
            FlushCache(pos, sizeof(pos));
            in.SetMouse(pos[1] - static_cast<int>(x), pos[0] - static_cast<int>(y));
        }
        if (port && (signals & portSignal))
        {
            for (;;)
            {
                MarkWosFrameProbe("GetMsg enter");
                Message* msg = GetMsg(port);
                MarkWosFrameProbe("GetMsg return");
                if (!msg)
                    break;
                // Copy through the 68k: its writes need not be visible in the PPC cache.
                IntuiMessage event;
                FlushCache(&event, sizeof(event));
                MarkWosFrameProbe("CopyMem IDCMP enter");
                CopyMem(msg, &event, sizeof(event));
                MarkWosFrameProbe("CopyMem IDCMP return");
                FlushCache(&event, sizeof(event));
                MarkWosFrameProbe("ReplyMsg enter");
                ReplyMsg(msg);
                MarkWosFrameProbe("ReplyMsg return");
                if (event.Class == IDCMP_RAWKEY)
                {
                    TypedChars(event.Code, event.Qualifier, in); // gaps-ui: text fields (auto-repeat included)
                    if (!(event.Qualifier & IEQUALIFIER_REPEAT)) // key auto-repeat is not a press
                        InputApplyWosRawkey(event.Code & 0x7f, !(event.Code & IECODE_UP_PREFIX), in);
                }
                else if (event.Class == IDCMP_MOUSEBUTTONS)
                    ApplyButton(event.Code, in);
                else if (event.Class == IDCMP_INACTIVEWINDOW)
                    in.ReleaseAll();
            }
        }
    }

    static void ApplyButton(UWORD code, InputState& in)
    {
        const bool down = !(code & IECODE_UP_PREFIX);
        switch (code & 0x7f)
        {
            case IECODE_LBUTTON: in.SetButton(MOUSE_LEFT, down); break;
            case IECODE_RBUTTON: in.SetButton(MOUSE_RIGHT, down); break;
            case IECODE_MBUTTON: in.SetButton(MOUSE_MIDDLE, down); break;
        }
    }

    const char* BackendName() const override { return "warpos"; }

    // Beside the program, independent of the launching shell's current directory.
    const char* LogFilePath() const override { return "PROGDIR:openra.log"; }

private:
    Screen* screen = NULL;
    Window* window = NULL;
    MsgPort* port = NULL;
    ULONG portSignal = 0;
    ULONG x = 0, y = 0;
    uint32_t lastPalette = 0;
    bool paletteLoaded = false;
    bool driverCopy = false;
    bool directOnly = false;
    bool copyFailed = false;
    UWORD* blankPointer = NULL;
    bool audioOpen = false;
    uint8_t* shadow = NULL;
    uint8_t* dirty = NULL;
    bool shadowValid = false;
};

Platform* CreatePlatformWos()
{
    return new PlatformWos();
}

} // namespace openra_port

#endif // OPENRA_PORTABLE_BUILD && !OPENRA_SDL_BUILD
