// main.cpp -- M0 hello-world for the OpenRA WarpOS port.
//
// Milestone exit test (PORTING-WARPOS.md §5 M0): two binaries, one log
// format, build stamp in both. The Linux build opens the 8-bit SDL window
// and shows the test pattern; the WarpOS build runs headless (screen is M2)
// at the same paced rate, printing the log and quitting on CTRL-C.
//
// `--ticks N` (or env OPENRA_AUTO=N) exits after N frames: the seed of the
// manual's "self-running mode" so board measurements need nobody at the keys.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(OPENRA_PORTABLE_BUILD) && !defined(OPENRA_SDL_BUILD)
// WarpOS build: raw DOS diagnostics. File scope: proto includes must never
// land inside a namespace (their DOSBase/SysBase externs must be global).
#pragma pack(push, 2)
#include <exec/types.h>
#include <proto/dos.h>
#pragma pack(pop)
#endif
#include <string.h>
#if defined(OPENRA_M68K_BUILD)
namespace openra_port { unsigned long M68kAvailMem(); } // platform_m68k.cpp (exec.h's macros clash with the sim's names)
#endif

#include "engine/log.h"
#include "engine/mathfixture.h"
#include "engine/pathfixture.h"
#include "engine/densefixture.h"
#include "engine/movefixture.h"
#include "engine/blockfixture.h"
#include "engine/occfixture.h"
#include "engine/actfixture.h"
#include "engine/blockedfixture.h"
#include "engine/camera.h"
#include "engine/livescene.h"
#include "engine/simworld.h"
#include "script/mission.h"
#include "script/luahost.h"
#include "engine/hpffixture.h"
#include "game/game.h"
#ifdef OPENRA_WOSDBG
#include "wosdbg.h" // WOSDBG=1 builds: crash reports / remote gdb (ENV:WOSDBG)
#endif
#include "engine/pack.h"
#include "engine/render.h"
#include "engine/sim.h"
#include "engine/orderfile.h"
#include "platform/platform.h"
#include "platform/platform_frame.h"
#include "platform/wos_frame_probe.h"
#include "platform/wos_waker.h"
#if !defined(OPENRA_SDL_BUILD) && !defined(OPENRA_M68K_BUILD)
#include "platform/wos_ahi.h"
#endif
#include "build_stamp.h"

using namespace openra_port;

namespace {

Platform* g_platformForLog = NULL;
uint64_t LogClock() { return g_platformForLog ? g_platformForLog->NowUs() : 0; }

// Backend selection: the makefile links exactly one platform file set.
// SimAbort's exit handler: the screen, the input window and AHI go back to the system.
static Platform* g_abortPlatform = NULL;
static void ShutdownPlatformForAbort()
{
    if (g_abortPlatform)
        g_abortPlatform->Shutdown();
    g_abortPlatform = NULL;
}

Platform* CreatePlatform()
{
#if defined(OPENRA_SDL_BUILD)
    return CreatePlatformSDL();
#elif defined(OPENRA_M68K_BUILD)
    return CreatePlatformM68k();
#else
    return CreatePlatformWos();
#endif
}

// Scene pack for the window loop: --pack FILE (a PackBuilder `d2kmap ... banks` pack). The
// loop then scrolls the real scene instead of drawing the test pattern.
const char* ParsePackArg(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
            return argv[i + 1];
    return NULL;
}

// --data DIR: the game (menus + missions) with ui.pack and <map>.pack from DIR ("RAM:", "packs/").
const char* ParseDataArg(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--data") == 0 && i + 1 < argc)
            return argv[i + 1];
    return NULL;
}

// --shot N FILE: write frame N (768-byte palette, then 640x480 indexed pixels) to FILE.
// --input FILE: scripted input, one event per line, applied after that frame's poll:
//   <frame> move <x> <y> | <frame> down|up left|right | <frame> key esc|up|down|left|right|return|space|tab|help|backspace|a..z|0..9
//   | <frame> text STRING (typed characters, gaps-ui)
//   (ctrl+ shift+ alt+ prefixes for one frame) | <frame> mod ctrl|shift|alt down|up (held)
// Both are test aids for runs without a person at the machine.
struct ScriptedInput
{
    FILE* file;
    long nextFrame;
    char line[96];

    ScriptedInput() : file(NULL), nextFrame(-1) { line[0] = 0; }

    bool OpenScript(const char* path) // not Open: an AmigaDOS macro
    {
        file = fopen(path, "r");
        return file != NULL && Next();
    }

    bool Next()
    {
        nextFrame = -1;
        while (file && fgets(line, sizeof(line), file))
            if (sscanf(line, "%ld", &nextFrame) == 1)
                return true;
        return false;
    }

    void Apply(uint32_t frame, InputState& in)
    {
        while (nextFrame >= 0 && uint32_t(nextFrame) <= frame)
        {
            char what[16] = "", arg[16] = "";
            int x = 0, y = 0;
            // No scanf "%*" suppression: the MOS2WOS newlib's sscanf did not deliver the events on the board.
            const char* rest = line;
            while (*rest == ' ')
                ++rest;
            while (*rest >= '0' && *rest <= '9')
                ++rest; // past the frame number
            char verb[16];
            if (sscanf(rest, "%15s %15s", what, arg) >= 1)
            {
                if (strcmp(what, "move") == 0 && sscanf(rest, "%15s %d %d", verb, &x, &y) == 3)
                    in.SetMouse(x, y);
                else if (strcmp(what, "down") == 0 || strcmp(what, "up") == 0)
                    in.SetButton(strcmp(arg, "right") == 0 ? MOUSE_RIGHT : MOUSE_LEFT, what[0] == 'd');
                else if (strcmp(what, "key") == 0)
                {
                    // "<frame> key [ctrl+][shift+][alt+]NAME": NAME esc up down left right return space tab help,
                    // a letter or a digit; the modifiers count for that frame only (package D).
                    char* name = arg;
                    if (strcmp(name, "backspace") == 0)
                    {
                        in.PushText(8);
                        Next();
                        continue;
                    }
                    for (;;)
                    {
                        KeyCode m = strncmp(name, "ctrl+", 5) == 0 ? KEY_CTRL : strncmp(name, "shift+", 6) == 0 ? KEY_SHIFT :
                                    strncmp(name, "alt+", 4) == 0 ? KEY_ALT : KEY_NONE;
                        if (m == KEY_NONE)
                            break;
                        in.keyPressed[m] = true;
                        name += m == KEY_CTRL ? 5 : m == KEY_SHIFT ? 6 : 4;
                    }
                    const KeyCode k = strcmp(name, "esc") == 0 ? KEY_ESCAPE : strcmp(name, "up") == 0 ? KEY_UP :
                                      strcmp(name, "down") == 0 ? KEY_DOWN : strcmp(name, "left") == 0 ? KEY_LEFT :
                                      strcmp(name, "right") == 0 ? KEY_RIGHT : strcmp(name, "space") == 0 ? KEY_SPACE :
                                      strcmp(name, "tab") == 0 ? KEY_TAB : strcmp(name, "help") == 0 ? KEY_HELP :
                                      (name[0] >= 'a' && name[0] <= 'z' && name[1] == 0) ? KeyCode(KEY_A + (name[0] - 'a')) :
                                      (name[0] >= '0' && name[0] <= '9' && name[1] == 0) ? KeyCode(KEY_0 + (name[0] - '0')) :
                                      KEY_RETURN;
                    in.keyPressed[k] = true;
                }
                else if (strcmp(what, "text") == 0)
                {
                    // "<frame> text STRING": typed characters (the rest of the line, spaces included): gaps-ui text fields
                    const char* t = strstr(rest, "text") + 4;
                    if (*t == ' ')
                        ++t;
                    for (; *t && *t != '\n' && *t != '\r'; ++t)
                        in.PushText(*t);
                }
                else if (strcmp(what, "mod") == 0)
                {
                    // "<frame> mod ctrl|shift|alt down|up": a modifier held across frames (ctrl-click, shift-click)
                    char how[16] = "";
                    sscanf(line, "%*d %*s %*s %15s", how);
                    const KeyCode m = strcmp(arg, "ctrl") == 0 ? KEY_CTRL : strcmp(arg, "alt") == 0 ? KEY_ALT : KEY_SHIFT;
                    in.keyDown[m] = strcmp(how, "down") == 0;
                }
            }
            Next();
        }
    }
};

bool WriteShot(const char* path, const FrameBuffer& fb)
{
    FILE* f = fopen(path, "wb");
    if (!f)
        return false;
    for (int i = 0; i < 256; ++i)
    {
        const uint8_t rgb[3] = { uint8_t(fb.palette[i] >> 16), uint8_t(fb.palette[i] >> 8), uint8_t(fb.palette[i]) };
        fwrite(rgb, 1, 3, f);
    }
    fwrite(fb.pixels, 1, size_t(fb.width) * fb.height, f);
    return fclose(f) == 0;
}

long ParseTicksArg(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--ticks") == 0 && i + 1 < argc)
            return atol(argv[i + 1]);
    }
    // Manual §Testing: automated runs via environment switches (SetEnv).
    const char* env = getenv("OPENRA_AUTO");
    return env != NULL ? atol(env) : 0;
}

// Headless determinism mode (M1): RunSimTicks(ticks, seed, trace) -- no
// screen, no pacing, no input. Exit test: byte-identical traces on repeated
// runs, and byte-identical to the C# runner's expected file.
// Headless determinism mode (M1): RunSimTicks(ticks, seed, trace) -- no
// screen, no pacing, no input. Exit test: byte-identical traces on repeated
// runs, and byte-identical to the C# runner's expected file.
//
// --smoke: staged startup bisect for board bring-up. Each stage prints a
// marker to stdout BEFORE the next potentially-stuck step, so a hang names
// its own stage: 0 = libc alive, 1 = platform construct, 2 = fopen/log,
// 3 = clock, 4 = flush+exit. Run with --smoke <stage-limit>.
int RunSmokeMode(int limit)
{
    printf("smoke0: libc alive\n");
    fflush(stdout);
    if (limit <= 0)
        return 0;

    Platform* platform = CreatePlatform();
    printf("smoke1: platform %s constructed\n",
           platform ? platform->BackendName() : "NULL");
    fflush(stdout);
    if (platform == NULL || limit <= 1)
        return 0;
    g_platformForLog = platform;

    LogInit(platform->LogFilePath(), LogClock);
    LogLine("build %s", OPENRA_BUILD_STAMP);
    printf("smoke2: log opened + first line buffered\n");
    fflush(stdout);
    if (limit <= 2)
        return 0;

    const uint64_t now = platform->NowUs();
    printf("smoke3: clock %lu s\n", (unsigned long)(now / 1000000u)); // no %llu on WarpOS
    fflush(stdout);
    if (limit <= 3)
        return 0;

    LogFlushAtExit();
    printf("smoke4: log flushed, exiting clean\n");
    fflush(stdout);
    platform->Shutdown();
    delete platform;
    g_platformForLog = NULL;
    return 0;
}

#if defined(OPENRA_SDL_BUILD)
int RunDosTestMode()
{
    // Linux: stdio sanity only.
    FILE* f = fopen("t_stdio.bin", "w");
    if (f != NULL)
    {
        if (fwrite("stdio-ok", 1, 8, f) == 8 && fclose(f) == 0)
            return 2;
    }
    return 0;
}
#else
// Board diagnostics: file I/O bisect. Return-code bitmask (visible via
// `echo RC: RC`, since newlib stdout may be serial-routed on WarpOS):
//   bit0 = dos.library Open/Write/Close on RAM:      (raw DOS path)
//   bit1 = newlib fopen/fwrite/fclose on RAM:        (stdio path)
//   bit2 = dos.library Open/Write/Close on CWD       (the drawer we run in)
//   bit3 = newlib fopen on CWD
int RunDosTestMode()
{
    int rc = 0;
    // --- raw DOS, RAM: ---
    {
        BPTR f = Open((CONST_STRPTR)"RAM:t_dos.bin", MODE_NEWFILE);
        if (f != 0)
        {
            const char* msg = "dos-ok";
            if (Write(f, (APTR)msg, 6) == 6)
                rc |= 1;
            Close(f);
        }
    }
    // --- stdio, RAM: ---
    {
        FILE* f = fopen("RAM:t_stdio.bin", "w");
        if (f != NULL)
        {
            if (fwrite("stdio-ok", 1, 8, f) == 8 && fclose(f) == 0)
                rc |= 2;
        }
    }
    // --- raw DOS, CWD (name is relative: no ./ prefix, manual §Files) ---
    {
        BPTR f = Open((CONST_STRPTR)"t_dos_cwd.bin", MODE_NEWFILE);
        if (f != 0)
        {
            const char* msg = "dos-cwd-ok";
            if (Write(f, (APTR)msg, 10) == 10)
                rc |= 4;
            Close(f);
        }
    }
    // --- stdio, CWD ---
    {
        FILE* f = fopen("t_stdio_cwd.bin", "w");
        if (f != NULL)
        {
            if (fwrite("stdio-cwd-ok", 1, 12, f) == 12 && fclose(f) == 0)
                rc |= 8;
        }
    }
    return rc;
}
#endif

int RunSimMode(int argc, char** argv)
{
    long ticks = 1000;
    long seed = 42;
    const char* tracePath = "trace.bin";
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--ticks") == 0 && i + 1 < argc)
            ticks = atol(argv[i + 1]);
        else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc)
            seed = atol(argv[i + 1]);
        else if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc)
            tracePath = argv[i + 1];
    }

    Platform* platform = CreatePlatform();
    if (platform == NULL)
        return 1;
    g_platformForLog = platform;
    LogInit(platform->LogFilePath(), LogClock);
    LogLine("build %s", OPENRA_BUILD_STAMP);
    LogLine("backend %s, sim mode: ticks %ld, seed %ld, trace '%s'",
            platform->BackendName(), ticks, seed, tracePath);

    const SimRunResult r = RunSimTicks((int)ticks, (int32_t)seed, tracePath);
    LogLine("sim: %u ticks, %u RNG calls (RNG TotalCount %u), trace %s",
            r.ticksRun, r.events, r.totalRngCalls,
            r.traceOk ? "written" : "FAILED");

    LogFlushAtExit();
    platform->Shutdown();
    delete platform;
    g_platformForLog = NULL;
    return r.traceOk && r.ticksRun == (uint32_t)ticks ? 0 : 1;
}

// M3 pack parity: load an OPAK fixture pack, verify every directory field and
// the known multi-byte values, and write the same text dump the pinned C#
// PackBuilder produces. Any mismatch -> nonzero exit, no dump written.
int RunPackTestMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* dumpPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc)
            dumpPath = argv[++i];
    }
    if (!packPath || !dumpPath)
    {
        fprintf(stderr, "usage: --packtest --pack FILE --dump OUT\n");
        return 2;
    }

    StartWaker();
    char err[128];
    PackFile pack;
    if (!pack.Load(packPath, err, sizeof(err)))
    {
        fprintf(stderr, "packtest: %s\n", err);
        StopWaker();
        return 1;
    }

    // Directory contract.
    if (pack.EntryCount() != 7)
    {
        fprintf(stderr, "packtest: entry count %u != 7\n", pack.EntryCount());
        return 1;
    }
    struct { const char* name; uint32_t type; uint32_t size; } want[] = {
        { "meta",    PACK_TYPE_META, 20 },
        { "palette", PACK_TYPE_PAL8, 768 },
        { "tile0",   PACK_TYPE_TIL8, 260 },
        { "tile1",   PACK_TYPE_TIL8, 260 },
        { "tileodd", PACK_TYPE_TIL8, 10 },
        { "map",     PACK_TYPE_MAPX, 120004 },
        { "screen",  PACK_TYPE_SCRN, 38 },
    };
    int idx[7];
    for (int i = 0; i < 7; ++i)
    {
        idx[i] = pack.FindEntry(want[i].name);
        if (idx[i] < 0 || pack.EntryType(idx[i]) != want[i].type ||
            pack.EntrySize(idx[i]) != want[i].size)
        {
            fprintf(stderr, "packtest: entry '%s' type/size mismatch\n", want[i].name);
            return 1;
        }
    }

    // meta: the multi-byte canaries.
    uint8_t meta[20];
    if (!pack.ReadEntry(idx[0], meta, sizeof(meta)) ||
        PackFile::ReadU32(meta) != 0xCAFEBABEu ||
        PackFile::ReadU16(meta + 4) != 0x1234u ||
        PackFile::ReadU16(meta + 6) != 0x5678u ||
        memcmp(meta + 8, "OPAK-fixture", 12) != 0)
    {
        fprintf(stderr, "packtest: meta payload mismatch\n");
        return 1;
    }

    // palette: spot entries.
    uint8_t pal[768];
    if (!pack.ReadEntry(idx[1], pal, sizeof(pal)))
        return 1;
    auto palOk = [&](int i) {
        return pal[i * 3] == uint8_t(i * 7 % 256) &&
               pal[i * 3 + 1] == uint8_t((i * 13 + 1) % 256) &&
               pal[i * 3 + 2] == uint8_t((i * 29 + 5) % 256);
    };
    if (!palOk(0) || !palOk(1) || !palOk(7) || !palOk(200) || !palOk(255))
    {
        fprintf(stderr, "packtest: palette mismatch\n");
        return 1;
    }

    // tiles: dimensions, spot pixels, transparent (index 0) counts.
    uint8_t tile0[260], tile1[260], tileodd[10];
    if (!pack.ReadEntry(idx[2], tile0, sizeof(tile0)) ||
        !pack.ReadEntry(idx[3], tile1, sizeof(tile1)) ||
        !pack.ReadEntry(idx[4], tileodd, sizeof(tileodd)))
        return 1;
    auto px0 = [&](int x, int y) { return tile0[4 + y * 16 + x]; };
    auto px1 = [&](int x, int y) { return tile1[4 + y * 16 + x]; };
    auto pxodd = [&](int x, int y) { return tileodd[4 + y * 3 + x]; };
    if (px0(3, 5) != 8 || px0(15, 15) != 30 || px1(3, 5) != 34 ||
        px1(15, 15) != 120 || pxodd(2, 1) != 21)
    {
        fprintf(stderr, "packtest: tile pixel mismatch\n");
        return 1;
    }
    int zeros16 = 0, zeros1 = 0, zerosOdd = 0;
    for (int i = 0; i < 256; ++i) zeros16 += tile0[4 + i] == 0;
    for (int i = 0; i < 256; ++i) zeros1 += tile1[4 + i] == 0;
    for (int i = 0; i < 6; ++i) zerosOdd += tileodd[4 + i] == 0;

    // map: 300x200 u16 indices.
    static uint8_t map[120004];
    if (!pack.ReadEntry(idx[5], map, sizeof(map)))
        return 1;
    auto midx = [&](int x, int y) {
        return PackFile::ReadU16(map + 4 + 2 * (y * 300 + x));
    };
    int zerosMap = 0;
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 300; ++x)
            zerosMap += midx(x, y) == 0;
    if (midx(0, 0) != 0 || midx(299, 199) != 1 || midx(150, 100) != 2 || zerosMap != 20000)
    {
        fprintf(stderr, "packtest: map mismatch\n");
        return 1;
    }

    // Dump, byte-identical to the C# PackBuilder output.
    FILE* out = fopen(dumpPath, "w");
    if (!out)
    {
        fprintf(stderr, "packtest: cannot write %s\n", dumpPath);
        return 1;
    }
    fprintf(out, "OPAK version 1 entries 7\n");
    fprintf(out, "META name=meta size=20 magic32=0xCAFEBABE u16a=4660 u16b=22136 text=OPAK-fixture\n");
    fprintf(out, "PAL8 name=palette size=768 entry1=%u,%u,%u entry200=%u,%u,%u entry255=%u,%u,%u\n",
            pal[3], pal[4], pal[5],
            pal[600], pal[601], pal[602],
            pal[765], pal[766], pal[767]);
    fprintf(out, "TIL8 name=tile0 size=260 w=16 h=16 zeros=%d px(3,5)=%u px(15,15)=%u\n",
            zeros16, px0(3, 5), px0(15, 15));
    fprintf(out, "TIL8 name=tile1 size=260 w=16 h=16 zeros=%d px(3,5)=%u px(15,15)=%u\n",
            zeros1, px1(3, 5), px1(15, 15));
    fprintf(out, "TIL8 name=tileodd size=10 w=3 h=2 zeros=%d px(2,1)=%u\n",
            zerosOdd, pxodd(2, 1));
    fprintf(out, "MAPX name=map size=120004 w=300 h=200 zeros=%d px(0,0)=%u px(299,199)=%u px(150,100)=%u\n",
            zerosMap, midx(0, 0), midx(299, 199), midx(150, 100));
    fprintf(out, "SCRN name=screen size=38 view=64x48 tile=16x16 grid=4x3 tiles=2\n");
    fclose(out);
    printf("packtest: OK\n");
    StopWaker();
    return 0;
}

// M3 render parity: load the fixture pack, compose the "screen" definition
// into the framebuffer through the indexed renderer, and write the
// framebuffer+palette bytes ('RDR1' header) for cmp against the C# expected.
int RunRenderTestMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    }
    if (!packPath || !outPath)
    {
        fprintf(stderr, "usage: --rendertest --pack FILE --out BIN\n");
        return 2;
    }

    StartWaker();
    char err[128];
    PackFile pack;
    if (!pack.Load(packPath, err, sizeof(err)))
    {
        fprintf(stderr, "rendertest: %s\n", err);
        StopWaker();
        return 1;
    }

    FrameBuffer fb;
    if (!fb.Init(64, 48))
    {
        fprintf(stderr, "rendertest: framebuffer failed\n");
        StopWaker();
        return 1;
    }
    if (!LoadPaletteFromPack(pack, fb, err, sizeof(err)))
    {
        fprintf(stderr, "rendertest: %s\n", err);
        StopWaker();
        return 1;
    }

    // The two referenced 16x16 tiles, decoded through the tile loader.
    uint8_t tiles[2][16 * 16];
    uint8_t* tilePtrs[2] = { tiles[0], tiles[1] };
    int tw = 0, th = 0;
    if (!LoadTileFromPack(pack, "tile0", tiles[0], tw, th, err, sizeof(err)) ||
        tw != 16 || th != 16 ||
        !LoadTileFromPack(pack, "tile1", tiles[1], tw, th, err, sizeof(err)) ||
        tw != 16 || th != 16)
    {
        fprintf(stderr, "rendertest: %s\n", err);
        StopWaker();
        return 1;
    }

    if (!RenderScreenFromPack(pack, fb, tilePtrs, err, sizeof(err)))
    {
        fprintf(stderr, "rendertest: %s\n", err);
        StopWaker();
        return 1;
    }

    // Dump: 'RDR1' + u16 viewW + u16 viewH + palette (256*3 RGB) + pixels.
    FILE* out = fopen(outPath, "wb");
    if (!out)
    {
        fprintf(stderr, "rendertest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    fputc('R', out); fputc('D', out); fputc('R', out); fputc('1', out);
    fputc((fb.width >> 8) & 0xFF, out); fputc(fb.width & 0xFF, out);
    fputc((fb.height >> 8) & 0xFF, out); fputc(fb.height & 0xFF, out);
    for (int i = 0; i < kFramePaletteSize; ++i)
    {
        fputc((fb.palette[i] >> 16) & 0xFF, out);
        fputc((fb.palette[i] >> 8) & 0xFF, out);
        fputc(fb.palette[i] & 0xFF, out);
    }
    fwrite(fb.pixels, 1, size_t(fb.width) * fb.height, out);
    fclose(out);

    printf("rendertest: OK\n");
    StopWaker();
    return 0;
}

// M4 math parity: write the integer WAngle/WVec/ISqrt text for diffing with C#.
int RunMathTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --mathtest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "mathtest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteMathFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "mathtest: OK\n" : "mathtest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

// M4 A* parity: write the PathSearch trace text for diffing with C#.
int RunPathTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --pathtest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "pathtest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WritePathFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "pathtest: OK\n" : "pathtest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

// M4 dense-graph parity: write the GridPathGraph trace text for diffing with C#.
int RunDenseTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --densetest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "densetest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteDenseFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "densetest: OK\n" : "densetest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

// M4 movement parity: write the per-tick MoveStepper trace text for diffing with C#.
int RunMoveTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --movetest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "movetest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteMoveFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "movetest: OK\n" : "movetest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

// M4 blocking parity: write the CanMoveFreelyInto table text for diffing with C#.
int RunBlockTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --blocktest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "blocktest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteBlockFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "blocktest: OK\n" : "blocktest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

// M4 occupancy parity: write the cache + IsBlockedBy table text for diffing with C#.
int RunOccTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --occtest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "occtest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteOccFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "occtest: OK\n" : "occtest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

// M4 Move activity parity: write the per-tick chain trace text for diffing with C#.
int RunActTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --acttest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "acttest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteActFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "acttest: OK\n" : "acttest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

// M3 slice 2 parity: scrolling tile map + clipped player-colour sprites + glyph text, 40 scenes.
// Inputs are regenerated from the shared LCG (same order as native/tests/sprite/csharp); the
// palette comes from the C#-written palette.bin. Output: the concatenated 96x64 frames.
int RunSpriteTestMode(int argc, char** argv)
{
    const char* palPath = NULL;
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--palette") == 0 && i + 1 < argc)
            palPath = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    }
    if (!palPath || !outPath)
    {
        fprintf(stderr, "usage: --spritetest --palette FILE --out BIN\n");
        return 2;
    }

    StartWaker();
    uint8_t pal[768];
    FILE* pf = fopen(palPath, "rb");
    if (!pf || fread(pal, 1, sizeof(pal), pf) != sizeof(pal))
    {
        fprintf(stderr, "spritetest: cannot read palette %s\n", palPath);
        if (pf)
            fclose(pf);
        StopWaker();
        return 1;
    }
    fclose(pf);

    const int W = 96, H = 64, TW = 16, TH = 16, Cols = 12, Rows = 8;
    FrameBuffer fb;
    if (!fb.Init(W, H))
    {
        StopWaker();
        return 1;
    }
    for (int i = 0; i < 256; ++i)
        fb.SetPaletteColor(i, (uint32_t(pal[3 * i]) << 16) | (uint32_t(pal[3 * i + 1]) << 8) | pal[3 * i + 2]);

    uint32_t lcg = 1234;
    #define NEXT() (lcg = (lcg * 1103515245u + 12345u) & 0x7FFFFFFFu, lcg >> 8)
    static uint8_t tiles[6][TW * TH];
    const uint8_t* tilePtrs[6];
    for (int t = 0; t < 6; ++t)
    {
        tilePtrs[t] = tiles[t];
        for (int i = 0; i < TW * TH; ++i)
            tiles[t][i] = uint8_t(1 + NEXT() % 15);
        tiles[t][5] = 0;
    }
    uint16_t map[Cols * Rows];
    for (int i = 0; i < Cols * Rows; ++i)
        map[i] = uint16_t(NEXT() % 6);

    static uint8_t sprites[3][16 * 16];
    const int spriteW[3] = { 12, 9, 16 };
    const int spriteH[3] = { 14, 9, 16 };
    for (int s = 0; s < 3; ++s)
        for (int i = 0; i < spriteW[s] * spriteH[s]; ++i)
        {
            const uint32_t r = NEXT() % 8;
            sprites[s][i] = r < 2 ? 0 : (r < 6 ? uint8_t(16 + NEXT() % 16) : uint8_t(1 + NEXT() % 15));
        }

    static uint8_t font[96 * 8];
    for (int i = 0; i < 96 * 8; ++i)
        font[i] = uint8_t(NEXT() & 0xFF);

    FILE* of = fopen(outPath, "wb");
    if (!of)
    {
        fprintf(stderr, "spritetest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    for (int sc = 0; sc < 40; ++sc)
    {
        fb.Clear(1);
        const int sx = int(NEXT() % 300) - 60;
        const int sy = int(NEXT() % 200) - 40;
        DrawTileMap(fb, tilePtrs, TW, TH, map, Cols, Rows, sx, sy);
        for (int k = 0; k < 5; ++k)
        {
            const int id = int(NEXT() % 3);
            const int px = int(NEXT() % 140) - 30;
            const int py = int(NEXT() % 100) - 25;
            const int player = int(NEXT() % 9);
            uint8_t lut[256];
            BuildPlayerLut(player, lut);
            BlitSprite(fb, sprites[id], spriteW[id], spriteH[id], px, py, lut);
        }
        const int len = 3 + int(NEXT() % 7);
        const int tx = int(NEXT() % 120) - 20;
        const int ty = int(NEXT() % 80) - 10;
        const uint8_t colour = uint8_t(200 + NEXT() % 56);
        uint8_t text[16];
        for (int c = 0; c < len; ++c)
            text[c] = uint8_t(32 + NEXT() % 96);
        DrawText(fb, font, text, len, tx, ty, colour);
        fwrite(fb.pixels, 1, size_t(W) * H, of);
    }
    #undef NEXT
    const bool closed = fclose(of) == 0;
    fb.Shutdown();
    printf(closed ? "spritetest: OK\n" : "spritetest: FAILED\n");
    StopWaker();
    return closed ? 0 : 1;
}

// M3 real-content render: load a PackBuilder `d2kmap` pack (real Dune 2000 terrain) and draw two
// 640x480 views (scroll 0,0 and centred) through DrawTileMap; writes the raw frames for cmp.
int RunD2kRenderMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    }
    if (!packPath || !outPath)
    {
        fprintf(stderr, "usage: --d2krender --pack FILE --out BIN\n");
        return 2;
    }

    StartWaker();
    char err[128];
    PackFile pack;
    if (!pack.Load(packPath, err, sizeof(err), 8192))
    {
        fprintf(stderr, "d2krender: %s\n", err);
        StopWaker();
        return 1;
    }

    FrameBuffer fb;
    TerrainMap tm;
    if (!fb.Init(640, 480) || !LoadPaletteFromPack(pack, fb, err, sizeof(err)) || !tm.Load(pack, err, sizeof(err)))
    {
        fprintf(stderr, "d2krender: %s\n", err);
        StopWaker();
        return 1;
    }

    FILE* of = fopen(outPath, "wb");
    if (!of)
    {
        fprintf(stderr, "d2krender: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    const int worldW = tm.cols * tm.tileW;
    const int worldH = tm.rows * tm.tileH;
    const int scrolls[2][2] = { { 0, 0 },
                                { worldW > 640 ? (worldW - 640) / 2 : 0, worldH > 480 ? (worldH - 480) / 2 : 0 } };
    for (int v = 0; v < 2; ++v)
    {
        fb.Clear(0);
        DrawTileMap(fb, tm.tilePtrs, tm.tileW, tm.tileH, tm.cells, tm.cols, tm.rows, scrolls[v][0], scrolls[v][1]);
        fwrite(fb.pixels, 1, size_t(640) * 480, of);
    }
    const bool closed = fclose(of) == 0;
    fb.Shutdown();
    printf(closed ? "d2krender: OK (%d x %d cells, %d tiles)\n" : "d2krender: FAILED\n", tm.cols, tm.rows, tm.tileCount);
    StopWaker();
    return closed ? 0 : 1;
}

// M3 real sprites: load a PackBuilder `d2ksprites` pack (real Dune 2000 unit + building frames)
// and draw its layout on a background of index 2; writes the raw 640x480 frame for cmp.
int RunD2kSpritesMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    }
    if (!packPath || !outPath)
    {
        fprintf(stderr, "usage: --d2ksprites --pack FILE --out BIN\n");
        return 2;
    }

    StartWaker();
    char err[128];
    PackFile pack;
    FrameBuffer fb;
    SpriteSet set;
    if (!pack.Load(packPath, err, sizeof(err), 8192) || !fb.Init(640, 480) ||
        !LoadPaletteFromPack(pack, fb, err, sizeof(err)) || !set.Load(pack, err, sizeof(err)))
    {
        fprintf(stderr, "d2ksprites: %s\n", err);
        StopWaker();
        return 1;
    }

    fb.Clear(2);
    for (int i = 0; i < set.placeCount; ++i)
    {
        const SpriteFrame& f = set.frames[set.placeSprite[i]];
        BlitSprite(fb, f.pixels, f.w, f.h, set.placeX[i], set.placeY[i], NULL);
    }

    FILE* of = fopen(outPath, "wb");
    if (!of)
    {
        fprintf(stderr, "d2ksprites: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    fwrite(fb.pixels, 1, size_t(640) * 480, of);
    const bool closed = fclose(of) == 0;
    fb.Shutdown();
    printf(closed ? "d2ksprites: OK (%d frames, %d placements)\n" : "d2ksprites: FAILED\n", set.frameCount, set.placeCount);
    StopWaker();
    return closed ? 0 : 1;
}

// M5 real-content scene: reduced palette + per-player banks. Loads a PackBuilder `d2kmap banks`
// pack (terrain map + remapped tiles + SPR8 sprites + SLA2 layout) through LiveScene and writes
// the static view (frame 50 = scroll 100,50) for comparison with the C# expected frame.
// Order-file controllers (native/tests/world/controllers): --simworld --interactive --pack P --trace OUT [--lua] [--orders F].
// One sim pass; commands on stdin, each answered by "ok" (flushed):
//   "order <order-file line>"            adds an order (same format as an order file, its tick not yet reached)
//   "run N"                              runs until N ticks are done; the trace of tick N-1 is written to OUT
//   "canplace <player> <type> <x> <y>"   prints 1 / 0 (CanPlaceBuilding: terrain, footprint, base distance)
//   "quit"
static int RunSimWorldInteractive(SimWorld& world, OrderFile& orders, const char* tracePath)
{
    char line[256];
    long cur = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    while (fgets(line, sizeof(line), stdin))
    {
        if (strncmp(line, "order ", 6) == 0)
            orders.AddLine(line + 6, world);
        else if (strncmp(line, "run ", 4) == 0)
        {
            const long n = atol(line + 4);
            for (; cur < n; ++cur)
            {
                orders.Apply(world, cur);
                world.Tick();
                if (cur == n - 1)
                {
                    FILE* tf = fopen(tracePath, "w");
                    if (!tf)
                        return 1;
                    world.WriteTrace(tf, int(cur));
                    fclose(tf);
                }
            }
        }
        else if (strncmp(line, "canplace ", 9) == 0)
        {
            char player[48], type[48];
            int x = 0, y = 0;
            if (sscanf(line + 9, "%47s %47s %d %d", player, type, &x, &y) == 4)
                printf("%d\n", world.CanPlaceBuilding(world.PlayerIndex(player), type, CPos::Make(x, y, 0)) ? 1 : 0);
        }
        else if (strncmp(line, "quit", 4) == 0)
            break;
        printf("ok\n");
        fflush(stdout);
        fflush(stderr);
    }
    return 0;
}

// World parity (plan P4): --simworld --pack MISSION.pack --orders FILE --ticks N --trace OUT.
// Same order file and trace format as native/tests/world/csharp (OpenRA.WorldHarness).
int RunSimWorldMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* ordersPath = NULL;
    const char* tracePath = NULL;
    long ticks = 0, traceFrom = 0;
    bool lua = false, interactive = false, timing = false, botlog = false;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--timing") == 0)
            timing = true; // per-1000-tick Tick() time (and free memory on the 68k build) into the log
        else if (strcmp(argv[i], "--lua") == 0)
            lua = true; // plan P7: the mission script (default off: the P4..P6 parity runs are nolua)
        else if (strcmp(argv[i], "--interactive") == 0)
            interactive = true; // order-file controllers: commands on stdin (RunSimWorldInteractive)
        else if (strcmp(argv[i], "--botlog") == 0)
            botlog = true; // the bots' per-module-tick lines into SIMWORLD_LOG (ai-economy; WORLDHARNESS_BOTLOG's twin)
    }
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--orders") == 0)
            ordersPath = argv[++i];
        else if (strcmp(argv[i], "--trace") == 0)
            tracePath = argv[++i];
        else if (strcmp(argv[i], "--ticks") == 0)
            ticks = atol(argv[++i]);
        else if (strcmp(argv[i], "--trace-from") == 0)
            traceFrom = atol(argv[++i]); // order-file generators: only the last ticks are read
    }
    if (interactive && packPath && tracePath)
        ticks = 1, ordersPath = ordersPath ? ordersPath : "/dev/null";
    if (!packPath || !ordersPath || !tracePath || ticks <= 0)
    {
        fprintf(stderr, "usage: --simworld --pack MISSION.pack --orders FILE --ticks N --trace OUT [--trace-from T] [--lua]\n");
        return 2;
    }
    unsigned long freeAtStart = 0;
#if defined(OPENRA_M68K_BUILD)
    freeAtStart = M68kAvailMem(); // exec free memory before the pack and the world are loaded
#endif
    StartWaker();
    if (getenv("SIMWORLD_LOG"))
        LogInit(getenv("SIMWORLD_LOG"), NULL); // debug aid: the SimAbort reasons (LogLine)
    PackFile pack;
    char err[160] = "cannot read the order file";
    static SimWorld world;
    // "skirmish ..." lines: a skirmish pack (PackBuilder d2kskirmish), its per-player-count entries ("@P") and the lobby's setup
    SkirmishSetup skirmish;
    const bool isSkirmish = OrderFile::ReadSkirmish(ordersPath, &skirmish);
    if (isSkirmish)
    {
        char suffix[16];
        snprintf(suffix, sizeof(suffix), "@%d", int(skirmish.slots.size() & 31));
        pack.SetEntrySuffix(suffix);
    }
    if (!pack.Load(packPath, err, sizeof(err), 8192) || !world.Load(pack, err, sizeof(err)) ||
        (isSkirmish && !world.SkirmishStart(pack, skirmish, err, sizeof(err))) ||
        !OrderFile::ReadLobbyOptions(ordersPath, world) || ((lua || isSkirmish) && !world.StartScript(pack, err, sizeof(err))))
    {
        fprintf(stderr, "simworld: %s\n", err);
        StopWaker();
        return 1;
    }
    OrderFile orders;
    if (!orders.Load(ordersPath, world))
        fprintf(stderr, "simworld: cannot read %s\n", ordersPath);
    world.SetBotLog(botlog);
    if (interactive)
    {
        const int rc = RunSimWorldInteractive(world, orders, tracePath);
        StopWaker();
        return rc;
    }
    FILE* tf = fopen(tracePath, "w");
    if (!tf)
    {
        fprintf(stderr, "simworld: cannot write %s\n", tracePath);
        StopWaker();
        return 1;
    }
    setvbuf(tf, NULL, _IOFBF, 64 * 1024);
    Platform* timer = timing ? CreatePlatform() : NULL; // clock only; no screen is opened
    uint64_t bucketUs = 0, totalUs = 0;
    unsigned long minFree = ~0ul, loadedFree = 0;
#if defined(OPENRA_M68K_BUILD)
    loadedFree = M68kAvailMem();
#endif
    if (timing)
    {
        g_platformForLog = timer;
        LogInit(timer->LogFilePath(), LogClock);
        LogLine("build %s", OPENRA_BUILD_STAMP);
        LogLine("timing: exec free at start %lu, after load %lu", freeAtStart, loadedFree);
        if (loadedFree < minFree)
            minFree = loadedFree;
    }
    for (long t = 0; t < ticks; ++t)
    {
        const uint64_t t0 = timing ? timer->NowUs() : 0;
        orders.Apply(world, t);
        world.Tick();
        if (timing)
        {
            const uint64_t dt = timer->NowUs() - t0;
            bucketUs += dt;
            totalUs += dt;
            if ((t + 1) % 1000 == 0)
            {
                unsigned long avail = 0;
#if defined(OPENRA_M68K_BUILD)
                avail = M68kAvailMem(); // free exec memory (bytes) with the sim live
                if (avail < minFree)
                    minFree = avail;
#endif
                LogLine("timing: ticks %ld-%ld: %lu ms in Orders+Tick (%lu us/tick), exec free %lu",
                        t - 999, t, (unsigned long)(bucketUs / 1000), (unsigned long)(bucketUs / 1000), avail);
                bucketUs = 0;
            }
        }
        if (t >= traceFrom)
            world.WriteTrace(tf, int(t));
    }
    if (timing)
    {
        LogLine("timing: total %lu ms for %ld ticks (Orders+Tick only, trace writing excluded); min exec free %lu, "
                "peak use since start %lu bytes",
                (unsigned long)(totalUs / 1000), ticks, minFree, freeAtStart > minFree ? freeAtStart - minFree : 0ul);
        LogFlushAtExit();
        g_platformForLog = NULL;
        timer->Shutdown();
        delete timer;
    }
    const bool ok = fclose(tf) == 0;
    printf("simworld: %ld ticks, %u actors\n", ticks, (unsigned)world.Actors().size());
    if (world.Script() && world.Script()->FatalError())
        fprintf(stderr, "simworld: Lua: %s\n", world.Script()->Error().c_str());
    if (getenv("SIMWORLD_LOG"))
        LogFlushAtExit();
    StopWaker();
    return ok ? 0 : 1;
}

// Path finder parity: --hpftest --pack MISSION.pack --queries tests/hpf/hpf-expected.txt --out OUT.
int RunHpfTestMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* queriesPath = NULL;
    const char* outPath = NULL;
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--queries") == 0)
            queriesPath = argv[++i];
        else if (strcmp(argv[i], "--out") == 0)
            outPath = argv[++i];
    }
    if (!packPath || !queriesPath || !outPath)
    {
        fprintf(stderr, "usage: --hpftest --pack MISSION.pack --queries FILE --out FILE\n");
        return 2;
    }
    PackFile pack;
    char err[160];
    static SimWorld world;
    if (!pack.Load(packPath, err, sizeof(err), 8192) || !world.Load(pack, err, sizeof(err)))
    {
        fprintf(stderr, "hpftest: %s\n", err);
        return 1;
    }
    FILE* q = fopen(queriesPath, "r");
    FILE* o = fopen(outPath, "w");
    if (!q || !o)
    {
        fprintf(stderr, "hpftest: cannot open %s or %s\n", queriesPath, outPath);
        if (q)
            fclose(q);
        if (o)
            fclose(o);
        return 1;
    }
    setvbuf(o, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteHpfFixture(world, q, o);
    fclose(q);
    const bool closed = fclose(o) == 0;
    printf(ok && closed ? "hpftest: OK\n" : "hpftest: FAILED\n");
    return ok && closed ? 0 : 1;
}

int RunD2kSceneMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    }
    if (!packPath || !outPath)
    {
        fprintf(stderr, "usage: --d2kscene --pack FILE --out BIN\n");
        return 2;
    }

    StartWaker();
    char err[128];
    FrameBuffer fb;
    static LiveScene scene;
    if (!fb.Init(LiveScene::kViewW, LiveScene::kViewH) || !scene.Load(packPath, fb, err, sizeof(err)))
    {
        fprintf(stderr, "d2kscene: %s\n", err);
        StopWaker();
        return 1;
    }

    scene.DrawFrame(fb, LiveScene::kStaticViewFrame);

    FILE* of = fopen(outPath, "wb");
    if (!of)
    {
        fprintf(stderr, "d2kscene: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    fwrite(fb.pixels, 1, size_t(LiveScene::kViewW) * LiveScene::kViewH, of);
    const bool closed = fclose(of) == 0;
    fb.Shutdown();
    printf(closed ? "d2kscene: OK (%d placements)\n" : "d2kscene: FAILED\n", scene.PlacementCount());
    StopWaker();
    return closed ? 0 : 1;
}

// M3 live-scene check (headless): renders four frames of the scrolling scene through the same
// code the window loop uses -- frame 0 (top-left corner), frame 50 (== `--d2kscene`), one from
// the middle of the cycle and the last frame before the cycle repeats -- and writes them
// consecutively (4 x 640x480 bytes).
int RunSceneLiveMode(int argc, char** argv)
{
    const char* packPath = NULL;
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
            packPath = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    }
    if (!packPath || !outPath)
    {
        fprintf(stderr, "usage: --scenelive --pack FILE --out BIN\n");
        return 2;
    }

    StartWaker();
    char err[128];
    FrameBuffer fb;
    static LiveScene scene;
    if (!fb.Init(LiveScene::kViewW, LiveScene::kViewH) || !scene.Load(packPath, fb, err, sizeof(err)))
    {
        fprintf(stderr, "scenelive: %s\n", err);
        StopWaker();
        return 1;
    }

    FILE* of = fopen(outPath, "wb");
    if (!of)
    {
        fprintf(stderr, "scenelive: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    const uint32_t cycle = scene.CycleFrames();
    const uint32_t frames[4] = { 0, LiveScene::kStaticViewFrame, cycle / 2, cycle - 1 };
    for (int i = 0; i < 4; ++i)
    {
        scene.DrawFrame(fb, frames[i]);
        fwrite(fb.pixels, 1, size_t(LiveScene::kViewW) * LiveScene::kViewH, of);
    }
    const bool closed = fclose(of) == 0;
    fb.Shutdown();
    printf(closed ? "scenelive: OK (cycle %lu frames, %d tiles, %d sprites)\n" : "scenelive: FAILED\n",
           (unsigned long)cycle, scene.TileCount(), scene.SpriteCount());
    StopWaker();
    return closed ? 0 : 1;
}


// M4 blocked-path parity: write the PopPath wait/repath/unblock trace for diffing with C#.
int RunBlockedMoveTestMode(int argc, char** argv)
{
    const char* outPath = NULL;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
            outPath = argv[++i];
    if (!outPath)
    {
        fprintf(stderr, "usage: --blockmovetest --out FILE\n");
        return 2;
    }

    StartWaker();
    FILE* f = fopen(outPath, "w");
    if (!f)
    {
        fprintf(stderr, "blockmovetest: cannot write %s\n", outPath);
        StopWaker();
        return 1;
    }
    setvbuf(f, NULL, _IOFBF, 64 * 1024);
    const bool ok = WriteBlockedFixture(f);
    const bool closed = fclose(f) == 0;
    printf(ok && closed ? "blockmovetest: OK\n" : "blockmovetest: FAILED\n");
    StopWaker();
    return ok && closed ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
#ifdef OPENRA_WOSDBG
    wosdbg_init(WOSDBG_MODE_AUTO);
#endif
    // Board bring-up bisect: --smoke <stage-limit>, --dos-test.
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--smoke") == 0)
            return RunSmokeMode(i + 1 < argc ? atoi(argv[i + 1]) : 99);
        if (strcmp(argv[i], "--dos-test") == 0)
            return RunDosTestMode();
        if (strcmp(argv[i], "--sim") == 0)
            return RunSimMode(argc, argv);
        if (strcmp(argv[i], "--packtest") == 0)
            return RunPackTestMode(argc, argv);
        if (strcmp(argv[i], "--blockmovetest") == 0)
            return RunBlockedMoveTestMode(argc, argv);
        if (strcmp(argv[i], "--scenelive") == 0)
            return RunSceneLiveMode(argc, argv);
        if (strcmp(argv[i], "--d2kscene") == 0)
            return RunD2kSceneMode(argc, argv);
        if (strcmp(argv[i], "--d2ksprites") == 0)
            return RunD2kSpritesMode(argc, argv);
        if (strcmp(argv[i], "--d2krender") == 0)
            return RunD2kRenderMode(argc, argv);
        if (strcmp(argv[i], "--luatest") == 0)
        {
            // Floating point and string formatting as a mission script sees them.
            char out[256];
            const bool ok = RunLuaChunk("local t = {} for i = 1, 10 do t[#t + 1] = i * 0.1 end "
                                        "return string.format('%.17g %d %s', t[3] * 3 + 1 / 3, #t, "
                                        "tostring(math.floor(2^31 + 0.5)))", out, sizeof(out));
            printf("luatest: %s\n", out);
            return ok ? 0 : 1;
        }
#if !defined(OPENRA_SDL_BUILD) && !defined(OPENRA_M68K_BUILD)
        if (strcmp(argv[i], "--ahimodes") == 0)
            return AmigaAhi_ListModes() ? 0 : 1;
#endif
        if (strcmp(argv[i], "--simworld") == 0)
            return RunSimWorldMode(argc, argv);
        if (strcmp(argv[i], "--writetest") == 0 && i + 1 < argc)
        {
            // Board check: 2 million known lines (120 MB) through stdio as --simworld writes its trace.
            FILE* f = fopen(argv[i + 1], "w");
            if (!f)
                return 1;
            setvbuf(f, NULL, _IOFBF, 64 * 1024);
            const bool waker = i + 2 < argc && strcmp(argv[i + 2], "waker") == 0; // as --simworld runs
            if (waker)
                StartWaker();
            for (long n = 0; n < 2000000; n++)
                fprintf(f, "W %08ld 0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLM\n", n);
            const bool ok = fclose(f) == 0;
            if (waker)
                StopWaker();
            return ok ? 0 : 1;
        }
        if (strcmp(argv[i], "--hpftest") == 0)
            return RunHpfTestMode(argc, argv);
        if (strcmp(argv[i], "--spritetest") == 0)
            return RunSpriteTestMode(argc, argv);
        if (strcmp(argv[i], "--acttest") == 0)
            return RunActTestMode(argc, argv);
        if (strcmp(argv[i], "--occtest") == 0)
            return RunOccTestMode(argc, argv);
        if (strcmp(argv[i], "--blocktest") == 0)
            return RunBlockTestMode(argc, argv);
        if (strcmp(argv[i], "--movetest") == 0)
            return RunMoveTestMode(argc, argv);
        if (strcmp(argv[i], "--densetest") == 0)
            return RunDenseTestMode(argc, argv);
        if (strcmp(argv[i], "--pathtest") == 0)
            return RunPathTestMode(argc, argv);
        if (strcmp(argv[i], "--mathtest") == 0)
            return RunMathTestMode(argc, argv);
        if (strcmp(argv[i], "--rendertest") == 0)
            return RunRenderTestMode(argc, argv);
    }

    const long tickLimit = ParseTicksArg(argc, argv);
    const char* scenePackPath = ParsePackArg(argc, argv);
    const char* dataDir = ParseDataArg(argc, argv);

    Platform* platform = CreatePlatform();
    if (platform == NULL)
        return 1;
    g_platformForLog = platform;
    g_abortPlatform = platform;
    SetSimAbortHandler(ShutdownPlatformForAbort);

    // Log first, stamp first (manual §Testing: build stamp in log line 1). The platform
    // names the log file: beside the program on WarpOS (PROGDIR:), whatever the shell's cwd is.
    LogInit(platform->LogFilePath(), LogClock);
    LogLine("build %s", OPENRA_BUILD_STAMP);
    LogLine("backend %s", platform->BackendName());

    // M0 test picture: 640x480 (the M5 default plan resolution, already the
    // one to sanity-check RTG modes against). Resizes are not an M0 concern.
    const int kWidth = 640;
    const int kHeight = 480;

    FrameBuffer fb;
    if (!fb.Init(kWidth, kHeight))
    {
        LogLine("fatal: frame buffer %dx%d failed", kWidth, kHeight);
        LogFlushAtExit();
        delete platform;
        return 1;
    }

    // The game: menus and missions from --data DIR. Settings beside the log (PROGDIR: on WarpOS).
    // --fast [N] (replays on the board): N sim ticks back to back per drawn frame, no frame pacing, no audio;
    // --ticks then counts sim ticks. Same sim code path as the paced game, only faster than real time.
    uint32_t fastTicks = 0;
    for (int i = 1; i < argc; ++i)
        if (strcmp(argv[i], "--fast") == 0)
            fastTicks = i + 1 < argc && atoi(argv[i + 1]) > 0 ? uint32_t(atoi(argv[i + 1])) : 25;
    static Game game;
    bool gameOn = false;
    if (dataDir != NULL)
    {
        char err[160], ini[160];
        snprintf(ini, sizeof(ini), "%s", platform->LogFilePath());
        char* dot = strrchr(ini, '.');
        if (dot)
            snprintf(dot, sizeof(ini) - size_t(dot - ini), ".ini");
        if (!game.Init(dataDir, ini, fb, err, sizeof(err)))
        {
            LogLine("fatal: game data %s: %s", dataDir, err);
            LogFlushAtExit();
            fb.Shutdown();
            delete platform;
            return 1;
        }
        gameOn = true;
        for (int i = 1; i + 1 < argc; ++i)
            if (strcmp(argv[i], "--replay") == 0)
                game.SetReplay(argv[i + 1]);
        uint32_t rate = 22050;
        const GameSettings& gs = game.Settings();
        // --fast: no audio device (speech is still logged); the sim is not paced by the clock
        game.SetAudio(!fastTicks && gs.sound && platform->OpenAudio(&rate, gs.ahiMode, &Sounds::Render) ? rate : 0);
        for (int i = 1; i + 1 < argc; ++i)
            if (strcmp(argv[i], "--mission") == 0)
                game.StartMissionByDir(argv[i + 1], fb);
        for (int i = 1; i + 1 < argc; ++i)
            if (strcmp(argv[i], "--skirmish") == 0)
                game.StartSkirmishByFile(argv[i + 1], fb);
        for (int i = 1; i + 1 < argc; ++i) // --load NAME: a save of the saves directory (or a path), test aid
            if (strcmp(argv[i], "--load") == 0)
                game.LoadSaveByName(argv[i + 1], fb);
    }

    // M3 live scene (optional): real terrain + sprites scrolled by the window loop.
    static LiveScene liveScene;
    if (scenePackPath != NULL)
    {
        char err[128];
        if (!liveScene.Load(scenePackPath, fb, err, sizeof(err)))
        {
            LogLine("fatal: scene pack %s: %s", scenePackPath, err);
            LogFlushAtExit();
            fb.Shutdown();
            delete platform;
            return 1;
        }
        LogLine("scene: %d x %d px world, %d tiles, %d sprites (%d placements), full sweep %lu frames",
                liveScene.WorldW(), liveScene.WorldH(), liveScene.TileCount(), liveScene.SpriteCount(),
                liveScene.PlacementCount(), (unsigned long)liveScene.CycleFrames());
    }

    StartWosFrameProbe();
    MarkWosFrameProbe("InitScreen enter");
    if (!platform->InitScreen(kWidth, kHeight, "OpenRA native"))
    {
        MarkWosFrameProbe("InitScreen failed");
        StopWosFrameProbe();
        LogLine("fatal: could not open screen; use --sim for headless parity");
        LogFlushAtExit();
        fb.Shutdown();
        delete platform;
        return 1;
    }
    MarkWosFrameProbe("InitScreen return");
    LogLine("loop: render %u Hz, sim %u ticks/s (40 ms), limit %s",
            (unsigned)kFrameRateHz, (unsigned)(1000000u / kSimTickPeriodUs),
            tickLimit > 0 ? "set" : "none (quit to exit)");

    // Plan §3: one loop, sim ticks due since last frame (max 2 catch-up),
    // then one render. Sim time is ticks, never wall-clock: a slow display
    // must not change game speed.
    uint64_t nextFrameUs = platform->NowUs();
    uint64_t nextSimUs = nextFrameUs;
    const uint64_t startUs = nextFrameUs;
    uint32_t frame = 0;
    uint32_t simTicks = 0;
    uint32_t lateFrames = 0;
    uint32_t lateSimTicks = 0;
    uint64_t inputUs = 0, workUs = 0, presentUs = 0, waitTotalUs = 0, slowestUs = 0;
    uint32_t lastLate = 0, lastSimLate = 0;

    InputState in;
    in.Reset();
    ScriptedInput script;
    long shotFrame = -1;
    const char* shotPath = NULL;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--input") == 0 && i + 1 < argc && !script.OpenScript(argv[i + 1]))
            LogLine("warning: no scripted input in %s", argv[i + 1]);
        if (strcmp(argv[i], "--shot") == 0 && i + 2 < argc)
        {
            shotFrame = atol(argv[i + 1]);
            shotPath = argv[i + 2];
        }
    }
    // A pack with cursors (or --keys) gives the player the camera, from the static start view;
    // otherwise the scene sweeps by itself.
    bool keyCamera = false;
    for (int i = 1; i < argc; ++i)
        keyCamera |= strcmp(argv[i], "--keys") == 0;
    Camera camera;
    camera.x = 100;
    camera.y = 50;
    const ScrollSettings scroll;
    for (;;)
    {
        SetWosProbeFrame(frame);
        if (tickLimit > 0 && (fastTicks ? simTicks : frame) >= (uint32_t)tickLimit)
        {
            LogLine("auto: tick limit %ld reached", tickLimit);
            break;
        }
        MarkWosFrameProbe("frame clock enter");
        const uint64_t frameStart = platform->NowUs();
        platform->PollEvents(in);
        platform->PumpAudio();
        script.Apply(frame, in);
        // Outside the game, Escape still ends the test and sweep runs.
        if (in.quit || (!gameOn && in.keyPressed[KEY_ESCAPE]))
        {
            LogLine("quit requested by input");
            break;
        }

        // --- sim: run ticks due since the last frame, never more than 2 ---
        const uint64_t now = platform->NowUs();
        inputUs += now - frameStart;
        const uint64_t simPeriodUs = gameOn ? game.SimPeriodUs() : kSimTickPeriodUs; // skirmish: the lobby's game speed
        int run = 0;
        if (fastTicks)
            nextSimUs = now; // every iteration is due
        while (fastTicks ? run < int(fastTicks) && (tickLimit <= 0 || simTicks < (uint32_t)tickLimit)
                         : now >= nextSimUs && run < 2)
        {
            if (gameOn)
                game.SimTick();
            else
                SimTick();  // the M1 RNG placeholder of the test modes
            ++simTicks;
            ++run;
            nextSimUs += simPeriodUs;
        }
        if (!fastTicks && now >= nextSimUs + simPeriodUs)
        {
            // More than a whole tick behind (a long stall): resync and count
            // the drop, never spiral into catch-up (plan §3).
            ++lateSimTicks;
            nextSimUs = now;
        }

        // --- render one frame ---
        MarkWosFrameProbe("Draw enter");
        if (gameOn)
        {
            if (!game.Frame(in, fb, frame))
            {
                LogLine("quit chosen in the menu");
                break;
            }
            in.ClearPresses();
        }
        else if (liveScene.Loaded() && (keyCamera || liveScene.Cursors().Loaded()))
        {
            // Interactive: mouse and keys move the view; the pointer is drawn last.
            camera.Update(in, liveScene.WorldW(), liveScene.WorldH(), LiveScene::kViewW, LiveScene::kViewH,
                          scroll);
            liveScene.DrawAt(fb, camera.x, camera.y);
            if (in.mouseSeen)
                liveScene.Cursors().Draw(fb, camera.cursor, frame / 2, in.mouseX, in.mouseY);
            in.ClearPresses();
        }
        else if (liveScene.Loaded())
            liveScene.DrawFrame(fb, frame);
        else
            fb.DrawTestPattern(frame);
        if (shotPath && long(frame) == shotFrame && !WriteShot(shotPath, fb))
            LogLine("warning: could not write %s", shotPath);
        const uint64_t copyStart = platform->NowUs();
        platform->Present(fb);
        const uint64_t copyEnd = platform->NowUs();
        workUs += copyStart - now;
        presentUs += copyEnd - copyStart;
        if (copyEnd - frameStart > slowestUs)
            slowestUs = copyEnd - frameStart;
        frame++;

        MarkWosFrameProbe("LogFlushIfDue enter");
        LogFlushIfDue(copyEnd);
        MarkWosFrameProbe("LogFlushIfDue return");

        // Frame pacing (manual §Timing): spin for short waits, resync when a
        // full frame late.
        const uint64_t waitStart = platform->NowUs();
        const int64_t waitUs = fastTicks ? 0 : (int64_t)nextFrameUs - (int64_t)waitStart;
        if (waitUs > 0)
        {
            MarkWosFrameProbe("SleepUs enter");
            platform->SleepUs((uint32_t)waitUs);
            MarkWosFrameProbe("SleepUs return");
        }
        else if (!fastTicks && waitUs < -(int64_t)kFramePeriodUs)
        {
            ++lateFrames;
            nextFrameUs = waitStart;
        }
        nextFrameUs += kFramePeriodUs;
        waitTotalUs += platform->NowUs() - waitStart;
        if (frame % 250 == 0)
        {
            LogLine("stats: frame %u avg us input=%lu work=%lu present=%lu wait=%lu "
                    "slowest active=%lu late frames=%u late sim=%u sim ticks=%u",
                    frame, (unsigned long)(inputUs / 250), (unsigned long)(workUs / 250),
                    (unsigned long)(presentUs / 250), (unsigned long)(waitTotalUs / 250),
                    (unsigned long)slowestUs, lateFrames - lastLate, lateSimTicks - lastSimLate, simTicks);
            inputUs = workUs = presentUs = waitTotalUs = slowestUs = 0;
            lastLate = lateFrames;
            lastSimLate = lateSimTicks;
        }
    }

    LogLine("done: %u frames (%u late), %u sim ticks (%u late), %.2f s wall",
            frame, lateFrames, simTicks, lateSimTicks,
            (double)(platform->NowUs() - startUs) / 1e6);
    MarkWosFrameProbe("Shutdown enter");
    platform->Shutdown();
    MarkWosFrameProbe("Shutdown return");
    fb.Shutdown();
    LogFlushAtExit();
    StopWosFrameProbe();
    delete platform;
    return 0;
}
