// game/game.cpp -- see game.h.
#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <string>

#include "../engine/log.h"
#include "../engine/settings_ini.h"

namespace openra_port {

namespace {

const int kW = LiveScene::kViewW;
const int kH = LiveScene::kViewH;

bool ReadFile(const char* path, std::string* out)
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

bool FileExists(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

int IntSetting(const std::map<std::string, std::string>& s, const char* key, int lo, int hi, int fallback)
{
    std::map<std::string, std::string>::const_iterator it = s.find(key);
    if (it == s.end())
        return fallback;
    const int v = atoi(it->second.c_str());
    return v < lo || v > hi ? fallback : v;
}

const char* const kSpeedNames[3] = { "Slow", "Normal", "Fast" };
const char* const kDifficultyKeys[3] = { "options-difficulty.easy", "options-difficulty.normal",
                                         "options-difficulty.hard" };
const char* const kDifficultyNames[3] = { "Easy", "Normal", "Hard" };

} // namespace

void GameSettings::Load(const char* path)
{
    std::string text;
    if (!ReadFile(path, &text))
        return;
    std::map<std::string, std::string> s;
    AmigaSettings::Parse(text, s);
    edgeScroll = IntSetting(s, "input.edgescroll", 0, 1, edgeScroll) != 0;
    scrollSpeed = IntSetting(s, "input.scrollspeed", 0, 2, scrollSpeed);
    dragScroll = IntSetting(s, "input.dragscroll", 0, 1, dragScroll) != 0;
    difficulty = IntSetting(s, "game.difficulty", 0, 2, difficulty);
}

bool GameSettings::Save(const char* path) const
{
    std::string text;
    ReadFile(path, &text);
    const struct { const char* section; const char* key; int value; } items[] = {
        { "input", "edgescroll", edgeScroll }, { "input", "scrollspeed", scrollSpeed },
        { "input", "dragscroll", dragScroll }, { "game", "difficulty", difficulty },
    };
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); ++i)
    {
        char value[16];
        snprintf(value, sizeof(value), "%d", items[i].value);
        std::string out;
        if (!AmigaSettings::Rewrite(text, items[i].section, items[i].key, value, &out))
            return false;
        text.swap(out);
    }
    FILE* f = fopen(path, "wb");
    if (!f)
        return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return fclose(f) == 0 && ok;
}

ScrollSettings GameSettings::Scroll() const
{
    ScrollSettings s;
    static const int kEdge[3] = { 5, 10, 18 };
    static const int kKeys[3] = { 4, 8, 14 };
    s.edgeScroll = edgeScroll;
    s.edgeStep = kEdge[scrollSpeed];
    s.keyStep = kKeys[scrollSpeed];
    if (!dragScroll)
        s.dragDeadzone = 1 << 20; // never leaves the deadzone
    return s;
}

Game::Game()
    : mission_(NULL), screen_(MAIN), missionCount_(0), selected_(0), listScroll_(0), quit_(false)
{
    dataDir_[0] = settingsPath_[0] = status_[0] = 0;
}

Game::~Game()
{
    delete mission_;
}

void Game::PackPath(int index, char* out, size_t outLen) const
{
    const Mission& m = missions_[index];
    snprintf(out, outLen, "%s%.*s.pack", dataDir_, m.dirLen, m.dir);
}

bool Game::Init(const char* dataDir, const char* settingsPath, FrameBuffer& fb, char* err, size_t errLen)
{
    snprintf(dataDir_, sizeof(dataDir_), "%s", dataDir);
    snprintf(settingsPath_, sizeof(settingsPath_), "%s", settingsPath);
    settings_.Load(settingsPath_);

    char path[192];
    snprintf(path, sizeof(path), "%sui.pack", dataDir_);
    if (!ui_.Load(path, err, errLen))
        return false;

    // The campaigns, as ui.pack lists them: "mission.<n>" = dir|title|campaign.
    int first = -1;
    for (missionCount_ = 0; missionCount_ < kMaxMissions; ++missionCount_)
    {
        char key[24];
        snprintf(key, sizeof(key), "mission.%d", missionCount_);
        const char* v = ui_.Str(key, NULL);
        if (!v)
            break;
        Mission& m = missions_[missionCount_];
        const char* bar1 = strchr(v, '|');
        const char* bar2 = bar1 ? strchr(bar1 + 1, '|') : NULL;
        if (!bar2)
        {
            snprintf(err, errLen, "ui pack: bad %s", key);
            return false;
        }
        m.dir = v;
        m.dirLen = int(bar1 - v);
        m.title = bar1 + 1;
        m.titleLen = int(bar2 - bar1 - 1);
        m.campaign = bar2 + 1;
        m.campaignLen = int(strlen(bar2 + 1));
        PackPath(missionCount_, path, sizeof(path));
        m.available = FileExists(path);
        if (m.available && first < 0)
            first = missionCount_;
    }
    if (first < 0)
    {
        snprintf(err, errLen, "no mission pack in %s", dataDir_);
        return false;
    }

    // The first playable map is the menu background (OpenRA's shellmap); its palette stays in fb.
    selected_ = first;
    PackPath(first, path, sizeof(path));
    if (!background_.Load(path, fb, err, errLen))
        return false;
    ui_.SetPalette(fb);
    LogLine("game: %d campaign missions, background %.*s", missionCount_, missions_[first].dirLen,
            missions_[first].dir);
    return true;
}

bool Game::StartMission(int index, FrameBuffer& fb)
{
    char path[192], err[128];
    PackPath(index, path, sizeof(path));
    delete mission_;
    mission_ = new LiveScene();
    // Installs the mission's palette (its player colour banks) in fb; the base slots, which the
    // menus and the background use, are the same in every mission pack.
    if (!mission_->Load(path, fb, err, sizeof(err)))
    {
        snprintf(status_, sizeof(status_), "%.90s", err);
        LogLine("game: mission %s: %s", path, err);
        delete mission_;
        mission_ = NULL;
        return false;
    }
    ui_.SetPalette(fb);
    camera_.x = 100;
    camera_.y = 50;
    status_[0] = 0;
    LogLine("game: mission %.*s started (difficulty %d)", missions_[index].dirLen, missions_[index].dir,
            settings_.difficulty);
    return true;
}

bool Game::Frame(InputState& in, FrameBuffer& fb, uint32_t frame)
{
    ui_.Begin(in);
    // A key or click acts on the screen shown when the frame began: one Esc must not both
    // open and close the pause menu.
    const Screen shown = screen_;
    if (shown == PLAYING || shown == PAUSE)
        Playing(in, fb, frame);
    else
        background_.DrawFrame(fb, frame); // the shellmap

    switch (shown)
    {
        case MAIN: MainMenu(in, fb); break;
        case SINGLEPLAYER: SingleplayerMenu(in, fb); break;
        case MISSIONS: MissionBrowser(in, fb); break;
        case SETTINGS: SettingsMenu(in, fb); break;
        case PAUSE: PauseMenu(in, fb); break;
        case PLAYING: break;
    }
    // The pointer last: the map's own while playing, the default arrow in the menus.
    if (in.mouseSeen)
    {
        const bool play = screen_ == PLAYING && mission_;
        (play ? mission_ : &background_)->Cursors().Draw(fb, play ? camera_.cursor : int(CURSOR_DEFAULT),
                                                       frame / 2, in.mouseX, in.mouseY);
    }
    return !quit_;
}

void Game::MainMenu(InputState& in, FrameBuffer& fb)
{
    const int w = 200, h = 320, x = (kW - w) / 2, y = (kH - h) / 2, bx = x + (w - 140) / 2;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("label-main-menu-title", "OpenRA"), x, y + 21, COLOUR_WHITE, ALIGN_CENTER, w);
    if (ui_.Button(fb, in, ui_.Str("label-singleplayer-title", "Singleplayer"), bx, y + 60, 140, 30))
        screen_ = SINGLEPLAYER;
    ui_.Button(fb, in, ui_.Str("label-multiplayer-title", "Multiplayer"), bx, y + 100, 140, 30, false);
    if (ui_.Button(fb, in, ui_.Str("button-settings-title", "Settings"), bx, y + 140, 140, 30))
        screen_ = SETTINGS;
    ui_.Button(fb, in, ui_.Str("button-extras-title", "Extras"), bx, y + 180, 140, 30, false);
    if (ui_.Button(fb, in, ui_.Str("button-quit", "Quit"), bx, y + 260, 140, 30) || in.keyPressed[KEY_ESCAPE])
        quit_ = true;
}

void Game::SingleplayerMenu(InputState& in, FrameBuffer& fb)
{
    const int w = 200, h = 200, x = (kW - w) / 2, y = (kH - h) / 2, bx = x + (w - 140) / 2;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("label-singleplayer-title", "Singleplayer"), x, y + 21, COLOUR_WHITE,
             ALIGN_CENTER, w);
    if (ui_.Button(fb, in, ui_.Str("label-missions-title", "Missions"), bx, y + 60, 140, 30))
        screen_ = MISSIONS;
    ui_.Button(fb, in, ui_.Str("button-singleplayer-menu-skirmish", "Skirmish"), bx, y + 100, 140, 30, false);
    if (ui_.Button(fb, in, ui_.Str("button-back", "Back"), bx, y + 150, 140, 30) || in.keyPressed[KEY_ESCAPE])
        screen_ = MAIN;
}

void Game::MissionBrowser(InputState& in, FrameBuffer& fb)
{
    const int x = 10, y = 10, w = kW - 20, h = kH - 20;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("label-missions-title", "Missions"), x, y + 12, COLOUR_WHITE, ALIGN_CENTER, w);

    // Left: the campaigns (missions.yaml order), scrolled with the arrow keys.
    const int lx = x + 15, ly = y + 40, lw = 200, lh = h - 100, rowH = 20;
    ui_.Panel(fb, "button-pressed", lx, ly, lw, lh);
    const int visible = (lh - 8) / rowH;
    int rows = 0;
    for (int i = 0; i < missionCount_; ++i)
        rows += 1 + (i == 0 || strncmp(missions_[i].campaign, missions_[i - 1].campaign,
                                       size_t(missions_[i].campaignLen)) != 0);
    if (in.keyPressed[KEY_DOWN] && listScroll_ + visible < rows)
        ++listScroll_;
    if (in.keyPressed[KEY_UP] && listScroll_ > 0)
        --listScroll_;
    int row = 0;
    for (int i = 0; i < missionCount_; ++i)
    {
        const Mission& m = missions_[i];
        const bool header = i == 0 || strncmp(m.campaign, missions_[i - 1].campaign, size_t(m.campaignLen)) != 0;
        if (header)
        {
            const int ry = ly + 4 + (row - listScroll_) * rowH;
            if (row >= listScroll_ && row < listScroll_ + visible)
                ui_.Text(fb, FONT_BOLD, m.campaign, lx + 6, ry + 3, COLOUR_YELLOW, ALIGN_LEFT, 0, m.campaignLen);
            ++row;
        }
        const int ry = ly + 4 + (row - listScroll_) * rowH;
        if (row >= listScroll_ && row < listScroll_ + visible)
        {
            char title[64];
            snprintf(title, sizeof(title), "%.*s", m.titleLen, m.title);
            if (ui_.Row(fb, in, title, lx + 4, ry, lw - 8, rowH, i == selected_, m.available))
                selected_ = i;
        }
        ++row;
    }
    ui_.Text(fb, FONT_TINY, "Up/Down: scroll", lx, ly + lh + 4, COLOUR_GREY);

    // Right: title and briefing of the selection, difficulty, play.
    const Mission& m = missions_[selected_];
    const int rx = lx + lw + 15, rw = x + w - 15 - rx;
    char title[64], key[64];
    snprintf(title, sizeof(title), "%.*s", m.titleLen, m.title);
    ui_.Text(fb, FONT_MEDIUM_BOLD, title, rx, ly, COLOUR_WHITE);
    ui_.Panel(fb, "button-pressed", rx, ly + 28, rw, lh - 28);
    snprintf(key, sizeof(key), "briefing.%.*s", m.dirLen, m.dir);
    ui_.WrappedText(fb, FONT_REGULAR, ui_.Str(key, ""), rx + 8, ly + 34, rw - 16, COLOUR_WHITE, ly + 30,
                    ly + lh - 4);

    const int by = y + h - 45;
    ui_.Text(fb, FONT_REGULAR, ui_.Str("dropdown-missionbrowser-difficulty.label", "Difficulty:"), rx, by + 6,
             COLOUR_WHITE);
    const char* diff = ui_.Str(kDifficultyKeys[settings_.difficulty], kDifficultyNames[settings_.difficulty]);
    if (ui_.Button(fb, in, diff, rx + 72, by, 100, 30))
        settings_.difficulty = (settings_.difficulty + 1) % 3;
    if (ui_.Button(fb, in, ui_.Str("button-back", "Back"), x + w - 15 - 200, by, 95, 30) ||
        in.keyPressed[KEY_ESCAPE])
    {
        settings_.Save(settingsPath_);
        screen_ = SINGLEPLAYER;
    }
    if (ui_.Button(fb, in, ui_.Str("button-missionbrowser-panel-play", "Play"), x + w - 15 - 95, by, 95, 30,
                   m.available, true))
    {
        settings_.Save(settingsPath_);
        if (StartMission(selected_, fb))
            screen_ = PLAYING;
    }
    if (status_[0])
        ui_.Text(fb, FONT_SMALL, status_, lx, y + h - 20, COLOUR_YELLOW);
}

void Game::SettingsMenu(InputState& in, FrameBuffer& fb)
{
    const int w = 380, h = 240, x = (kW - w) / 2, y = (kH - h) / 2;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("button-settings-title", "Settings"), x, y + 15, COLOUR_WHITE, ALIGN_CENTER, w);
    ui_.Text(fb, FONT_BOLD, ui_.Str("label-input-section-header", "Input"), x + 25, y + 45, COLOUR_YELLOW);
    ui_.Checkbox(fb, in, ui_.Str("checkbox-edgescroll-container", "Screen Edge Panning"), x + 25, y + 70, 300, 20,
                 &settings_.edgeScroll);
    ui_.Checkbox(fb, in, "Right-Drag Panning", x + 25, y + 100, 300, 20, &settings_.dragScroll);
    ui_.Text(fb, FONT_REGULAR, "Scroll Speed:", x + 25, y + 136, COLOUR_WHITE);
    if (ui_.Button(fb, in, kSpeedNames[settings_.scrollSpeed], x + 150, y + 130, 110, 28))
        settings_.scrollSpeed = (settings_.scrollSpeed + 1) % 3;
    if (ui_.Button(fb, in, ui_.Str("button-back", "Back"), x + (w - 140) / 2, y + h - 50, 140, 30) ||
        in.keyPressed[KEY_ESCAPE])
    {
        if (!settings_.Save(settingsPath_))
            LogLine("game: could not save %s", settingsPath_);
        screen_ = MAIN;
    }
}

void Game::Playing(InputState& in, FrameBuffer& fb, uint32_t frame)
{
    if (screen_ == PLAYING)
    {
        if (in.keyPressed[KEY_ESCAPE])
            screen_ = PAUSE;
        else
            camera_.Update(in, mission_->WorldW(), mission_->WorldH(), kW, kH, settings_.Scroll());
    }
    mission_->DrawAt(fb, camera_.x, camera_.y);
}

void Game::PauseMenu(InputState& in, FrameBuffer& fb)
{
    const int w = 200, h = 170, x = (kW - w) / 2, y = (kH - h) / 2, bx = x + (w - 140) / 2;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("label-menu-buttons-title", "Options"), x, y + 18, COLOUR_WHITE, ALIGN_CENTER, w);
    if (ui_.Button(fb, in, "Resume", bx, y + 55, 140, 30) || in.keyPressed[KEY_ESCAPE])
        screen_ = PLAYING;
    if (ui_.Button(fb, in, "Abort Mission", bx, y + 100, 140, 30))
        screen_ = MISSIONS;
}

} // namespace openra_port
