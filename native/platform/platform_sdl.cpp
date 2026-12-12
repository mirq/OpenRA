// platform/platform_sdl.cpp -- Linux backend: SDL2 window over an 8-bit
// indexed surface, GetPerformanceCounter-equivalent clock, polled events.
//
// SDL calls live only in *_sdl.cpp files behind OPENRA_SDL_BUILD (AGENTS.md
// platform discipline). The WarpOS build excludes this file by name.
//
// Mirrors the WarpOS path as closely as SDL allows: the engine frame is an
// 8-bit indexed buffer + palette; SDL converts to the window surface on blit,
// the same one-copy shape as LockBitMapTags row copies on the board.

#if defined(OPENRA_PORTABLE_BUILD) && defined(OPENRA_SDL_BUILD)

#include "platform.h"
#include "platform_frame.h"
#include "input_sdl.h"
#include "../engine/log.h"

#include <SDL.h>

namespace openra_port {

namespace {

uint64_t NowUsSDL()
{
    // SDL_GetPerformanceCounter: monotonic, no wall-clock dependence.
    static uint64_t freq = 0;
    if (freq == 0)
        freq = (uint64_t)SDL_GetPerformanceFrequency();
    return (uint64_t)SDL_GetPerformanceCounter() * 1000000u / freq;
}

class PlatformSDL : public Platform
{
public:
    PlatformSDL()
        : window(NULL), screen8(NULL), windowSurface(NULL),
          lastPaletteGen(0), screenOk(false) {}

    ~PlatformSDL() override { Shutdown(); }

    bool InitScreen(int width, int height, const char* title) override
    {
        if (SDL_Init(SDL_INIT_VIDEO) != 0)
        {
            LogLine("sdl: SDL_Init failed: %s", SDL_GetError());
            return false;
        }

        window = SDL_CreateWindow(title,
                                  SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  width, height, 0);
        if (window == NULL)
        {
            LogLine("sdl: SDL_CreateWindow failed: %s", SDL_GetError());
            return false;
        }

        SDL_ShowCursor(SDL_DISABLE); // the engine draws its own pointer
        SDL_StartTextInput();        // gaps-ui: SDL_TEXTINPUT events for the text fields

        // The engine's own 8-bit indexed surface, size of the picture.
        screen8 = SDL_CreateRGBSurfaceWithFormat(0, width, height, 8,
                                                 SDL_PIXELFORMAT_INDEX8);
        if (screen8 == NULL)
        {
            LogLine("sdl: 8-bit surface failed: %s", SDL_GetError());
            return false;
        }

        SDL_Palette* pal = SDL_AllocPalette(kFramePaletteSize);
        if (pal == NULL || SDL_SetSurfacePalette(screen8, pal) != 0)
        {
            LogLine("sdl: palette failed: %s", SDL_GetError());
            return false;
        }

        windowSurface = SDL_GetWindowSurface(window);
        if (windowSurface == NULL)
        {
            LogLine("sdl: window surface failed: %s", SDL_GetError());
            return false;
        }

        screenOk = true;
        LogLine("sdl: screen %dx%d indexed8 -> window %dx%d fmt=%s",
                width, height, windowSurface->w, windowSurface->h,
                SDL_GetPixelFormatName(windowSurface->format->format));
        return true;
    }

    bool ScreenAvailable() const override { return screenOk; }

    void Shutdown() override
    {
        if (audioDevice != 0)
            SDL_CloseAudioDevice(audioDevice);
        audioDevice = 0;
        if (screen8 != NULL)
        {
            SDL_FreeSurface(screen8);
            screen8 = NULL;
        }
        if (window != NULL)
        {
            SDL_DestroyWindow(window);
            window = NULL;
        }
        SDL_Quit();
        screenOk = false;
    }

    uint64_t NowUs() override { return NowUsSDL(); }

    void SleepUs(uint32_t us) override
    {
        // Spin, exactly as the WarpOS backend must for short waits
        // (manual §Timing: never sleep through the OS inside a frame).
        const uint64_t deadline = NowUsSDL() + us;
        while (NowUsSDL() < deadline)
        {
        }
    }

    void Present(const FrameBuffer& fb) override
    {
        if (!screenOk || screen8 == NULL || windowSurface == NULL)
            return;

        // Palette upload only when the frame's palette changed.
        if (fb.paletteGen != lastPaletteGen)
        {
            SDL_Color colors[kFramePaletteSize];
            for (int i = 0; i < kFramePaletteSize; ++i)
            {
                colors[i].r = (Uint8)((fb.palette[i] >> 16) & 0xFF);
                colors[i].g = (Uint8)((fb.palette[i] >> 8) & 0xFF);
                colors[i].b = (Uint8)(fb.palette[i] & 0xFF);
                colors[i].a = 255;
            }
            SDL_Palette* pal = screen8->format->palette;
            if (pal != NULL)
                SDL_SetPaletteColors(pal, colors, 0, kFramePaletteSize);
            lastPaletteGen = fb.paletteGen;
        }

        // Copy the indexed pixels into the 8-bit surface, blit once to the
        // window surface (the SDL-side analog of the row copy under the lock).
        if (SDL_LockSurface(screen8) == 0)
        {
            const int copyW = fb.width < screen8->w ? fb.width : screen8->w;
            const int copyH = fb.height < screen8->h ? fb.height : screen8->h;
            for (int y = 0; y < copyH; ++y)
                memcpy((uint8_t*)screen8->pixels + y * screen8->pitch,
                       fb.pixels + y * fb.width, (size_t)copyW);
            SDL_UnlockSurface(screen8);
        }
        SDL_BlitSurface(screen8, NULL, windowSurface, NULL);
        SDL_UpdateWindowSurface(window);
    }

    void PollEvents(InputState& in) override
    {
        SDL_Event ev;
        while (SDL_PollEvent(&ev))
        {
            switch (ev.type)
            {
                case SDL_QUIT:
                    in.quit = true;
                    break;
                case SDL_MOUSEMOTION:
                    in.SetMouse(ev.motion.x, ev.motion.y);
                    break;
                case SDL_MOUSEBUTTONDOWN:
                case SDL_MOUSEBUTTONUP:
                {
                    in.SetMouse(ev.button.x, ev.button.y);
                    const bool down = ev.type == SDL_MOUSEBUTTONDOWN;
                    if (ev.button.button == SDL_BUTTON_LEFT)
                        in.SetButton(MOUSE_LEFT, down);
                    else if (ev.button.button == SDL_BUTTON_RIGHT)
                        in.SetButton(MOUSE_RIGHT, down);
                    else if (ev.button.button == SDL_BUTTON_MIDDLE)
                        in.SetButton(MOUSE_MIDDLE, down);
                    break;
                }
                case SDL_WINDOWEVENT:
                    if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
                        in.ReleaseAll();
                    break;
                case SDL_TEXTINPUT: // gaps-ui: typed characters, in the host's keyboard layout (printable ASCII only)
                    for (const char* c = ev.text.text; *c; ++c)
                        if (*c >= 32 && *c < 127)
                            in.PushText(*c);
                    break;
                case SDL_KEYDOWN:
                case SDL_KEYUP:
                    if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_BACKSPACE)
                        in.PushText(8); // Backspace repeats like typing
                    if (!ev.key.repeat) // key auto-repeat is not a press
                        InputApplySDLKey(ev.key.keysym.scancode,
                                     ev.type == SDL_KEYDOWN, in);
                    break;
                default:
                    break;
            }
        }
    }

    bool OpenAudio(uint32_t* rate, uint32_t mode, AudioRender render) override
    {
        (void)mode;
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
            return false;
        SDL_AudioSpec want, have;
        SDL_zero(want);
        want.freq = int(*rate);
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 512;
        want.callback = NULL; // queued from the frame loop: no audio thread
        audioDevice = SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
        if (audioDevice == 0)
        {
            LogLine("sdl: no sound: %s", SDL_GetError());
            return false;
        }
        *rate = uint32_t(have.freq);
        audioRate = *rate;
        audioRender = render;
        SDL_PauseAudioDevice(audioDevice, 0);
        LogLine("sdl: sound %u Hz", (unsigned)audioRate);
        return true;
    }

    void PumpAudio() override
    {
        if (audioDevice == 0)
            return;
        // Keep ~100 ms queued, in 20 ms blocks.
        int16_t block[2 * 2048];
        const uint32_t frames = audioRate / 50 < 2048 ? audioRate / 50 : 2048;
        while (SDL_GetQueuedAudioSize(audioDevice) < audioRate / 10 * 4)
        {
            audioRender(block, frames);
            SDL_QueueAudio(audioDevice, block, frames * 4);
        }
    }

    const char* BackendName() const override { return "sdl2"; }

    // Development backend: the working directory the program was started from.
    const char* LogFilePath() const override { return "openra.log"; }

private:
    SDL_Window* window;
    SDL_Surface* screen8;
    SDL_Surface* windowSurface;
    uint32_t lastPaletteGen;
    bool screenOk;
    SDL_AudioDeviceID audioDevice = 0;
    uint32_t audioRate = 0;
    AudioRender audioRender = NULL;
};

} // namespace

Platform* CreatePlatformSDL()
{
    return new PlatformSDL();
}

} // namespace openra_port

#endif // OPENRA_PORTABLE_BUILD && OPENRA_SDL_BUILD
