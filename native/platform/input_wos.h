// platform/input_wos.h -- WarpOS key translation entry point.
#ifndef OPENRA_NATIVE_PLATFORM_INPUT_WOS_H
#define OPENRA_NATIVE_PLATFORM_INPUT_WOS_H

#include <stdint.h>
#include "input.h"

namespace openra_port {
// rawkey: Amiga raw scancode without the IECODE_UP_PREFIX release bit.
// down: true on press, false on release (caller strips bit 7).
void InputApplyWosRawkey(uint8_t rawkey, bool down, InputState& in);
} // namespace openra_port

#endif
