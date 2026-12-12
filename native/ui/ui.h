// ui/ui.h -- menu drawing and immediate-mode widgets over the D2k art of ui.pack
// (PackBuilder d2kui: chrome.yaml panels, mod.yaml fonts, fluent strings).
//
// Widgets are drawn and hit-tested in the same call (no widget tree). A button fires when the
// left button is pressed and released inside it, like OpenRA's ButtonWidget.
#ifndef OPENRA_NATIVE_UI_UI_H
#define OPENRA_NATIVE_UI_UI_H

#include <stddef.h>
#include <stdint.h>

#include "../engine/pack.h"
#include "../platform/input.h"
#include "../platform/platform_frame.h"

namespace openra_port {

enum UiFont
{
    FONT_TINY, FONT_TINY_BOLD, FONT_SMALL, FONT_REGULAR, FONT_BOLD, FONT_MEDIUM_BOLD,
    FONT_BIG_BOLD, FONT_TITLE, FONT_COUNT
};

enum UiAlign { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };

enum UiColour { COLOUR_WHITE, COLOUR_GREY, COLOUR_YELLOW, COLOUR_BLACK, COLOUR_RED, COLOUR_COUNT };

class Ui
{
public:
    Ui();
    ~Ui();

    bool Load(const char* packPath, char* err, size_t errLen);
    // Text shading for the palette now in fb (only its base slots 1..127 are used). Call after
    // installing a palette and before drawing text.
    void SetPalette(const FrameBuffer& fb);

    // Start of a frame: remembers where a left press began.
    void Begin(const InputState& in);

    const char* Str(const char* key, const char* fallback) const;

    // `text` may be NULL-terminated or `len` long (len < 0 = to the terminator).
    int TextWidth(UiFont font, const char* text, int len = -1) const;
    int LineHeight(UiFont font) const;
    void Text(FrameBuffer& fb, UiFont font, const char* text, int x, int y, UiColour colour,
              UiAlign align = ALIGN_LEFT, int width = 0, int len = -1) const;
    // Word-wrapped text; returns the height used. Lines above `top`/below `bottom` are skipped.
    int WrappedText(FrameBuffer& fb, UiFont font, const char* text, int x, int y, int width,
                    UiColour colour, int clipTop, int clipBottom) const;

    void Panel(FrameBuffer& fb, const char* name, int x, int y, int w, int h) const;
    // A panel image at its own size (index 0 transparent); false if the pack has none of that name.
    bool Image(FrameBuffer& fb, const char* name, int x, int y) const;

    bool Button(FrameBuffer& fb, const InputState& in, const char* text, int x, int y, int w, int h,
                bool enabled = true, bool highlighted = false);
    // Toggles *value when clicked; returns true then.
    bool Checkbox(FrameBuffer& fb, const InputState& in, const char* text, int x, int y, int w, int h,
                  bool* value);
    // A selectable list row (no frame when idle); returns true when clicked.
    bool Row(FrameBuffer& fb, const InputState& in, const char* text, int x, int y, int w, int h,
             bool selected, bool enabled = true);

    // gaps-ui: a one-line text field (OpenRA's TextFieldWidget): the characters of in.text are appended to buf (printable
    // ASCII accepted by `allowed`, or all when NULL; 8 = Backspace deletes the last one; at most cap - 1 characters) and a
    // caret blinks at the end (caretOn: the caller's frame clock). Returns true when Return is pressed.
    // `invalid` draws the text in red (the caller's own validation).
    bool TextField(FrameBuffer& fb, const InputState& in, char* buf, size_t cap, int x, int y, int w, int h,
                   bool (*allowed)(char), bool caretOn, bool invalid = false);

    bool Loaded() const { return loaded_; }
    // A solid palette index for the colour (after SetPalette).
    uint8_t Colour(UiColour c) const { return shades_[c][3]; }
    // The base palette slot (1..127) nearest to an RGB colour.
    static uint8_t NearestColour(const FrameBuffer& fb, int r, int g, int b);

private:
    struct PanelImage
    {
        char name[24];
        int w, h, l, t, r, b;
        const uint8_t* px;
    };
    struct Glyph
    {
        int ox, oy, w, h, advance;
        const uint8_t* coverage;
    };
    struct Font
    {
        int ascender, size;
        Glyph glyphs[95];
    };

    const PanelImage* FindPanel(const char* name) const;
    bool Hit(const InputState& in, int x, int y, int w, int h) const;
    bool Clicked(const InputState& in, int x, int y, int w, int h) const;
    void DrawGlyphs(FrameBuffer& fb, const Font& f, const char* text, int len, int x, int y,
                    const uint8_t* shades) const;

    uint8_t* blob_; // all payloads, kept for the program's life
    enum { kMaxPanels = 80 };
    PanelImage panels_[kMaxPanels];
    int panelCount_;
    Font fonts_[FONT_COUNT];
    const char** keys_;
    const char** values_;
    int stringCount_;
    // [colour][level 0..3] palette index for a glyph coverage level (0 = none).
    uint8_t shades_[COLOUR_COUNT][4];
    uint8_t shadowShades_[4];
    int pressX_, pressY_;
    bool loaded_;
};

} // namespace openra_port

#endif
