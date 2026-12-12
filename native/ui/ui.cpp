// ui/ui.cpp -- see ui.h.
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace openra_port {

namespace {

const char* const kFontNames[FONT_COUNT] = {
    "fnt.Tiny", "fnt.TinyBold", "fnt.Small", "fnt.Regular", "fnt.Bold", "fnt.MediumBold",
    "fnt.BigBold", "fnt.Title"
};

// Text colours (OpenRA's label defaults: white text, grey disabled, yellow highlight).
const uint32_t kColours[COLOUR_COUNT] = { 0xFFFFFF, 0x808080, 0xFFC000, 0x000000, 0xFF0000 };
// The dark brown of the dialog background, which antialiased edges blend into.
const uint32_t kBackground = 0x201810;

int16_t S16(const uint8_t* p) { return int16_t(PackFile::ReadU16(p)); }

uint8_t Nearest(const FrameBuffer& fb, int r, int g, int b)
{
    int best = 1, bestDistance = 0x7fffffff;
    for (int i = 1; i < 128; ++i)
    {
        const int dr = int((fb.palette[i] >> 16) & 255) - r;
        const int dg = int((fb.palette[i] >> 8) & 255) - g;
        const int db = int(fb.palette[i] & 255) - b;
        const int d = dr * dr + dg * dg + db * db;
        if (d < bestDistance)
        {
            best = i;
            bestDistance = d;
        }
    }
    return uint8_t(best);
}

void Shades(const FrameBuffer& fb, uint32_t rgb, uint8_t out[4])
{
    out[0] = 0;
    for (int level = 1; level <= 3; ++level)
    {
        const int r = (int((rgb >> 16) & 255) * level + int((kBackground >> 16) & 255) * (3 - level)) / 3;
        const int g = (int((rgb >> 8) & 255) * level + int((kBackground >> 8) & 255) * (3 - level)) / 3;
        const int b = (int(rgb & 255) * level + int(kBackground & 255) * (3 - level)) / 3;
        out[level] = Nearest(fb, r, g, b);
    }
}

// Tiles src (sw x sh, stride) into the rectangle; index 0 is transparent.
void TileBlit(FrameBuffer& fb, const uint8_t* src, int stride, int sw, int sh, int x, int y, int w, int h)
{
    if (sw <= 0 || sh <= 0)
        return;
    // Clipped once; the source column wraps by counter (an integer divide per pixel cost ~10 ms
    // a frame on the board for a full-screen dialog).
    const int x0 = x < 0 ? -x : 0, x1 = x + w > fb.width ? fb.width - x : w;
    if (x0 >= x1)
        return;
    for (int yy = 0; yy < h; ++yy)
    {
        const int dy = y + yy;
        if (dy < 0 || dy >= fb.height)
            continue;
        const uint8_t* row = src + (yy % sh) * stride;
        uint8_t* dst = fb.pixels + size_t(dy) * fb.width + x;
        int sx = x0 % sw;
        for (int xx = x0; xx < x1; ++xx)
        {
            const uint8_t p = row[sx];
            if (p != 0)
                dst[xx] = p;
            if (++sx == sw)
                sx = 0;
        }
    }
}

} // namespace

uint8_t Ui::NearestColour(const FrameBuffer& fb, int r, int g, int b)
{
    return Nearest(fb, r, g, b);
}

Ui::Ui() : blob_(NULL), panelCount_(0), keys_(NULL), values_(NULL), stringCount_(0), pressX_(-1), pressY_(-1),
           loaded_(false)
{
    memset(fonts_, 0, sizeof(fonts_));
    memset(shades_, 0, sizeof(shades_));
    memset(shadowShades_, 0, sizeof(shadowShades_));
}

Ui::~Ui()
{
    if (stringCount_ > 0)
        free(const_cast<char*>(keys_[0])); // the one block all strings live in
    free(blob_);
    free(keys_);
    free(values_);
}

bool Ui::Load(const char* packPath, char* err, size_t errLen)
{
    static const char* const kPanels[] = {
        "dialog", "button", "button-hover", "button-pressed", "button-disabled", "button-highlighted",
        "checkbox-hover", "dialog4", "checked",
        // the in-game sidebar (PackBuilder D2kUi Images)
        "sidebar-top", "sidebar-iconrow", "sidebar-bottom", "sidebar-button", "sidebar-button-pressed",
        "sidebar-button-disabled", "insignia-atreides", "insignia-ordos", "insignia-harkonnen", "power-normal",
        "power-critical", "prod-building", "prod-building-disabled", "prod-upgrade", "prod-upgrade-disabled",
        "prod-infantry", "prod-infantry-disabled", "prod-vehicle", "prod-vehicle-disabled", "prod-armor",
        "prod-armor-disabled", "prod-aircraft", "prod-aircraft-disabled", "prod-starport", "prod-starport-disabled",
        // package D: the Repair / Sell buttons
        "order-repair", "order-repair-disabled", "order-repair-active", "order-sell", "order-sell-disabled", "order-sell-active",
        // simgaps: the Power button
        "order-power", "order-power-disabled", "order-power-active",
        // gaps-ui: the stance bar icons
        "stance-aa", "stance-aa-d", "stance-aa-h",
        "stance-df", "stance-df-d", "stance-df-h",
        "stance-rf", "stance-rf-d", "stance-rf-h",
        "stance-hf", "stance-hf-d", "stance-hf-h"
    };
    const int panelNames = int(sizeof(kPanels) / sizeof(kPanels[0]));

    if (panelNames > kMaxPanels)
    {
        snprintf(err, errLen, "ui: %d panels, room for %d", panelNames, int(kMaxPanels));
        return false;
    }
    PackFile pack;
    if (!pack.Load(packPath, err, errLen, 256))
        return false;

    // One block for every payload we keep (+1 each: the strings payload gets a terminator).
    int wanted[kMaxPanels + FONT_COUNT + 1];
    int n = 0;
    char name[32];
    for (int i = 0; i < panelNames; ++i)
    {
        snprintf(name, sizeof(name), "pnl.%s", kPanels[i]);
        wanted[n++] = pack.FindEntry(name);
    }
    for (int f = 0; f < FONT_COUNT; ++f)
        wanted[n++] = pack.FindEntry(kFontNames[f]);
    wanted[n++] = pack.FindEntry("strings");
    size_t total = 0;
    for (int i = 0; i < n; ++i)
    {
        if (wanted[i] < 0)
        {
            snprintf(err, errLen, "ui pack: entry %d of the expected set missing", i);
            return false;
        }
        total += pack.EntrySize(wanted[i]) + 1;
    }
    blob_ = static_cast<uint8_t*>(malloc(total));
    if (!blob_)
    {
        snprintf(err, errLen, "ui pack: out of memory");
        return false;
    }
    uint8_t* at = blob_;
    uint8_t* payload[kMaxPanels + FONT_COUNT + 1];
    for (int i = 0; i < n; ++i)
    {
        const uint32_t size = pack.EntrySize(wanted[i]);
        if (!pack.ReadEntryConst(wanted[i], at, size))
        {
            snprintf(err, errLen, "ui pack: read failed");
            return false;
        }
        at[size] = 0;
        payload[i] = at;
        at += size + 1;
    }

    for (int i = 0; i < panelNames; ++i)
    {
        const uint8_t* d = payload[i];
        const uint32_t size = pack.EntrySize(wanted[i]);
        PanelImage& p = panels_[panelCount_++];
        snprintf(p.name, sizeof(p.name), "%s", kPanels[i]);
        p.w = PackFile::ReadU16(d);
        p.h = PackFile::ReadU16(d + 2);
        p.l = PackFile::ReadU16(d + 4);
        p.t = PackFile::ReadU16(d + 6);
        p.r = PackFile::ReadU16(d + 8);
        p.b = PackFile::ReadU16(d + 10);
        p.px = d + 12;
        if (pack.EntryType(wanted[i]) != PACK_TYPE_PNL8 || size < 12 || 12u + uint32_t(p.w) * p.h != size)
        {
            snprintf(err, errLen, "ui pack: panel %s inconsistent", kPanels[i]);
            return false;
        }
    }

    for (int f = 0; f < FONT_COUNT; ++f)
    {
        const int i = panelNames + f;
        const uint8_t* d = payload[i];
        Font& font = fonts_[f];
        font.ascender = PackFile::ReadU16(d);
        font.size = PackFile::ReadU16(d + 2);
        const int count = PackFile::ReadU16(d + 6);
        const uint8_t* g = d + 8;
        for (int c = 0; c < count && c < 95; ++c)
        {
            Glyph& gl = font.glyphs[c];
            gl.ox = S16(g);
            gl.oy = S16(g + 2);
            gl.w = PackFile::ReadU16(g + 4);
            gl.h = PackFile::ReadU16(g + 6);
            gl.advance = PackFile::ReadU16(g + 8);
            gl.coverage = g + 10;
            g += 10 + gl.w * gl.h;
        }
        if (pack.EntryType(wanted[i]) != PACK_TYPE_FNT8 || count != 95 || g != d + pack.EntrySize(wanted[i]))
        {
            snprintf(err, errLen, "ui pack: font %s inconsistent", kFontNames[f]);
            return false;
        }
    }

    {
        const int i = n - 1;
        const uint8_t* d = payload[i];
        const uint32_t size = pack.EntrySize(wanted[i]);
        stringCount_ = size >= 2 ? PackFile::ReadU16(d) : 0;
        // Measure, then copy into NUL-terminated strings (the payload has length prefixes).
        size_t need = 0;
        const uint8_t* p = d + 2;
        for (int s = 0; s < stringCount_ * 2 && p + 2 <= d + size; ++s)
        {
            need += PackFile::ReadU16(p) + 1u;
            p += 2 + PackFile::ReadU16(p);
        }
        if (pack.EntryType(wanted[i]) != PACK_TYPE_STRS || p != d + size)
        {
            snprintf(err, errLen, "ui pack: strings inconsistent");
            return false;
        }
        keys_ = static_cast<const char**>(malloc(sizeof(char*) * stringCount_));
        values_ = static_cast<const char**>(malloc(sizeof(char*) * stringCount_));
        char* text = static_cast<char*>(malloc(need));
        if (!keys_ || !values_ || !text)
        {
            snprintf(err, errLen, "ui pack: out of memory");
            return false;
        }
        p = d + 2;
        for (int s = 0; s < stringCount_ * 2; ++s)
        {
            const int len = PackFile::ReadU16(p);
            memcpy(text, p + 2, size_t(len));
            text[len] = 0;
            (s & 1 ? values_ : keys_)[s / 2] = text;
            text += len + 1;
            p += 2 + len;
        }
    }

    loaded_ = true;
    return true;
}

void Ui::SetPalette(const FrameBuffer& fb)
{
    for (int c = 0; c < COLOUR_COUNT; ++c)
        Shades(fb, kColours[c], shades_[c]);
    Shades(fb, 0x000000, shadowShades_);
}

void Ui::Begin(const InputState& in)
{
    if (in.mousePressed[MOUSE_LEFT])
    {
        pressX_ = in.mouseX;
        pressY_ = in.mouseY;
    }
}

const char* Ui::Str(const char* key, const char* fallback) const
{
    for (int i = 0; i < stringCount_; ++i)
        if (strcmp(keys_[i], key) == 0)
            return values_[i];
    return fallback;
}

int Ui::LineHeight(UiFont font) const { return fonts_[font].size + 2; }

int Ui::TextWidth(UiFont font, const char* text, int len) const
{
    const Font& f = fonts_[font];
    int w = 0;
    for (int i = 0; len < 0 ? text[i] != 0 : i < len; ++i)
    {
        const int c = uint8_t(text[i]);
        if (c >= 32 && c < 127)
            w += f.glyphs[c - 32].advance;
    }
    return w;
}

void Ui::DrawGlyphs(FrameBuffer& fb, const Font& f, const char* text, int len, int x, int y,
                    const uint8_t* shades) const
{
    const int baseline = y + f.ascender;
    for (int i = 0; len < 0 ? text[i] != 0 : i < len; ++i)
    {
        const int c = uint8_t(text[i]);
        if (c < 32 || c >= 127)
            continue;
        const Glyph& g = f.glyphs[c - 32];
        for (int gy = 0; gy < g.h; ++gy)
        {
            const int dy = baseline + g.oy + gy;
            if (dy < 0 || dy >= fb.height)
                continue;
            for (int gx = 0; gx < g.w; ++gx)
            {
                const int dx = x + g.ox + gx;
                const int level = (g.coverage[gy * g.w + gx] * 3 + 127) / 255;
                if (level > 0 && dx >= 0 && dx < fb.width)
                    fb.pixels[size_t(dy) * fb.width + dx] = shades[level];
            }
        }
        x += g.advance;
    }
}

void Ui::Text(FrameBuffer& fb, UiFont font, const char* text, int x, int y, UiColour colour,
              UiAlign align, int width, int len) const
{
    if (align != ALIGN_LEFT)
    {
        const int tw = TextWidth(font, text, len);
        x += align == ALIGN_CENTER ? (width - tw) / 2 : width - tw;
    }
    DrawGlyphs(fb, fonts_[font], text, len, x + 1, y + 1, shadowShades_); // OpenRA's label shadow
    DrawGlyphs(fb, fonts_[font], text, len, x, y, shades_[colour]);
}

int Ui::WrappedText(FrameBuffer& fb, UiFont font, const char* text, int x, int y, int width,
                    UiColour colour, int clipTop, int clipBottom) const
{
    const int lh = LineHeight(font);
    int line = 0;
    const char* p = text;
    while (*p)
    {
        if (*p == '\n')
        {
            ++p;
            ++line;
            continue;
        }
        // Longest run of whole words that fits.
        int fit = 0, end = 0;
        while (p[end] && p[end] != '\n')
        {
            int word = end;
            while (p[word] == ' ')
                ++word;
            while (p[word] && p[word] != ' ' && p[word] != '\n')
                ++word;
            if (fit > 0 && TextWidth(font, p, word) > width)
                break;
            end = fit = word;
        }
        const int ly = y + line * lh;
        if (ly + lh > clipTop && ly < clipBottom)
            Text(fb, font, p, x, ly, colour, ALIGN_LEFT, 0, fit);
        p += fit;
        while (*p == ' ')
            ++p;
        if (*p == '\n')
            ++p;
        ++line;
    }
    return line * lh;
}

const Ui::PanelImage* Ui::FindPanel(const char* name) const
{
    for (int i = 0; i < panelCount_; ++i)
        if (strcmp(panels_[i].name, name) == 0)
            return &panels_[i];
    return NULL;
}

void Ui::Panel(FrameBuffer& fb, const char* name, int x, int y, int w, int h) const
{
    const PanelImage* p = FindPanel(name);
    if (!p)
        return;
    const int cw = p->w - p->l - p->r, ch = p->h - p->t - p->b;
    const int iw = w - p->l - p->r, ih = h - p->t - p->b;
    const int xs[3] = { x, x + p->l, x + w - p->r };
    const int ws[3] = { p->l, iw, p->r };
    const int sxs[3] = { 0, p->l, p->w - p->r };
    const int sws[3] = { p->l, cw, p->r };
    const int ys[3] = { y, y + p->t, y + h - p->b };
    const int hs[3] = { p->t, ih, p->b };
    const int sys[3] = { 0, p->t, p->h - p->b };
    const int shs[3] = { p->t, ch, p->b };
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            TileBlit(fb, p->px + sys[r] * p->w + sxs[c], p->w, sws[c], shs[r], xs[c], ys[r], ws[c], hs[r]);
}

bool Ui::Image(FrameBuffer& fb, const char* name, int x, int y) const
{
    const PanelImage* p = FindPanel(name);
    if (!p)
        return false;
    Panel(fb, name, x, y, p->w, p->h);
    return true;
}

bool Ui::Hit(const InputState& in, int x, int y, int w, int h) const
{
    return in.mouseSeen && in.mouseX >= x && in.mouseX < x + w && in.mouseY >= y && in.mouseY < y + h;
}

bool Ui::Clicked(const InputState& in, int x, int y, int w, int h) const
{
    return in.mouseReleased[MOUSE_LEFT] && Hit(in, x, y, w, h) &&
           pressX_ >= x && pressX_ < x + w && pressY_ >= y && pressY_ < y + h;
}

bool Ui::Button(FrameBuffer& fb, const InputState& in, const char* text, int x, int y, int w, int h,
                bool enabled, bool highlighted)
{
    const bool hover = enabled && Hit(in, x, y, w, h);
    const bool down = hover && in.mouseDown[MOUSE_LEFT] && pressX_ >= x && pressX_ < x + w &&
                      pressY_ >= y && pressY_ < y + h;
    const char* look = !enabled ? "button-disabled" : down ? "button-pressed" :
                       highlighted ? "button-highlighted" : hover ? "button-hover" : "button";
    Panel(fb, look, x, y, w, h);
    const int ty = y + (h - fonts_[FONT_BOLD].size) / 2 + (down ? 1 : 0);
    Text(fb, FONT_BOLD, text, x + (down ? 1 : 0), ty, enabled ? COLOUR_WHITE : COLOUR_GREY, ALIGN_CENTER, w);
    return enabled && Clicked(in, x, y, w, h);
}

bool Ui::TextField(FrameBuffer& fb, const InputState& in, char* buf, size_t cap, int x, int y, int w, int h,
                   bool (*allowed)(char), bool caretOn, bool invalid)
{
    size_t len = strlen(buf);
    for (int i = 0; i < in.textCount; ++i)
    {
        const char c = in.text[i];
        if (c == 8)
        {
            if (len > 0)
                buf[--len] = 0;
        }
        else if (c >= 32 && c < 127 && len + 1 < cap && (!allowed || allowed(c)))
        {
            buf[len++] = c;
            buf[len] = 0;
        }
    }
    Panel(fb, "button-pressed", x, y, w, h);
    const int ty = y + (h - fonts_[FONT_REGULAR].size) / 2;
    Text(fb, FONT_REGULAR, buf, x + 6, ty, invalid ? COLOUR_RED : COLOUR_WHITE);
    if (caretOn)
    {
        const int cx = x + 6 + TextWidth(FONT_REGULAR, buf) + 1;
        const uint8_t white = Colour(COLOUR_WHITE);
        for (int j = ty; j < ty + fonts_[FONT_REGULAR].size && j < fb.height; ++j)
            if (cx < fb.width && cx >= 0 && j >= 0)
                fb.pixels[size_t(j) * fb.width + cx] = white;
    }
    return in.keyPressed[KEY_RETURN];
}

bool Ui::Checkbox(FrameBuffer& fb, const InputState& in, const char* text, int x, int y, int w, int h,
                  bool* value)
{
    const bool hover = Hit(in, x, y, w, h);
    Panel(fb, hover ? "checkbox-hover" : "button-pressed", x, y, h, h);
    if (*value)
    {
        const PanelImage* tick = FindPanel("checked");
        if (tick)
            TileBlit(fb, tick->px, tick->w, tick->w, tick->h, x + (h - tick->w) / 2, y + (h - tick->h) / 2,
                     tick->w, tick->h);
    }
    Text(fb, FONT_REGULAR, text, x + h + 6, y + (h - fonts_[FONT_REGULAR].size) / 2, COLOUR_WHITE);
    const bool clicked = Clicked(in, x, y, w, h);
    if (clicked)
        *value = !*value;
    return clicked;
}

bool Ui::Row(FrameBuffer& fb, const InputState& in, const char* text, int x, int y, int w, int h,
             bool selected, bool enabled)
{
    const bool hover = enabled && Hit(in, x, y, w, h);
    if (selected || hover)
        Panel(fb, selected ? "button-highlighted" : "button-hover", x, y, w, h);
    Text(fb, FONT_REGULAR, text, x + 6, y + (h - fonts_[FONT_REGULAR].size) / 2,
         enabled ? COLOUR_WHITE : COLOUR_GREY);
    return enabled && Clicked(in, x, y, w, h);
}

} // namespace openra_port
