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
    // package D (controls): letters, digits, Tab, Help (the Amiga keyboard has no Home) and the modifiers.
    // Letters and digits are contiguous: KEY_A + (c - 'a'), KEY_0 + (c - '0').
    KEY_A = 8,
    KEY_Z = KEY_A + 25,
    KEY_0 = KEY_Z + 1,
    KEY_9 = KEY_0 + 9,
    KEY_TAB = KEY_9 + 1,
    KEY_HELP,
    KEY_SHIFT,
    KEY_CTRL,
    KEY_ALT,
    KEY_COUNT
};

enum MouseButton
{
    MOUSE_LEFT = 0,
    MOUSE_RIGHT = 1,
    MOUSE_MIDDLE = 2,
    MOUSE_COUNT = 3
};

struct InputState
{
    // Set when the program should exit: window close, ESC, or CTRL-C on the
    // board (SIGBREAKF_CTRL_C via SetSignal(0,0), manual §Input).
    bool quit;

    // gaps-ui, text input: the characters typed this frame (printable ASCII 32..126, and 8 for Backspace), in order,
    // filled by the backends (SDL: SDL_TEXTINPUT, the keyboard layout of the host; WarpOS: keymap.library MapRawKey, the
    // user's keymap, with a US table when it is not available; key auto-repeat included). Cleared with the presses.
    enum { kTextQueue = 24 };
    char text[kTextQueue];
    int textCount;
    void PushText(char c)
    {
        if (textCount < kTextQueue)
            text[textCount++] = c;
    }

    bool keyDown[KEY_COUNT];
    // Set on every press, cleared by the frame that consumed it: a press and its release inside
    // one poll still count once (keyDown alone would already be false again).
    bool keyPressed[KEY_COUNT];

    // Pointer position in frame-buffer pixels; valid once mouseSeen is set.
    int mouseX, mouseY;
    bool mouseSeen;
    bool mouseDown[MOUSE_COUNT];
    // Latched like keyPressed, so a click inside one poll is not lost.
    bool mousePressed[MOUSE_COUNT];
    bool mouseReleased[MOUSE_COUNT];

    void SetMouse(int x, int y)
    {
        mouseX = x;
        mouseY = y;
        mouseSeen = true;
    }

    void SetButton(MouseButton b, bool down)
    {
        mouseDown[b] = down;
        (down ? mousePressed : mouseReleased)[b] = true;
    }

    // The window lost focus: releases that happen elsewhere never arrive.
    void ReleaseAll()
    {
        for (int i = 0; i < KEY_COUNT; ++i)
            keyDown[i] = false;
        for (int i = 0; i < MOUSE_COUNT; ++i)
            mouseDown[i] = false;
    }

    bool Active(KeyCode k) const { return keyDown[k] || keyPressed[k]; }

    void ClearPresses()
    {
        textCount = 0;
        for (int i = 0; i < KEY_COUNT; ++i)
            keyPressed[i] = false;
        for (int i = 0; i < MOUSE_COUNT; ++i)
            mousePressed[i] = mouseReleased[i] = false;
    }

    void Reset()
    {
        quit = false;
        textCount = 0;
        mouseX = mouseY = 0;
        mouseSeen = false;
        ReleaseAll();
        ClearPresses();
    }
};

} // namespace openra_port

#endif // OPENRA_NATIVE_PLATFORM_INPUT_H
