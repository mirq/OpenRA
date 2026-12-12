// platform/input_wos.h -- WarpOS key translation entry point.
#ifndef OPENRA_NATIVE_PLATFORM_INPUT_WOS_H
#define OPENRA_NATIVE_PLATFORM_INPUT_WOS_H

#include <stdint.h>
#include "input.h"

namespace openra_port {
// rawkey: Amiga raw scancode without the IECODE_UP_PREFIX release bit.
// down: true on press, false on release (caller strips bit 7).
void InputApplyWosRawkey(uint8_t rawkey, bool down, InputState& in);
// gaps-ui: the character a rawkey types on a US keyboard (shift / caps lock as flags), 0 for none; Backspace is 8.
// The fallback of the keymap.library lookup in platform_wos.cpp (fixed US table: the Amiga rawkey positions).
char InputWosUsChar(uint8_t rawkey, bool shift, bool caps);
} // namespace openra_port

#endif
