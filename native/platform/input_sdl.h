// platform/input_sdl.h -- SDL key translation entry point (SDL-gated).
#ifndef OPENRA_NATIVE_PLATFORM_INPUT_SDL_H
#define OPENRA_NATIVE_PLATFORM_INPUT_SDL_H

#include <SDL.h>
#include "input.h"

namespace openra_port {
void InputApplySDLKey(SDL_Scancode sc, bool down, InputState& in);
} // namespace openra_port

#endif
