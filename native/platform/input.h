// platform/input.h -- the engine's own input state (porting manual, §Input).
//
// Backends translate raw OS events (Amiga rawkey scancodes / SDL scancodes)
// into this engine-agnostic state. On WarpOS rawkeys arrive with bit 7 set on
// release (IECODE_UP_PREFIX); the scancode->key-code table lives in each
// input_* backend, exactly where SDL used SDL_Scancode.

#ifndef OPENRA_NATIVE_PLATFORM_INPUT_H
#define OPENRA_NATIVE_PLATFORM_INPUT_H

namespace openra_port {

// Engine key codes. Keep a fixed set; extend as gameplay needs (M1+).
enum KeyCode
{
    KEY_NONE = 0,
    KEY_ESCAPE = 1,
    KEY_UP = 2,
    KEY_DOWN = 3,
    KEY_LEFT = 4,
    KEY_RIGHT = 5,
    KEY_RETURN = 6,
    KEY_SPACE = 7,
    KEY_COUNT = 8
};

struct InputState
{
    // Set when the program should exit: window close, ESC, or CTRL-C on the
    // board (SIGBREAKF_CTRL_C via SetSignal(0,0), manual §Input).
    bool quit;

    bool keyDown[KEY_COUNT];
    // Set on every press, cleared by the frame that consumed it: a press and its release inside
    // one poll still count once (keyDown alone would already be false again).
    bool keyPressed[KEY_COUNT];

    bool Active(KeyCode k) const { return keyDown[k] || keyPressed[k]; }

    void ClearPresses()
    {
        for (int i = 0; i < KEY_COUNT; ++i)
            keyPressed[i] = false;
    }

    void Reset()
    {
        quit = false;
        for (int i = 0; i < KEY_COUNT; ++i)
            keyDown[i] = false;
        ClearPresses();
    }
};

} // namespace openra_port

#endif // OPENRA_NATIVE_PLATFORM_INPUT_H
