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
        default: return KEY_NONE;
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
    if (code == KEY_ESCAPE && down)
        in.quit = true;
}

} // namespace openra_port

#endif // OPENRA_PORTABLE_BUILD && OPENRA_SDL_BUILD
