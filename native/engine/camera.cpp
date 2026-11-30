// engine/camera.cpp -- see camera.h.
#include "camera.h"

namespace openra_port {

namespace {
int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Drag speed for an offset from the anchor: nothing inside the deadzone, then offset / 8.
int DragSpeed(int offset, int deadzone)
{
    if (offset <= deadzone && offset >= -deadzone)
        return 0;
    return Clamp(offset / 8, -24, 24);
}

// Index 0..7 clockwise from the top for a direction (-1/0/1 each, not both 0).
int ScrollIndex(int dx, int dy)
{
    static const int kIndex[3][3] = { { 7, 0, 1 }, { 6, -1, 2 }, { 5, 4, 3 } }; // [dy+1][dx+1]
    return kIndex[dy + 1][dx + 1];
}
}

void Camera::Update(const InputState& in, int worldW, int worldH, int viewW, int viewH, const ScrollSettings& s,
                    int screenW)
{
    const int maxX = worldW > viewW ? worldW - viewW : 0;
    const int maxY = worldH > viewH ? worldH - viewH : 0;
    int moveX = (in.Active(KEY_RIGHT) ? s.keyStep : 0) - (in.Active(KEY_LEFT) ? s.keyStep : 0);
    int moveY = (in.Active(KEY_DOWN) ? s.keyStep : 0) - (in.Active(KEY_UP) ? s.keyStep : 0);

    if (in.mousePressed[MOUSE_RIGHT])
    {
        anchorX_ = in.mouseX;
        anchorY_ = in.mouseY;
    }
    dragging_ = in.mouseSeen && in.mouseDown[MOUSE_RIGHT];
    if (dragging_)
    {
        moveX += DragSpeed(in.mouseX - anchorX_, s.dragDeadzone);
        moveY += DragSpeed(in.mouseY - anchorY_, s.dragDeadzone);
    }

    int edgeX = 0, edgeY = 0;
    if (s.edgeScroll && in.mouseSeen && !dragging_)
    {
        edgeX = in.mouseX < s.edgeMargin ? -1 : in.mouseX >= (screenW > 0 ? screenW : viewW) - s.edgeMargin ? 1 : 0;
        edgeY = in.mouseY < s.edgeMargin ? -1 : in.mouseY >= viewH - s.edgeMargin ? 1 : 0;
        moveX += edgeX * s.edgeStep;
        moveY += edgeY * s.edgeStep;
    }

    // Blocked: every direction the edge asks for is already at the end of the world.
    cursor = CURSOR_DEFAULT;
    if (edgeX || edgeY)
    {
        const bool canX = (edgeX < 0 && x > 0) || (edgeX > 0 && x < maxX);
        const bool canY = (edgeY < 0 && y > 0) || (edgeY > 0 && y < maxY);
        cursor = (canX || canY ? CURSOR_SCROLL : CURSOR_SCROLL_BLOCKED) + ScrollIndex(edgeX, edgeY);
    }

    x = Clamp(x + moveX, 0, maxX);
    y = Clamp(y + moveY, 0, maxY);
}

} // namespace openra_port
