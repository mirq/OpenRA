// engine/camera.h -- the player's view: arrow keys, screen-edge scroll and right-button drag
// (OpenRA's ViewportEdgeScroll and MouseScroll=Joystick), and the pointer shape that goes with it.
#ifndef OPENRA_NATIVE_ENGINE_CAMERA_H
#define OPENRA_NATIVE_ENGINE_CAMERA_H

#include "cursor.h"
#include "../platform/input.h"

namespace openra_port {

struct ScrollSettings
{
    bool edgeScroll;
    int edgeMargin;   // px from the screen edge (OpenRA ViewportEdgeScrollMargin)
    int edgeStep;     // px per frame
    int keyStep;      // px per frame
    int dragDeadzone; // px (OpenRA MouseScrollDeadzone)

    ScrollSettings() : edgeScroll(true), edgeMargin(5), edgeStep(10), keyStep(8), dragDeadzone(8) {}
};

class Camera
{
public:
    Camera() : x(0), y(0), cursor(CURSOR_DEFAULT), dragging_(false), anchorX_(0), anchorY_(0) {}

    // One frame. Keeps the view (viewW x viewH) inside the world and picks `cursor`. Edge scrolling
    // reacts at the screen's right edge, screenW (default: viewW; wider when a sidebar covers the
    // right of the screen, as OpenRA scrolls at the window edge).
    void Update(const InputState& in, int worldW, int worldH, int viewW, int viewH,
                const ScrollSettings& s, int screenW = -1);

    int x, y;     // world px of the view's top-left corner
    int cursor;   // CursorId

private:
    bool dragging_;
    int anchorX_, anchorY_;
};

} // namespace openra_port

#endif
