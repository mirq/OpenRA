// Host check of engine/camera.cpp: edge scroll, clamping, cursor shape, right-drag, keys.
#include "engine/camera.h"
#include <assert.h>
#include <stdio.h>

using namespace openra_port;

int main()
{
    const ScrollSettings s;
    Camera c;
    InputState in;
    in.Reset();
    // No mouse seen yet: the (0,0) default position must not scroll.
    c.x = 100; c.y = 50;
    c.Update(in, 896, 768, 640, 480, s);
    assert(c.x == 100 && c.y == 50 && c.cursor == CURSOR_DEFAULT);
    // Left edge scrolls left with the "l" cursor (index 6).
    in.SetMouse(0, 240);
    c.Update(in, 896, 768, 640, 480, s);
    assert(c.x == 90 && c.y == 50 && c.cursor == CURSOR_SCROLL + 6);
    // Clamped at the corner: blocked "tl" (index 7).
    in.SetMouse(0, 0);
    c.x = 0; c.y = 0;
    c.Update(in, 896, 768, 640, 480, s);
    assert(c.x == 0 && c.y == 0 && c.cursor == CURSOR_SCROLL_BLOCKED + 7);
    // One axis still free: not blocked, "br" (index 3), clamped to the far end.
    in.SetMouse(639, 479);
    c.x = 256; c.y = 280;
    c.Update(in, 896, 768, 640, 480, s);
    assert(c.x == 256 && c.y == 288 && c.cursor == CURSOR_SCROLL + 3);
    // Right-drag: speed from the offset to the press point; inside the deadzone nothing.
    in.SetMouse(300, 200);
    in.SetButton(MOUSE_RIGHT, true);
    c.x = 100; c.y = 100;
    c.Update(in, 896, 768, 640, 480, s);
    in.ClearPresses();
    assert(c.x == 100 && c.y == 100);
    in.SetMouse(380, 205);
    c.Update(in, 896, 768, 640, 480, s);
    assert(c.x == 110 && c.y == 100 && c.cursor == CURSOR_DEFAULT);
    in.SetButton(MOUSE_RIGHT, false);
    c.Update(in, 896, 768, 640, 480, s);
    assert(c.x == 110);
    // A key tapped and released within one poll still moves once.
    in.ClearPresses();
    in.keyPressed[KEY_RIGHT] = true;
    c.Update(in, 896, 768, 640, 480, s);
    assert(c.x == 118);
    puts("camera: all checks passed");
    return 0;
}
