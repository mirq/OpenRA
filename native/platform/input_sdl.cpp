// platform/input_sdl.cpp -- SDL keyboard translation (OPENRA_SDL_BUILD only).
//
// Manual §Input: map OS scancodes to the program's own key codes with a
// table, where SDL used SDL_Scancode. The WarpOS twin (input_wos.cpp) maps
// Amiga rawkeys through the same engine codes.

#if defined(OPENRA_PORTABLE_BUILD) && defined(OPENRA_SDL_BUILD)

#include "input.h"
#include <SDL.h>

namespace openra_port {

KeyCode InputScancodeToKey(SDL_Scancode sc)
{
    switch (sc)
    {
        case SDL_SCANCODE_ESCAPE: return KEY_ESCAPE;
        case SDL_SCANCODE_UP: return KEY_UP;
        case SDL_SCANCODE_DOWN: return KEY_DOWN;
        case SDL_SCANCODE_LEFT: return KEY_LEFT;
        case SDL_SCANCODE_RIGHT: return KEY_RIGHT;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER: return KEY_RETURN;
        case SDL_SCANCODE_SPACE: return KEY_SPACE;
        case SDL_SCANCODE_TAB: return KEY_TAB;
        case SDL_SCANCODE_HOME:
        case SDL_SCANCODE_HELP: return KEY_HELP;
        case SDL_SCANCODE_LSHIFT:
        case SDL_SCANCODE_RSHIFT: return KEY_SHIFT;
        case SDL_SCANCODE_LCTRL:
        case SDL_SCANCODE_RCTRL: return KEY_CTRL;
        case SDL_SCANCODE_LALT:
        case SDL_SCANCODE_RALT: return KEY_ALT;
        case SDL_SCANCODE_0: return KEY_0;
        default:
            if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
                return KeyCode(KEY_A + (sc - SDL_SCANCODE_A));
            if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9)
                return KeyCode(KEY_0 + 1 + (sc - SDL_SCANCODE_1));
            return KEY_NONE;
    }
}

void InputApplySDLKey(SDL_Scancode sc, bool down, InputState& in)
{
    const KeyCode code = InputScancodeToKey(sc);
    if (code == KEY_NONE)
        return;
    in.keyDown[code] = down;
    if (down)
        in.keyPressed[code] = true;
    // ESC quits (M0 convention; menus replace this later).
}

} // namespace openra_port

#endif // OPENRA_PORTABLE_BUILD && OPENRA_SDL_BUILD
