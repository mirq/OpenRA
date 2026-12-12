// game/skirmish_lobby.cpp -- the skirmish map chooser and lobby (Game::SkirmishMapBrowser / SkirmishLobby), in the style of
// OpenRA's D2k lobby (mods/d2k/chrome/lobby*.yaml, OpenRA.Mods.Common/Widgets/Logic/Lobby/LobbyLogic.cs, LobbyUtils.cs):
//   * the map list: ui.pack "skirmish.<n>" strings + "skp.<dir>" previews (PackBuilder D2kUi.SkirmishMaps); only maps
//     whose <dir>.pack is present in the data directory are offered;
//   * slots: you + up to three AI slots (Omnius / Vidious / Gladius, the ModularBot types of mods/d2k/rules/ai.yaml) or
//     closed; per slot the faction (Any / Atreides / Harkonnen / Ordos), colour (ColorPickerManager PresetColors of
//     mods/d2k/rules/world.yaml), team and spawn point (also by clicking a spawn on the map preview);
//   * the options panel with the OpenRA option ids: gamespeed, techlevel, startingcash, crates, creeps (Worms), explored,
//     fog (values and defaults from MapOptions / PlayerResources / CrateSpawner / MapCreeps / Shroud);
//   * Start fills a SkirmishSetup (engine/skirmish.h) with a time-based seed and calls Game::StartSkirmish.
// Last choices are kept in openra.ini ([skirmish]). Immediate-mode widgets (ui/ui.h); no allocation per frame.
#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <string>

#include "../engine/log.h"
#include "../engine/settings_ini.h"
#include "../platform/files.h"

namespace openra_port {

namespace {

const int kW = LiveScene::kViewW;
const int kH = LiveScene::kViewH;

// mods/d2k/rules/world.yaml ColorPickerManager.PresetColors, in that order.
const unsigned kPresets[16] = { 0xF21818, 0xFFAE00, 0xFFF830, 0x44F218, 0x39C46F, 0x498221, 0xF2798F, 0xE118F2,
                                0x9023CD, 0x392929, 0x200738, 0xF218A8, 0xDDB8FF, 0x184FF2, 0x2F86F2, 0x76D2F8 };
const char* const kFactionNames[4] = { "Any", "Atreides", "Harkonnen", "Ordos" };
const char* const kFactionIds[4] = { "random", "atreides", "harkonnen", "ordos" };
const char* const kKindNames[5] = { "You", "Omnius", "Vidious", "Gladius", "Closed" };
const char* const kBotIds[5] = { "", "omnius", "vidious", "gladius", "" };
const char* const kTeamNames[5] = { "-", "1", "2", "3", "4" };
const char* const kNum[18] = { "Random", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16", "17" };
const int kDefaultColours[4] = { 13, 0, 3, 2 };

struct SkOption
{
    const char* id;                // the OpenRA lobby option id
    const char* label;
    int n;
    const char* const* values;     // the option values as OpenRA stores them
    const char* const* names;      // shown
    int def;                       // default index
    bool check;                    // a checkbox (values True, False)
};

const char* const kSpeedIds[6] = { "slowest", "slower", "default", "fast", "faster", "fastest" };
const char* const kSpeedNames[6] = { "Slowest", "Slower", "Normal", "Fast", "Faster", "Fastest" };
const char* const kTechIds[4] = { "low", "medium", "nopowers", "unrestricted" };
const char* const kTechNames[4] = { "Low", "Medium", "No Superpowers", "Unrestricted" };
const char* const kCashIds[5] = { "2500", "5000", "7000", "10000", "20000" };
const char* const kCashNames[5] = { "$2500", "$5000", "$7000", "$10000", "$20000" };
const char* const kUnitIds[4] = { "none", "carryall", "light", "heavy" };
const char* const kUnitNames[4] = { "MCV Only", "MCV + Carryall", "Light Support", "Heavy Support" };
const char* const kBoolIds[2] = { "True", "False" };
const char* const kBoolNames[2] = { "On", "Off" };

const SkOption kOptions[8] = {
    { "gamespeed", "Game Speed", 6, kSpeedIds, kSpeedNames, 2, false },
    { "techlevel", "Tech Level", 4, kTechIds, kTechNames, 3, false },
    { "startingcash", "Starting Cash", 5, kCashIds, kCashNames, 1, false },
    { "startingunits", "Starting Units", 4, kUnitIds, kUnitNames, 0, false },
    { "crates", "Crates", 2, kBoolIds, kBoolNames, 0, true },
    { "creeps", "Worms", 2, kBoolIds, kBoolNames, 0, true },
    { "explored", "Explored Map", 2, kBoolIds, kBoolNames, 1, true },
    { "fog", "Fog of War", 2, kBoolIds, kBoolNames, 0, true },
};

// Dropdown ids: slot s field f = 100 + s * 10 + f; option i = 200 + i.
enum { kFieldKind, kFieldFaction, kFieldColour, kFieldTeam, kFieldSpawn };

void FillRect(FrameBuffer& fb, int x, int y, int w, int h, uint8_t colour)
{
    const int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    const int x1 = x + w > fb.width ? fb.width : x + w, y1 = y + h > fb.height ? fb.height : y + h;
    for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx)
            fb.pixels[size_t(yy) * fb.width + xx] = colour;
}

void FrameRect(FrameBuffer& fb, int x, int y, int w, int h, uint8_t colour)
{
    FillRect(fb, x, y, w, 1, colour);
    FillRect(fb, x, y + h - 1, w, 1, colour);
    FillRect(fb, x, y, 1, h, colour);
    FillRect(fb, x + w - 1, y, 1, h, colour);
}

uint8_t PresetColour(const FrameBuffer& fb, int preset)
{
    const unsigned c = kPresets[preset];
    return Ui::NearestColour(fb, int(c >> 16) & 255, int(c >> 8) & 255, int(c) & 255);
}

bool DarkPreset(int preset)
{
    const unsigned c = kPresets[preset];
    return (((c >> 16) & 255) * 3 + ((c >> 8) & 255) * 6 + (c & 255)) / 10 < 110;
}

bool Inside(const InputState& in, int x, int y, int w, int h)
{
    return in.mouseSeen && in.mouseX >= x && in.mouseX < x + w && in.mouseY >= y && in.mouseY < y + h;
}

// A small down arrow at the right end of a dropdown button.
void DrawArrow(FrameBuffer& fb, int x, int y, int h, uint8_t colour)
{
    const int cy = y + h / 2 - 1;
    for (int i = 0; i < 4; ++i)
        FillRect(fb, x - 3 + i, cy + i, 7 - 2 * i, 1, colour);
}

bool ReadText(const char* path, std::string* out)
{
    FILE* f = fopen(path, "rb");
    if (!f)
        return false;
    char buf[1024];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        out->append(buf, n);
    fclose(f);
    return true;
}

int ParseInt(const char*& p)
{
    int v = 0;
    bool neg = false;
    if (*p == '-')
    {
        neg = true;
        ++p;
    }
    while (*p >= '0' && *p <= '9')
        v = v * 10 + (*p++ - '0');
    return neg ? -v : v;
}

} // namespace

// ---- the map list ----

void Game::SkInit()
{
    memset(&skPop_, 0, sizeof(skPop_));
    skPop_.id = -1;
    skMapCount_ = 0;
    skMap_ = -1;
    int first = -1;
    for (int n = 0; skMapCount_ < kMaxSkMaps; ++n)
    {
        char key[24];
        snprintf(key, sizeof(key), "skirmish.%d", n);
        const char* v = ui_.Str(key, NULL);
        if (!v)
            break;
        // dir|title|players|bx,by,bw,bh|x,y;x,y;...
        const char* b1 = strchr(v, '|');
        const char* b2 = b1 ? strchr(b1 + 1, '|') : NULL;
        const char* b3 = b2 ? strchr(b2 + 1, '|') : NULL;
        const char* b4 = b3 ? strchr(b3 + 1, '|') : NULL;
        if (!b4)
        {
            LogLine("game: ui pack: bad %s", key);
            continue;
        }
        SkMap& m = skMaps_[skMapCount_];
        memset(&m, 0, sizeof(m));
        m.dir = v;
        m.dirLen = int(b1 - v);
        m.title = b1 + 1;
        m.titleLen = int(b2 - b1 - 1);
        const char* p = b2 + 1;
        m.players = ParseInt(p);
        p = b3 + 1;
        m.bx = ParseInt(p);
        ++p;
        m.by = ParseInt(p);
        ++p;
        m.bw = ParseInt(p);
        ++p;
        m.bh = ParseInt(p);
        p = b4 + 1;
        while (*p && m.spawnN < kMaxSkSpawns)
        {
            m.sx[m.spawnN] = int16_t(ParseInt(p));
            if (*p == ',')
                ++p;
            m.sy[m.spawnN] = int16_t(ParseInt(p));
            ++m.spawnN;
            if (*p == ';')
                ++p;
            else
                break;
        }
        char path[192];
        snprintf(path, sizeof(path), "%s%.*s.pack", dataDir_, m.dirLen, m.dir);
        FILE* f = fopen(path, "rb");
        m.available = f != NULL;
        if (f)
            fclose(f);
        if (m.available && m.bw > 0 && m.bh > 0 && m.spawnN >= 2 && first < 0)
            first = skMapCount_;
        ++skMapCount_;
    }
    // defaults, then the saved choices
    for (int i = 0; i < kSkSlots; ++i)
    {
        skSlot_[i].kind = i == 0 ? 0 : i == 1 ? 1 : 4;
        skSlot_[i].faction = 0;
        skSlot_[i].colour = kDefaultColours[i];
        skSlot_[i].team = 0;
        skSlot_[i].spawn = 0;
    }
    for (int i = 0; i < kSkOpts; ++i)
        skOpt_[i] = kOptions[i].def;
    skMap_ = first;
    skChooserSel_ = first;
    if (first >= 0)
    {
        SkLoadPrefs();
        SkSelectMap(skMap_ >= 0 ? skMap_ : first);
        LogLine("game: %d skirmish maps listed, lobby map %.*s", skMapCount_, skMaps_[skMap_].dirLen, skMaps_[skMap_].dir);
    }
    else
        LogLine("game: no skirmish map pack in %s (%d listed)", dataDir_, skMapCount_);
}

int Game::SkSlotCount() const
{
    if (skMap_ < 0)
        return 0;
    const SkMap& m = skMaps_[skMap_];
    int n = m.players < m.spawnN ? m.players : m.spawnN;
    return n > kSkSlots ? kSkSlots : n;
}

void Game::SkNormalise()
{
    if (skMap_ < 0)
        return;
    const SkMap& m = skMaps_[skMap_];
    const int count = SkSlotCount();
    skSlot_[0].kind = 0;
    for (int i = 0; i < kSkSlots; ++i)
    {
        SkSlot& s = skSlot_[i];
        if (i >= count)
            s.kind = 4;
        if (i > 0 && s.kind == 0)
            s.kind = 1;
        if (s.faction < 0 || s.faction > 3)
            s.faction = 0;
        if (s.team < 0 || s.team > 4)
            s.team = 0;
        if (s.colour < 0 || s.colour >= kSkPresets)
            s.colour = kDefaultColours[i];
        if (s.spawn < 0 || s.spawn > m.spawnN)
            s.spawn = 0;
    }
    for (int i = 0; i < count; ++i)
        for (int j = i + 1; j < count; ++j)
        {
            if (skSlot_[j].kind == 4 || skSlot_[i].kind == 4)
                continue;
            if (skSlot_[i].spawn > 0 && skSlot_[j].spawn == skSlot_[i].spawn)
                skSlot_[j].spawn = 0;
            while (skSlot_[j].colour == skSlot_[i].colour)
                skSlot_[j].colour = (skSlot_[j].colour + 1) % kSkPresets;
        }
}

void Game::SkSelectMap(int index)
{
    if (index < 0 || index >= skMapCount_)
        return;
    skMap_ = index;
    SkNormalise();
    SkLoadPreview(index);
}

void Game::SkLoadPreview(int index)
{
    if (skPreviewFor_ == index)
        return;
    skPreviewFor_ = index;
    skPreview_.clear();
    skPreviewW_ = skPreviewH_ = 0;
    if (index < 0)
        return;
    char path[192], err[96], name[40];
    snprintf(path, sizeof(path), "%sui.pack", dataDir_);
    PackFile pack;
    if (!pack.Load(path, err, sizeof(err), 256))
        return;
    snprintf(name, sizeof(name), "skp.%.*s", skMaps_[index].dirLen, skMaps_[index].dir);
    const int e = pack.FindEntry(name);
    if (e < 0 || pack.EntryType(e) != PACK_TYPE_PNL8)
        return;
    const uint32_t size = pack.EntrySize(e);
    if (size < 12)
        return;
    std::vector<uint8_t> b(size);
    if (!pack.ReadEntryConst(e, &b[0], size))
        return;
    const int w = PackFile::ReadU16(&b[0]), h = PackFile::ReadU16(&b[2]);
    if (w <= 0 || h <= 0 || 12u + uint32_t(w) * uint32_t(h) != size)
        return;
    skPreview_.assign(b.begin() + 12, b.end());
    skPreviewW_ = w;
    skPreviewH_ = h;
}

// The map preview scaled into a box x box square (centred), with the spawn points: in the lobby coloured by the slot
// that holds it, clickable (the local player takes the spawn).
void Game::SkDrawPreview(FrameBuffer& fb, const InputState& live, int map, int x, int y, int box, bool lobby)
{
    ui_.Panel(fb, "button-pressed", x - 3, y - 3, box + 6, box + 6);
    SkLoadPreview(map);
    const SkMap& m = skMaps_[map];
    int dw = box, dh = box;
    if (skPreviewW_ > 0)
    {
        if (skPreviewW_ >= skPreviewH_)
            dh = skPreviewH_ * box / skPreviewW_;
        else
            dw = skPreviewW_ * box / skPreviewH_;
    }
    const int ox = x + (box - dw) / 2, oy = y + (box - dh) / 2;
    if (skPreviewW_ > 0 && dw <= 256)
    {
        int xs[256];
        for (int i = 0; i < dw; ++i)
            xs[i] = i * skPreviewW_ / dw;
        for (int j = 0; j < dh; ++j)
        {
            const int py = oy + j;
            if (py < 0 || py >= fb.height)
                continue;
            const uint8_t* row = &skPreview_[size_t(j * skPreviewH_ / dh) * skPreviewW_];
            uint8_t* dst = fb.pixels + size_t(py) * fb.width;
            for (int i = 0; i < dw; ++i)
                if (ox + i >= 0 && ox + i < fb.width)
                    dst[ox + i] = row[xs[i]];
        }
    }
    else
        ui_.Text(fb, FONT_SMALL, "No preview", x, y + box / 2 - 6, COLOUR_GREY, ALIGN_CENTER, box);

    const uint8_t black = ui_.Colour(COLOUR_BLACK), white = ui_.Colour(COLOUR_WHITE), grey = ui_.Colour(COLOUR_GREY);
    const int half = 8;
    const int count = SkSlotCount();
    for (int s = 0; s < m.spawnN; ++s)
    {
        const int cx = ox + (m.sx[s] * 2 + 1) * dw / (2 * m.bw), cy = oy + (m.sy[s] * 2 + 1) * dh / (2 * m.bh);
        int owner = -1;
        if (lobby)
            for (int i = 0; i < count; ++i)
                if (skSlot_[i].kind != 4 && skSlot_[i].spawn == s + 1)
                    owner = i;
        const uint8_t fill = owner >= 0 ? PresetColour(fb, skSlot_[owner].colour) : grey;
        FillRect(fb, cx - half, cy - half, 2 * half + 1, 2 * half + 1, black);
        FillRect(fb, cx - half + 1, cy - half + 1, 2 * half - 1, 2 * half - 1, fill);
        char num[4];
        snprintf(num, sizeof(num), "%d", s + 1);
        ui_.Text(fb, FONT_TINY_BOLD, num, cx - half, cy - 5, owner >= 0 && !DarkPreset(skSlot_[owner].colour) ? COLOUR_BLACK : COLOUR_WHITE, ALIGN_CENTER, 2 * half + 1);
        (void)white;
        if (lobby && live.mouseReleased[MOUSE_LEFT] &&
            Inside(live, cx - half, cy - half, 2 * half + 1, 2 * half + 1) &&
            skPressX_ >= cx - half && skPressX_ <= cx + half && skPressY_ >= cy - half && skPressY_ <= cy + half)
        {
            // OpenRA: the local player takes the spawn point; whoever held it gets the player's old one.
            if (owner != 0)
            {
                if (owner > 0)
                    skSlot_[owner].spawn = skSlot_[0].spawn;
                skSlot_[0].spawn = s + 1;
            }
        }
    }
}

// ---- persistence ([skirmish] of openra.ini) ----

void Game::SkLoadPrefs()
{
    std::string text;
    if (!ReadText(settingsPath_, &text))
        return;
    std::map<std::string, std::string> s;
    AmigaSettings::Parse(text, s);
    std::map<std::string, std::string>::const_iterator it = s.find("skirmish.map");
    if (it != s.end())
        for (int i = 0; i < skMapCount_; ++i)
            if (skMaps_[i].available && int(it->second.size()) == skMaps_[i].dirLen &&
                strncmp(it->second.c_str(), skMaps_[i].dir, size_t(skMaps_[i].dirLen)) == 0)
                skMap_ = i;
    for (int i = 0; i < kSkSlots; ++i)
    {
        char key[24];
        snprintf(key, sizeof(key), "skirmish.slot%d", i);
        it = s.find(key);
        int kind, faction, colour, team, spawn;
        if (it != s.end() && sscanf(it->second.c_str(), "%d,%d,%d,%d,%d", &kind, &faction, &colour, &team, &spawn) == 5 &&
            kind >= 0 && kind <= 4 && faction >= 0 && faction <= 3 && colour >= 0 && colour < kSkPresets && team >= 0 &&
            team <= 4 && spawn >= 0)
        {
            skSlot_[i].kind = kind;
            skSlot_[i].faction = faction;
            skSlot_[i].colour = colour;
            skSlot_[i].team = team;
            skSlot_[i].spawn = spawn;
        }
    }
    for (int i = 0; i < kSkOpts; ++i)
    {
        char key[40];
        snprintf(key, sizeof(key), "skirmish.opt_%s", kOptions[i].id);
        it = s.find(key);
        if (it == s.end())
            continue;
        for (int v = 0; v < kOptions[i].n; ++v)
            if (it->second == kOptions[i].values[v])
                skOpt_[i] = v;
    }
}

void Game::SkSavePrefs()
{
    std::string text;
    ReadText(settingsPath_, &text);
    std::vector<std::pair<std::string, std::string> > items;
    if (skMap_ >= 0)
        items.push_back(std::make_pair(std::string("map"), std::string(skMaps_[skMap_].dir, size_t(skMaps_[skMap_].dirLen))));
    for (int i = 0; i < kSkSlots; ++i)
    {
        char key[16], v[48];
        snprintf(key, sizeof(key), "slot%d", i);
        snprintf(v, sizeof(v), "%d,%d,%d,%d,%d", skSlot_[i].kind, skSlot_[i].faction, skSlot_[i].colour, skSlot_[i].team,
                 skSlot_[i].spawn);
        items.push_back(std::make_pair(std::string(key), std::string(v)));
    }
    for (int i = 0; i < kSkOpts; ++i)
        items.push_back(std::make_pair(std::string("opt_") + kOptions[i].id, std::string(kOptions[i].values[skOpt_[i]])));
    for (size_t i = 0; i < items.size(); ++i)
    {
        std::string out;
        if (!AmigaSettings::Rewrite(text, "skirmish", items[i].first, items[i].second, &out))
            return;
        text.swap(out);
    }
    FILE* f = fopen(settingsPath_, "wb");
    if (!f)
        return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

// ---- the setup ----

void Game::SkBuildSetup(SkirmishSetup* setup) const
{
    setup->map.assign(skMaps_[skMap_].dir, size_t(skMaps_[skMap_].dirLen));
    setup->slots.clear();
    setup->options.clear();
    const int count = SkSlotCount();
    for (int i = 0; i < count; ++i)
    {
        const SkSlot& s = skSlot_[i];
        if (s.kind == 4)
            continue;
        SkirmishSlot out;
        out.spawn = s.spawn;
        out.bot = kBotIds[s.kind];
        out.faction = kFactionIds[s.faction];
        out.colour = kPresets[s.colour];
        out.team = s.team;
        setup->slots.push_back(out);
    }
    for (int i = 0; i < kSkOpts; ++i)
        setup->options.push_back(std::make_pair(std::string(kOptions[i].id), std::string(kOptions[i].values[skOpt_[i]])));
    // The AI's combat / support modules (packages B and C of the skirmish AI) are not ported yet and abort the world when they run:
    // until they land the bots play without them (economy and base building only). Remove a module from this list when it is ported
    // (docs/porting-ai-infrastructure.md: `botoff`, the same option the AI fixtures use).
    bool bots = false;
    for (size_t i = 0; i < setup->slots.size(); ++i)
        bots = bots || !setup->slots[i].bot.empty();
    if (bots)
        setup->options.push_back(std::make_pair(std::string("botoff"), std::string("SquadManager+SupportPower+BuildingRepair")));
    // The simulation does not model building next to an ally's buildings (ally build radius): a game with teams needs allybuild off.
    bool teams = false;
    for (size_t i = 0; i < setup->slots.size(); ++i)
        for (size_t j = i + 1; j < setup->slots.size(); ++j)
            teams = teams || (setup->slots[i].team != 0 && setup->slots[i].team == setup->slots[j].team);
    if (teams)
        setup->options.push_back(std::make_pair(std::string("allybuild"), std::string("False")));
}

bool Game::SkStart(FrameBuffer& fb)
{
    SkNormalise();
    SkSavePrefs();
    SkirmishSetup setup;
    SkBuildSetup(&setup);
    setup.seed = int(FsNowSeconds() & 0x7fffffffu); // OpenRA: a random seed per game; here the clock
    status_[0] = 0;
    if (!StartSkirmish(setup, fb))
    {
        snprintf(skMsg_, sizeof(skMsg_), "%s", status_[0] ? status_ : "The skirmish could not be started.");
        return false;
    }
    skMsg_[0] = 0;
    skirmishGame_ = true;
    skOverHidden_ = false;
    return true;
}

void Game::SkEnter()
{
    skMsg_[0] = 0;
    SkNormalise();
    screen_ = SK_LOBBY;
}

// ---- the map chooser ----

void Game::SkirmishMapBrowser(InputState& in, FrameBuffer& fb)
{
    const int x = 10, y = 10, w = kW - 20, h = kH - 20;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, "Choose a Map", x, y + 12, COLOUR_WHITE, ALIGN_CENTER, w);
    if (in.mousePressed[MOUSE_LEFT])
    {
        skPressX_ = in.mouseX;
        skPressY_ = in.mouseY;
    }
    const int lx = x + 15, ly = y + 40, lw = 270, lh = h - 100, rowH = 22;
    ui_.Panel(fb, "button-pressed", lx, ly, lw, lh);
    const int visible = (lh - 8) / rowH;
    int avail = 0, selPos = 0;
    for (int i = 0; i < skMapCount_; ++i)
        if (skMaps_[i].available)
        {
            if (i == skChooserSel_)
                selPos = avail;
            ++avail;
        }
    if (in.keyPressed[KEY_DOWN] && selPos + 1 < avail)
    {
        int k = 0;
        for (int i = 0; i < skMapCount_; ++i)
            if (skMaps_[i].available && k++ == selPos + 1)
                skChooserSel_ = i;
    }
    if (in.keyPressed[KEY_UP] && selPos > 0)
    {
        int k = 0;
        for (int i = 0; i < skMapCount_; ++i)
            if (skMaps_[i].available && k++ == selPos - 1)
                skChooserSel_ = i;
    }
    selPos = 0;
    for (int i = 0, k = 0; i < skMapCount_; ++i)
        if (skMaps_[i].available)
        {
            if (i == skChooserSel_)
                selPos = k;
            ++k;
        }
    if (selPos < skChooserScroll_)
        skChooserScroll_ = selPos;
    if (selPos - skChooserScroll_ >= visible)
        skChooserScroll_ = selPos - visible + 1;
    if (skChooserScroll_ < 0)
        skChooserScroll_ = 0;
    for (int i = 0, k = 0; i < skMapCount_; ++i)
    {
        const SkMap& m = skMaps_[i];
        if (!m.available)
            continue;
        const int row = k++ - skChooserScroll_;
        if (row < 0 || row >= visible)
            continue;
        char title[64], count[8];
        snprintf(title, sizeof(title), "%.*s", m.titleLen, m.title);
        const int ry = ly + 4 + row * rowH;
        if (ui_.Row(fb, in, title, lx + 4, ry, lw - 8, rowH, i == skChooserSel_))
            skChooserSel_ = i;
        snprintf(count, sizeof(count), "%dp", m.players);
        ui_.Text(fb, FONT_SMALL, count, lx + 4, ry + 5, COLOUR_GREY, ALIGN_RIGHT, lw - 16);
    }
    char line[64];
    snprintf(line, sizeof(line), "%d maps  -  Up/Down: select", avail);
    ui_.Text(fb, FONT_TINY, line, lx, ly + lh + 4, COLOUR_GREY);

    // right: preview, title, details
    if (skChooserSel_ >= 0 && skChooserSel_ < skMapCount_)
    {
        const SkMap& m = skMaps_[skChooserSel_];
        const int rx = lx + lw + 20;
        SkDrawPreview(fb, in, skChooserSel_, rx + 6, ly + 6, 200, false);
        char t[64];
        snprintf(t, sizeof(t), "%.*s", m.titleLen, m.title);
        ui_.Text(fb, FONT_MEDIUM_BOLD, t, rx, ly + 222, COLOUR_WHITE);
        snprintf(line, sizeof(line), "Players: %d    Spawn points: %d", m.players, m.spawnN);
        ui_.Text(fb, FONT_REGULAR, line, rx, ly + 246, COLOUR_WHITE);
        snprintf(line, sizeof(line), "Size: %d x %d", m.bw, m.bh);
        ui_.Text(fb, FONT_REGULAR, line, rx, ly + 266, COLOUR_GREY);
    }
    const int by = y + h - 45;
    if (ui_.Button(fb, in, ui_.Str("button-back", "Back"), x + w - 15 - 200, by, 95, 30) || in.keyPressed[KEY_ESCAPE])
        screen_ = SK_LOBBY;
    if (ui_.Button(fb, in, "Select", x + w - 15 - 95, by, 95, 30, avail > 0, true) ||
        (in.keyPressed[KEY_RETURN] && avail > 0))
    {
        SkSelectMap(skChooserSel_);
        screen_ = SK_LOBBY;
    }
}

// ---- the lobby ----

bool Game::SkDropdown(FrameBuffer& fb, const InputState& in, int id, int x, int y, int w, int h, const char* label)
{
    const bool open = skDrop_ == id;
    if (ui_.Button(fb, in, label, x, y, w, h, true, open))
    {
        skDrop_ = open ? -1 : id;
        skPop_.id = id;
        skPop_.fresh = true;
    }
    DrawArrow(fb, x + w - 10, y, h, ui_.Colour(COLOUR_WHITE));
    return skDrop_ == id;
}

void Game::SkirmishLobby(InputState& in, FrameBuffer& fb)
{
    ++skFrame_;
    if (skMap_ < 0)
    {
        screen_ = SINGLEPLAYER;
        return;
    }
    if (in.mousePressed[MOUSE_LEFT])
    {
        skPressX_ = in.mouseX;
        skPressY_ = in.mouseY;
    }
    const int x = 10, y = 10, w = kW - 20, h = kH - 20;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("button-singleplayer-menu-skirmish", "Skirmish"), x, y + 12, COLOUR_WHITE, ALIGN_CENTER, w);

    // While a dropdown list is open it owns the mouse: the widgets below see a pointer that is nowhere.
    InputState dead;
    const InputState* wi = &in;
    if (skDrop_ >= 0)
    {
        dead = in;
        dead.mouseX = dead.mouseY = -1000;
        for (int b = 0; b < MOUSE_COUNT; ++b)
            dead.mouseDown[b] = dead.mousePressed[b] = dead.mouseReleased[b] = false;
        for (int k = 0; k < KEY_COUNT; ++k)
            dead.keyPressed[k] = false;
        dead.textCount = 0;
        wi = &dead;
    }
    const InputState& win = *wi;

    const SkMap& map = skMaps_[skMap_];
    const int count = SkSlotCount();

    // left: the map
    const int px = x + 20, py = y + 44, box = 190;
    SkDrawPreview(fb, win, skMap_, px, py, box, true);
    char t[80];
    snprintf(t, sizeof(t), "%.*s", map.titleLen, map.title);
    ui_.Text(fb, FONT_MEDIUM_BOLD, t, px - 6, py + box + 12, COLOUR_WHITE, ALIGN_CENTER, box + 12);
    snprintf(t, sizeof(t), "%d players, %d spawn points", map.players, map.spawnN);
    ui_.Text(fb, FONT_SMALL, t, px - 6, py + box + 34, COLOUR_GREY, ALIGN_CENTER, box + 12);
    int avail = 0;
    for (int i = 0; i < skMapCount_; ++i)
        avail += skMaps_[i].available ? 1 : 0;
    if (ui_.Button(fb, win, "Change Map", px, py + box + 56, box, 28, avail > 1))
    {
        skChooserSel_ = skMap_;
        screen_ = SK_MAPS;
    }

    // right: the slots
    const int sx = x + 240, sy = y + 44;
    const int cName = 0, cFaction = 104, cColour = 208, cTeam = 246, cSpawn = 294;
    ui_.Text(fb, FONT_SMALL, "Player", sx + cName + 6, sy, COLOUR_YELLOW);
    ui_.Text(fb, FONT_SMALL, "Faction", sx + cFaction + 6, sy, COLOUR_YELLOW);
    ui_.Text(fb, FONT_SMALL, "Colour", sx + cColour, sy, COLOUR_YELLOW);
    ui_.Text(fb, FONT_SMALL, "Team", sx + cTeam + 4, sy, COLOUR_YELLOW);
    ui_.Text(fb, FONT_SMALL, "Spawn", sx + cSpawn + 6, sy, COLOUR_YELLOW);
    const int rowH = 28, rowStep = 34;
    unsigned usedSpawn = 0, usedColour = 0;
    for (int i = 0; i < count; ++i)
        if (skSlot_[i].kind != 4)
        {
            if (skSlot_[i].spawn > 0)
                usedSpawn |= 1u << skSlot_[i].spawn;
            usedColour |= 1u << skSlot_[i].colour;
        }
    for (int i = 0; i < kSkSlots; ++i)
    {
        const int ry = sy + 20 + i * rowStep;
        SkSlot& s = skSlot_[i];
        if (i >= count)
        {
            ui_.Panel(fb, "button-disabled", sx + cName, ry, 100, rowH);
            ui_.Text(fb, FONT_REGULAR, "Not on this map", sx + cName + 6, ry + 7, COLOUR_GREY, ALIGN_LEFT, 0);
            continue;
        }
        // type
        if (i == 0)
        {
            ui_.Panel(fb, "button-pressed", sx + cName, ry, 100, rowH);
            ui_.Text(fb, FONT_BOLD, "You", sx + cName, ry + 7, COLOUR_WHITE, ALIGN_CENTER, 100);
        }
        else if (SkDropdown(fb, win, 100 + i * 10 + kFieldKind, sx + cName, ry, 100, rowH, kKindNames[s.kind]))
        {
            SkPopup& p = skPop_;
            p.kind = 0;
            p.x = sx + cName;
            p.y = ry + rowH;
            p.w = 100;
            p.n = 4;
            p.sel = s.kind - 1;
            p.disabled = 0;
            for (int k = 0; k < 4; ++k)
                p.items[k] = kKindNames[k + 1];
        }
        const bool closed = s.kind == 4;
        if (closed)
        {
            ui_.Panel(fb, "button-disabled", sx + cFaction, ry, 100, rowH);
            ui_.Panel(fb, "button-disabled", sx + cColour, ry, 34, rowH);
            ui_.Panel(fb, "button-disabled", sx + cTeam, ry, 44, rowH);
            ui_.Panel(fb, "button-disabled", sx + cSpawn, ry, 70, rowH);
            continue;
        }
        // faction
        if (SkDropdown(fb, win, 100 + i * 10 + kFieldFaction, sx + cFaction, ry, 100, rowH, kFactionNames[s.faction]))
        {
            SkPopup& p = skPop_;
            p.kind = 0;
            p.x = sx + cFaction;
            p.y = ry + rowH;
            p.w = 100;
            p.n = 4;
            p.sel = s.faction;
            p.disabled = 0;
            for (int k = 0; k < 4; ++k)
                p.items[k] = kFactionNames[k];
        }
        // colour: the button is the swatch
        {
            const int id = 100 + i * 10 + kFieldColour;
            const bool open = skDrop_ == id;
            if (ui_.Button(fb, win, "", sx + cColour, ry, 34, rowH, true, open))
            {
                skDrop_ = open ? -1 : id;
                skPop_.id = id;
                skPop_.fresh = true;
            }
            FillRect(fb, sx + cColour + 5, ry + 5, 24, rowH - 10, ui_.Colour(COLOUR_BLACK));
            FillRect(fb, sx + cColour + 6, ry + 6, 22, rowH - 12, PresetColour(fb, s.colour));
            if (skDrop_ == id)
            {
                SkPopup& p = skPop_;
                p.kind = 1;
                p.x = sx + cColour - 30;
                p.y = ry + rowH;
                p.w = 4 * 26 + 8;
                p.n = kSkPresets;
                p.sel = s.colour;
                p.disabled = usedColour & ~(1u << s.colour);
            }
        }
        // team
        if (SkDropdown(fb, win, 100 + i * 10 + kFieldTeam, sx + cTeam, ry, 44, rowH, kTeamNames[s.team]))
        {
            SkPopup& p = skPop_;
            p.kind = 0;
            p.x = sx + cTeam;
            p.y = ry + rowH;
            p.w = 44;
            p.n = 5;
            p.sel = s.team;
            p.disabled = 0;
            for (int k = 0; k < 5; ++k)
                p.items[k] = kTeamNames[k];
        }
        // spawn
        if (SkDropdown(fb, win, 100 + i * 10 + kFieldSpawn, sx + cSpawn, ry, 70, rowH, kNum[s.spawn]))
        {
            SkPopup& p = skPop_;
            p.kind = 0;
            p.x = sx + cSpawn;
            p.y = ry + rowH;
            p.w = 70;
            p.n = map.spawnN + 1;
            p.sel = s.spawn;
            p.disabled = usedSpawn & ~(s.spawn > 0 ? 1u << s.spawn : 0u); // bit k = spawn k is taken (item 0 = random)
            for (int k = 0; k <= map.spawnN; ++k)
                p.items[k] = kNum[k];
        }
    }

    // right: the options
    const int oy = sy + 20 + kSkSlots * rowStep + 10;
    ui_.Text(fb, FONT_BOLD, "Options", sx, oy, COLOUR_YELLOW);
    for (int i = 0; i < kSkOpts; ++i)
    {
        const SkOption& o = kOptions[i];
        if (!o.check)
        {
            const int ry = oy + 24 + i * 32;
            ui_.Text(fb, FONT_REGULAR, o.label, sx + 6, ry + 6, COLOUR_WHITE);
            if (SkDropdown(fb, win, 200 + i, sx + 112, ry, 124, 26, o.names[skOpt_[i]]))
            {
                SkPopup& p = skPop_;
                p.kind = 0;
                p.x = sx + 112;
                p.y = ry + 26;
                p.w = 124;
                p.n = o.n;
                p.sel = skOpt_[i];
                p.disabled = 0;
                for (int k = 0; k < o.n; ++k)
                    p.items[k] = o.names[k];
            }
        }
        else
        {
            const int ry = oy + 24 + (i - 4) * 32;
            bool v = skOpt_[i] == 0;
            ui_.Checkbox(fb, win, o.label, sx + 250, ry + 3, 120, 20, &v);
            skOpt_[i] = v ? 0 : 1;
        }
    }

    // bottom
    const int by = y + h - 45;
    int bots = 0;
    for (int i = 1; i < count; ++i)
        bots += skSlot_[i].kind >= 1 && skSlot_[i].kind <= 3 ? 1 : 0;
    if (skMsg_[0])
        ui_.Text(fb, FONT_SMALL, skMsg_, x + 20, by - 24, COLOUR_YELLOW);
    else if (bots == 0)
        ui_.Text(fb, FONT_SMALL, "Add at least one AI opponent to start.", x + 20, by - 24, COLOUR_GREY);
    if (ui_.Button(fb, win, ui_.Str("button-back", "Back"), x + 20, by, 120, 30) ||
        (skDrop_ < 0 && in.keyPressed[KEY_ESCAPE]))
    {
        SkNormalise();
        SkSavePrefs();
        screen_ = SINGLEPLAYER;
    }
    if (ui_.Button(fb, win, "Start", x + w - 20 - 140, by, 140, 30, bots > 0, true))
    {
        skMsg_[0] = 0;
        if (SkStart(fb))
        {
            screen_ = PLAYING;
            return;
        }
    }

    // the open dropdown list, over everything
    if (skDrop_ >= 0 && skPop_.id == skDrop_)
    {
        SkPopup& p = skPop_;
        const bool grid = p.kind == 1;
        const int itemH = 22, cell = 26;
        const int pw = grid ? p.w : p.w;
        const int ph = grid ? 4 * cell + 8 : p.n * itemH + 6;
        int popY = p.y;
        if (popY + ph > kH - 10)
            popY = p.y - ph - 28;
        int popX = p.x;
        if (popX + pw > kW - 10)
            popX = kW - 10 - pw;
        ui_.Panel(fb, "button-pressed", popX - 2, popY - 2, pw + 4, ph + 4);
        FrameRect(fb, popX - 3, popY - 3, pw + 6, ph + 6, ui_.Colour(COLOUR_GREY));
        int hit = -1;
        if (grid)
        {
            for (int k = 0; k < p.n; ++k)
            {
                const int cx = popX + 4 + (k % 4) * cell, cy = popY + 4 + (k / 4) * cell;
                const bool off = (p.disabled >> k & 1u) != 0;
                FillRect(fb, cx, cy, cell - 2, cell - 2, ui_.Colour(k == p.sel ? COLOUR_WHITE : COLOUR_BLACK));
                FillRect(fb, cx + 2, cy + 2, cell - 6, cell - 6, PresetColour(fb, k));
                if (off)
                    for (int d = 2; d < cell - 4; ++d) // crossed out: another player has it
                    {
                        FillRect(fb, cx + d, cy + d, 1, 1, ui_.Colour(COLOUR_BLACK));
                        FillRect(fb, cx + cell - 3 - d, cy + d, 1, 1, ui_.Colour(COLOUR_BLACK));
                    }
                if (!off && Inside(in, cx, cy, cell - 2, cell - 2))
                {
                    FrameRect(fb, cx - 1, cy - 1, cell, cell, ui_.Colour(COLOUR_YELLOW));
                    hit = k;
                }
                else if (off && Inside(in, cx, cy, cell - 2, cell - 2))
                    hit = -2;
            }
        }
        else
        {
            for (int k = 0; k < p.n; ++k)
            {
                const int cy = popY + 3 + k * itemH;
                const bool off = (p.disabled >> k & 1u) != 0;
                const bool over = Inside(in, popX, cy, pw, itemH);
                if (k == p.sel || (over && !off))
                    ui_.Panel(fb, k == p.sel ? "button-highlighted" : "button-hover", popX, cy, pw, itemH);
                ui_.Text(fb, FONT_REGULAR, p.items[k], popX + 6, cy + 4, off ? COLOUR_GREY : COLOUR_WHITE);
                if (over)
                    hit = off ? -2 : k;
            }
        }
        if (p.fresh)
            p.fresh = false;
        else if (in.mouseReleased[MOUSE_LEFT])
        {
            if (hit >= 0)
            {
                const int id = p.id;
                if (id >= 200)
                    skOpt_[id - 200] = hit;
                else
                {
                    SkSlot& s = skSlot_[(id - 100) / 10];
                    switch ((id - 100) % 10)
                    {
                        case kFieldKind: s.kind = hit + 1; break;
                        case kFieldFaction: s.faction = hit; break;
                        case kFieldColour: s.colour = hit; break;
                        case kFieldTeam: s.team = hit; break;
                        case kFieldSpawn: s.spawn = hit; break;
                    }
                }
                SkNormalise();
                skDrop_ = -1;
            }
            else if (hit == -1 && !Inside(in, popX, popY, pw, ph))
                skDrop_ = -1;
        }
        if (in.keyPressed[KEY_ESCAPE])
            skDrop_ = -1;
    }
}

// The conquest result: after OpenRA's GameOverDelay (shortcut 38 ticks, as DrawScriptUi) a panel with Victory / Defeat,
// the cheap stats (map, duration, opponents) and the way back to the lobby; "Continue" keeps playing / watching.
void Game::SkirmishGameOver(InputState& in, FrameBuffer& fb)
{
    const int result = SkirmishResult();
    if (result == 0 || screen_ != PLAYING)
        return;
    if (resultTick_ < 0)
    {
        resultTick_ = simTick_;
        LogLine("skirmish: %s at tick %ld", result == 1 ? "Victory" : "Defeat", simTick_);
        music_.GameOver();
    }
    if (skOverHidden_ || simTick_ - resultTick_ < 38)
        return;
    const int w = 320, h = 210, x = (kMapViewW - w) / 2, py = (kH - h) / 2;
    ui_.Panel(fb, "dialog", x, py, w, h);
    ui_.Text(fb, FONT_BIG_BOLD, result == 1 ? "Victory" : "Defeat", x, py + 18, result == 1 ? COLOUR_WHITE : COLOUR_RED,
             ALIGN_CENTER, w);
    char line[96];
    {
        // the map being played (skSetup_: a loaded save has not been through the lobby)
        snprintf(line, sizeof(line), "%.60s", skSetup_.map.c_str());
        for (int m = 0; m < skMapCount_; ++m)
            if (skMaps_[m].dirLen == int(skSetup_.map.size()) && strncmp(skMaps_[m].dir, skSetup_.map.c_str(), size_t(skMaps_[m].dirLen)) == 0)
                snprintf(line, sizeof(line), "%.*s", skMaps_[m].titleLen, skMaps_[m].title);
        ui_.Text(fb, FONT_MEDIUM_BOLD, line, x, py + 62, COLOUR_YELLOW, ALIGN_CENTER, w);
    }
    const long secs = simTick_ / 25;
    snprintf(line, sizeof(line), "Game time: %ld:%02ld", secs / 60, secs % 60);
    ui_.Text(fb, FONT_REGULAR, line, x, py + 90, COLOUR_WHITE, ALIGN_CENTER, w);
    const int opponents = int(skSetup_.slots.size()) - 1;
    snprintf(line, sizeof(line), "Opponents: %d", opponents);
    ui_.Text(fb, FONT_REGULAR, line, x, py + 110, COLOUR_WHITE, ALIGN_CENTER, w);
    if (ui_.Button(fb, in, "Back to Lobby", x + 15, py + h - 46, 140, 30, true, true))
    {
        screen_ = SK_LOBBY;
        skirmishGame_ = false;
    }
    if (ui_.Button(fb, in, "Continue", x + w - 15 - 140, py + h - 46, 140, 30))
        skOverHidden_ = true;
}

} // namespace openra_port
