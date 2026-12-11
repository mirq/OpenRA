// platform/input_wos.cpp -- WarpOS keyboard translation (IDCMP_RAWKEY).
//
// Manual §Input: the backdrop window delivers rawkey codes (bit 7 set on
// release, IECODE_UP_PREFIX 0x80); map them through a 128-entry table into
// the engine's key codes. M2 wires the window's messages; the table exists
// now so the mapping work has its home.
//
// M0 input on the board is CTRL-C only (handled in platform_wos.cpp).

#if defined(OPENRA_PORTABLE_BUILD) && !defined(OPENRA_SDL_BUILD)

#include "input.h"
#include <stdint.h>

namespace openra_port {

// Amiga rawkey -> engine key code (rawkey codes per Amiga Input.hs:
// 0x45=Esc 0x44=Ret 0x43=keypad Enter 0x40=Space, 0x4C..0x4F=arrows).
// Grows with gameplay needs. (A C++20 designated-initializer table would
// work; gcc 8.4's C++ has no designated initializers.)
static KeyCode RawkeyToKey(uint8_t rawkey)
{
    switch (rawkey)
    {
        case 0x45: return KEY_ESCAPE;
        case 0x43:
        case 0x44: return KEY_RETURN;
        case 0x40: return KEY_SPACE;
        case 0x4C: return KEY_UP;
        case 0x4D: return KEY_DOWN;
        case 0x4E: return KEY_RIGHT;
        case 0x4F: return KEY_LEFT;
        case 0x42: return KEY_TAB;
        case 0x5F: return KEY_HELP;
        case 0x60:
        case 0x61: return KEY_SHIFT;
        case 0x63: return KEY_CTRL;
        case 0x64:
        case 0x65: return KEY_ALT;
        case 0x0A: return KEY_0;
        default:
            // Digits 1..9 are rawkeys 0x01..0x09; the letters sit in three rows of the keyboard.
            if (rawkey >= 0x01 && rawkey <= 0x09)
                return KeyCode(KEY_0 + rawkey);
            if (rawkey >= 0x10 && rawkey <= 0x19)
            {
                static const char row[] = "qwertyuiop";
                return KeyCode(KEY_A + (row[rawkey - 0x10] - 'a'));
            }
            if (rawkey >= 0x20 && rawkey <= 0x28)
            {
                static const char row[] = "asdfghjkl";
                return KeyCode(KEY_A + (row[rawkey - 0x20] - 'a'));
            }
            if (rawkey >= 0x31 && rawkey <= 0x37)
            {
                static const char row[] = "zxcvbnm";
                return KeyCode(KEY_A + (row[rawkey - 0x31] - 'a'));
            }
            return KEY_NONE;
    }
}

void InputApplyWosRawkey(uint8_t rawkey, bool down, InputState& in)
{
    const KeyCode code = RawkeyToKey(rawkey);
    if (code == KEY_NONE)
        return;
    in.keyDown[code] = down;
    if (down)
        in.keyPressed[code] = true;
}

} // namespace openra_port

#endif // OPENRA_PORTABLE_BUILD && !OPENRA_SDL_BUILD
