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

static std::vector<std::string> g_bankNames;

void SetPlayerBanks(const std::vector<std::string>& names)
{
    g_bankNames = names;
}

int PlayerBankOf(const std::string& playerName)
{
    for (size_t b = 0; b < g_bankNames.size(); ++b)
        if (g_bankNames[b] == playerName)
            return int(b);
    return -1;
}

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
    sound = IntSetting(s, "audio.enabled", 0, 1, sound) != 0;
    std::map<std::string, std::string>::const_iterator m = s.find("audio.ahi_mode");
    if (m != s.end())
        ahiMode = uint32_t(strtoul(m->second.c_str(), NULL, 0));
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
    : mission_(NULL), world_(NULL), simTick_(0), pressX_(0), pressY_(0), rightX_(0), rightY_(0), screen_(MAIN), missionCount_(0), selected_(0), listScroll_(0), quit_(false)
{
    cameraSeen_ = 0;
    frozenRec_ = NULL; // gaps-ui
    frozenRecX_ = frozenRecY_ = 0;
    radarW_ = radarH_ = 0;
    replayPath_[0] = 0;
    speechSeen_ = 0;
    resultTick_ = -1;
    concreteTiles_ = 0;
    spiceVariants_ = spiceFrames_ = 0;
    displayCash_ = 0;
    fullShroudBlack_ = false;
    localIndex_ = -1;
    darkLutGen_ = 0xffffffffu;
    shroudVariants_ = shroudPerVariant_ = 0;
    productionTab_ = 0;
    memset(barColour_, 0, sizeof(barColour_));
    barCacheGen_ = 0xffffffffu;
    dataDir_[0] = settingsPath_[0] = status_[0] = 0;
}

Game::~Game()
{
    delete world_;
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
    AudioPrefsLoad(); // music+settings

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
    SkInit(); // skirmish-ui: the skirmish map list and the saved lobby
    return true;
}

bool Game::StartMissionByDir(const char* dir, FrameBuffer& fb)
{
    for (int i = 0; i < missionCount_; ++i)
        if (int(strlen(dir)) == missions_[i].dirLen && strncmp(dir, missions_[i].dir, size_t(missions_[i].dirLen)) == 0)
        {
            selected_ = i;
            if (!StartMission(i, fb))
                return false;
            screen_ = PLAYING;
            return true;
        }
    LogLine("game: no mission %s", dir);
    return false;
}

// The per-game art, sounds and caches of a world that is loaded (StartMission, StartSkirmish): everything the screens draw with.
// False with status_ set when a required entry is missing; the caller drops the world.
bool Game::LoadGameArt(const PackFile& pack)
{
    unitSelected_.assign(world_->Actors().size(), false);
    localIndex_ = world_->PlayerIndex(localPlayer_.c_str());
    if (localIndex_ >= 0)
        UpdateShroudEdges(true);
    if (!LoadSpiceArt(pack))
    {
        snprintf(status_, sizeof(status_), "mission pack: spice art missing or unreadable");
        LogLine("game: %s", status_);
        return false;
    }
    UpdateSpice(true);
    effects_.clear();
    wasInWorld_.clear();
    if (!LoadRadar(pack))
        LogLine("game: radar data missing; the radar shows the insignia only");
    if (!LoadDeathArt(pack))
        LogLine("game: death art unreadable; deaths are not animated");
    if (!LoadBibArt(pack))
    {
        bibArt_.clear(); // all or nothing
        LogLine("game: bib art unreadable; buildings are drawn without bibs");
    }
    if (!LoadOverlayArt(pack))
    {
        overlayArt_.clear();
        LogLine("game: overlay art unreadable; buildings are drawn without their overlays");
    }
    if (!LoadBuildingArt(pack)) // package A
    {
        bldArt_.clear();
        bld_.clear();
        LogLine("game: building art unreadable; buildings are drawn without make / damaged art");
    }
    if (!LoadUnitArt(pack)) // package C
    {
        unitArt_.clear();
        LogLine("game: unit art unreadable; units are drawn without their animations");
    }
    if (!LoadChromeArt(pack))
        LogLine("game: chrome art missing; no decorations, sprite-rectangle selection bounds, tinted placement");
    ResetControls();
    if (!FxLoad(pack)) // package B
    {
        LogLine("game: effect art unreadable; no projectiles, impacts or smoke are drawn");
    }
    clock_.clear();
    {
        const int ce = pack.FindEntry("clockart");
        std::vector<uint8_t> cb(ce >= 0 && pack.EntryType(ce) == PACK_TYPE_CLK1 ? pack.EntrySize(ce) : 0);
        if (!cb.empty() && pack.ReadEntryConst(ce, &cb[0], cb.size()))
        {
            size_t p = 1;
            for (int f = 0; f < cb[0] && p + 2 <= cb.size(); ++f)
            {
                ClockFrame cf;
                cf.w = cb[p];
                cf.h = cb[p + 1];
                p += 2;
                if (p + size_t(cf.w) * cf.h > cb.size())
                    break;
                cf.mask.assign(cb.begin() + long(p), cb.begin() + long(p + size_t(cf.w) * cf.h));
                p += size_t(cf.w) * cf.h;
                clock_.push_back(cf);
            }
        }
    }
    if (!LoadShroudArt(pack))
    {
        snprintf(status_, sizeof(status_), "mission pack: shroud art missing or unreadable");
        LogLine("game: %s", status_);
        return false;
    }
    LogLine("game: local player %s = shroud player %d of %d", localPlayer_.c_str(), localIndex_, world_->PlayerCount());
    if (!sounds_.Load(pack))
        LogLine("game: mission sounds unreadable; playing silent");
    // The sim's weapon table -> the pack's weapon sound sets ("wsnd.<weapon>").
    weaponSound_.assign(size_t(world_->WeaponCount()), -1);
    for (int w = 0; w < world_->WeaponCount(); ++w)
        weaponSound_[size_t(w)] = sounds_.FindWeaponSet(world_->WeaponName(w));
    return true;
}

bool Game::StartMission(int index, FrameBuffer& fb)
{
    char path[192], err[128];
    skirmishGame_ = false; // skirmish-ui
    skFactions_.clear();   // a mission: no faction-keyed art, the three houses' fixed colour banks
    skLocalFaction_.clear();
    sounds_.SetSkirmish(std::vector<std::string>(), std::string());
    {
        std::vector<std::string> houses;
        houses.push_back("Atreides");
        houses.push_back("Harkonnen");
        houses.push_back("Ordos");
        SetPlayerBanks(houses);
    }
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
    PackFile pack;
    delete world_;
    world_ = new SimWorld();
    static const char* const kDifficultyIds[3] = { "easy", "normal", "hard" };
    bool ok = pack.Load(path, err, sizeof(err), 8192) && world_->Load(pack, err, sizeof(err));
    if (ok)
    {
        world_->SetLobbyOption("difficulty", kDifficultyIds[settings_.difficulty]);
        if (replayPath_[0]) // a replay's "lobby" lines win: the run must match the recorded one
            OrderFile::ReadLobbyOptions(replayPath_, *world_);
    }
    if (!ok || !world_->StartScript(pack, err, sizeof(err)) || !LoadImages(pack))
    {
        snprintf(status_, sizeof(status_), "%.90s", err[0] ? err : "actor images unreadable");
        LogLine("game: mission %s world: %s", path, status_);
        delete world_;
        world_ = NULL;
        return false;
    }
    if (!LoadGameArt(pack))
    {
        delete world_;
        world_ = NULL;
        return false;
    }
    orders_.clear();
    SaveStartMission(index); // save/load
    placing_.clear();
    resultTick_ = -1;
    cameraSeen_ = 0;
    if (replayPath_[0])
    {
        if (replay_.Load(replayPath_, *world_))
            LogLine("game: replaying %u orders from %s", (unsigned)replay_.Count(), replayPath_);
        else
            LogLine("game: cannot read replay %s", replayPath_);
    }
    else
        replay_ = OrderFile(); // save/load: no orders of an earlier replay or save into this mission
    speechSeen_ = 0;
    readyTypes_.clear();
    displayCash_ = localIndex_ >= 0 ? world_->PlayerCash(localIndex_) + world_->PlayerResources(localIndex_) : 0;
    simTick_ = 0;
    BuildingsTick(); // package A: the tick-0 buildings get their art before the first frame
    camera_.x = 100;
    camera_.y = 50;
    {
        // PackBuilder "camera": OpenRA's viewport centre at game start (world units).
        const int ci = pack.FindEntry("camera");
        uint8_t cb[8];
        if (ci >= 0 && pack.EntrySize(ci) == 8 && pack.ReadEntryConst(ci, cb, 8))
        {
            const int cx = int(PackFile::ReadU32(cb)), cy = int(PackFile::ReadU32(cb + 4));
            const int maxX = mission_->WorldW() - kMapViewW, maxY = mission_->WorldH() - kH;
            camera_.x = (cx - world_->BoundsX() * 1024) * 32 / 1024 - kW / 2; // OpenRA: window centre, under the sidebar
            camera_.y = (cy - world_->BoundsY() * 1024) * 32 / 1024 - kH / 2;
            camera_.x = camera_.x < 0 ? 0 : camera_.x > maxX ? maxX : camera_.x;
            camera_.y = camera_.y < 0 ? 0 : camera_.y > maxY ? maxY : camera_.y;
        }
    }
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
    MusicFrame(shown == PLAYING || shown == PAUSE); // music+settings
    if (loadTarget_ >= 0) // save/load: a save is being replayed to its tick
    {
        LoadFrame(in, fb, frame);
        return !quit_;
    }
    if (shown == PLAYING || shown == PAUSE)
        Playing(in, fb, frame);
    else if ((shown != MISSIONS && shown != SK_MAPS && shown != SK_LOBBY) ||
             ((shown == SK_MAPS || shown == SK_LOBBY) && (prevShown_ == PLAYING || prevShown_ == PAUSE)))
        background_.DrawFrame(fb, frame); // the shellmap (skirmish-ui: once when the lobby is entered from a game)
    prevShown_ = shown;
    // The browser covers all but a 10 px border, which keeps the last shellmap picture: redrawing
    // the map under it cost ~10 ms a frame on the board.

    switch (shown)
    {
        case MAIN: MainMenu(in, fb); break;
        case SINGLEPLAYER: SingleplayerMenu(in, fb); break;
        case MISSIONS: MissionBrowser(in, fb); break;
        case SETTINGS: SettingsMenu(in, fb); break;
        case SK_MAPS: SkirmishMapBrowser(in, fb); break;
        case SK_LOBBY: SkirmishLobby(in, fb); break;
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
    if (SaveBrowserOpen()) // save/load: the load dialog replaces the menu
    {
        SaveBrowser(in, fb, false);
        return;
    }
    const int w = 200, h = 240, x = (kW - w) / 2, y = (kH - h) / 2, bx = x + (w - 140) / 2;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("label-singleplayer-title", "Singleplayer"), x, y + 21, COLOUR_WHITE,
             ALIGN_CENTER, w);
    if (ui_.Button(fb, in, ui_.Str("label-missions-title", "Missions"), bx, y + 60, 140, 30))
        screen_ = MISSIONS;
    if (ui_.Button(fb, in, ui_.Str("button-singleplayer-menu-skirmish", "Skirmish"), bx, y + 100, 140, 30, skMap_ >= 0))
        SkEnter(); // skirmish-ui
    if (ui_.Button(fb, in, ui_.Str("button-singleplayer-menu-load", "Load Game"), bx, y + 140, 140, 30)) // save/load
        OpenSaveBrowser(false);
    if (ui_.Button(fb, in, ui_.Str("button-back", "Back"), bx, y + 190, 140, 30) || in.keyPressed[KEY_ESCAPE])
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

// Game::SettingsMenu: game/settings_menu.cpp (music+settings)

void Game::Playing(InputState& in, FrameBuffer& fb, uint32_t frame)
{
    if (screen_ == PLAYING)
    {
        if (in.keyPressed[KEY_ESCAPE] && !CancelChromeMode())
            screen_ = PAUSE;
        else
        {
            ControlsFrame(in); // package D: hotkeys
            camera_.Update(in, mission_->WorldW(), mission_->WorldH(), kMapViewW, kH, settings_.Scroll(), kW);
            if (camera_.cursor == CURSOR_DEFAULT && in.mouseSeen && in.mouseX < kMapViewW)
                camera_.cursor = OrderCursor(in);
        }
    }
    if (screen_ == PLAYING)
    {
        if (in.mousePressed[MOUSE_LEFT])
        {
            pressX_ = in.mouseX;
            pressY_ = in.mouseY;
        }
        if (in.mousePressed[MOUSE_RIGHT])
        {
            rightX_ = in.mouseX;
            rightY_ = in.mouseY;
        }
        if (in.mouseReleased[MOUSE_LEFT] && PowerButtonAt(pressX_, pressY_) >= 0 && PowerButtonAt(in.mouseX, in.mouseY) == PowerButtonAt(pressX_, pressY_))
            PowerClicked(PowerButtonAt(in.mouseX, in.mouseY)); // SupportPowersWidget
        else if (in.mouseReleased[MOUSE_LEFT] && StanceBarAt(pressX_, pressY_) >= 0 && StanceBarAt(in.mouseX, in.mouseY) == StanceBarAt(pressX_, pressY_))
            StanceBarClick(StanceBarAt(pressX_, pressY_)); // gaps-ui: StanceSelectorLogic
        else if (in.mouseReleased[MOUSE_LEFT] && StanceBarAt(pressX_, pressY_) >= 0)
            ; // a press on the stance bar never selects
        else if (!powerTarget_.empty())
        {
            // SelectGenericPowerTarget / SelectNukePowerTarget: left click on the map fires, right click gives up.
            const CPos cell = CPos::Make((in.mouseX + camera_.x) / 32 + world_->BoundsX(),
                                         (in.mouseY + camera_.y) / 32 + world_->BoundsY(), 0);
            if (in.mouseReleased[MOUSE_LEFT] && in.mouseX < kMapViewW)
            {
                PendingOrder o;
                o.tick = SimWorld::OrderTick(simTick_);
                o.actor = -1;
                o.target = 1;
                o.cell = cell;
                o.kind = ORDER_POWER;
                o.type = powerTarget_;
                orders_.push_back(o);
                powerTarget_.clear();
            }
            else if (in.mouseReleased[MOUSE_RIGHT])
                powerTarget_.clear();
        }
        else if (pd_.mode != MODE_NONE)
            ModeClick(in); // package D: an armed sell / repair / guard / attack-move order
        else if (!placing_.empty())
        {
            // PlaceBuildingOrderGenerator: left click places (when it fits), right click gives up.
            const CPos cell = CPos::Make((in.mouseX + camera_.x) / 32 + world_->BoundsX(),
                                         (in.mouseY + camera_.y) / 32 + world_->BoundsY(), 0);
            if (in.mouseReleased[MOUSE_LEFT] && in.mouseX < kMapViewW &&
                world_->CanPlaceBuilding(localIndex_, placing_.c_str(), cell))
            {
                PendingOrder o;
                o.tick = SimWorld::OrderTick(simTick_);
                o.actor = o.target = -1;
                o.cell = cell;
                o.kind = ORDER_PLACE;
                o.type = placing_;
                orders_.push_back(o);
                placing_.clear();
            }
            else if (in.mouseReleased[MOUSE_LEFT] && in.mouseX < kMapViewW)
                sounds_.PlaySpeech("BuildingCannotPlaceAudio"); // PlaceBuildingOrderGenerator
            else if (in.mouseReleased[MOUSE_RIGHT])
                placing_.clear();
        }
        // Clicks on the sidebar belong to it (a selection box may still end there).
        else if (in.mouseReleased[MOUSE_LEFT] && (pressX_ < kMapViewW))
            Select(in);
        else if (in.mouseReleased[MOUSE_RIGHT] && in.mouseX < kMapViewW && rightX_ < kMapViewW)
            OrderMove(in);
    }
    mission_->DrawTerrainAt(fb, camera_.x, camera_.y);
    DrawSpice(fb);
    DrawBibs(fb);
    DrawFrozenActors(fb); // package D
    FxDraw(fb, false); // package B: shadows
    DrawActors(fb);
    DrawEffects(fb);
    FxDraw(fb, true);  // package B
    DrawShroud(fb);
    DrawChromeAnnotations(fb); // package D: selection boxes, bars, decorations
    if (!placing_.empty() && in.mouseX < kMapViewW)
        DrawPlacement(fb, in);
    DrawSidebar(in, fb);
    DrawSupportPowers(fb);
    DrawScriptUi(in, fb);
    if (skirmishGame_)
        SkirmishGameOver(in, fb); // skirmish-ui: the conquest result
    if (screen_ == PLAYING)
        DrawStanceBar(fb); // gaps-ui: over the script's messages
    // The selection box being dragged.
    if (screen_ == PLAYING && in.mouseDown[MOUSE_LEFT] &&
        (abs(in.mouseX - pressX_) > 4 || abs(in.mouseY - pressY_) > 4))
    {
        const int x0 = pressX_ < in.mouseX ? pressX_ : in.mouseX, x1 = pressX_ ^ in.mouseX ^ x0;
        const int y0 = pressY_ < in.mouseY ? pressY_ : in.mouseY, y1 = pressY_ ^ in.mouseY ^ y0;
        const uint8_t white = ui_.Colour(COLOUR_WHITE);
        for (int x = x0; x <= x1; ++x)
            for (int k = 0; k < 2; ++k)
            {
                const int y = k ? y1 : y0;
                if (x >= 0 && x < fb.width && y >= 0 && y < fb.height)
                    fb.pixels[size_t(y) * fb.width + x] = white;
            }
        for (int y = y0; y <= y1; ++y)
            for (int k = 0; k < 2; ++k)
            {
                const int x = k ? x1 : x0;
                if (x >= 0 && x < fb.width && y >= 0 && y < fb.height)
                    fb.pixels[size_t(y) * fb.width + x] = white;
            }
    }
}

void Game::SetAudio(uint32_t rate)
{
    if (rate == 0)
        return;
    sounds_.SetOutputRate(rate);
    g_sounds = &sounds_;
    MusicAttach(); // music+settings
}

void Game::SimTick()
{
    if (!world_ || screen_ != PLAYING)
        return; // the pause menu stops the simulation, like OpenRA's single-player pause
    if (world_->Script() && world_->Script()->FatalError())
        return; // ScriptContext.FatalError: the game is stopped
    // The replayed orders (and the bot's) before the player's: a loaded save replays the player's orders
    // through the order file, so they must come at the same place in a live game (save/load).
    replay_.Apply(*world_, simTick_);
    for (size_t i = 0; i < orders_.size();)
    {
        if (orders_[i].tick > simTick_)
        {
            ++i;
            continue;
        }
        const PendingOrder& o = orders_[i];
        if (o.kind < ORDER_STOP)
            SaveRecordOrder(o); // save/load; package D orders are recorded by ExecuteChromeOrder when they apply
        if (o.kind == ORDER_RALLY)
            world_->SetRallyPoint(o.actor, o.cell);
        else if (o.kind == ORDER_PRODUCE)
            world_->StartProduction(localIndex_, o.type.c_str(), o.target > 0 ? o.target : 1); // Shift: a batch of 5
        else if (o.kind == ORDER_PURCHASE)
            world_->PurchaseOrder(localIndex_, o.type.c_str()); // PurchaseWidgetLogic: the starport delivery
        else if (o.kind == ORDER_POWER)
            world_->SupportPowerOrder(localIndex_, o.type.c_str(), o.target == 1, o.cell); // SupportPowerManager
        else if (o.kind == ORDER_PLACE)
            world_->PlaceBuilding(localIndex_, o.type.c_str(), o.cell);
        else if (o.kind == ORDER_REPAIR)
            world_->IssueRepairAt(o.actor, o.target); // Repairable "Repair"
        else if (o.kind == ORDER_DEPLOY)
        {
            // Transforms "DeployTransform" (the mcv); a blocked deploy (ClearBlockersOrders) is not ported: not sent
            if (world_->CanDeployTransform(o.actor))
                world_->DeployTransform(o.actor, false);
        }
        else if (o.kind >= ORDER_STOP)
            ExecuteChromeOrder(o); // package D
        else if (o.target >= 0)
            world_->IssueAttackAt(o.actor, o.target, false);
        else
            world_->IssueMoveAt(o.actor, o.cell);
        orders_.erase(orders_.begin() + long(i));
    }
    // The item each unit queue is producing: a new own unit of that type after the tick is it
    // (ProductionQueue ReadyAudio "UnitReady").
    std::vector<std::string> producing;
    if (localIndex_ >= 0)
        for (int q = 0, n = world_->QueueCount(localIndex_); q < n; ++q)
        {
            SimQueueItem it;
            if (strcmp(world_->QueueType(localIndex_, q), "Building") != 0 &&
                world_->QueueItemAt(localIndex_, q, 0, &it))
                producing.push_back(it.type);
        }
    const size_t before = world_->Actors().size();
    world_->Tick();
    {
        // Debug aid: the --simworld trace of the game's own world (compare_world.py against a --simworld run).
        static FILE* gameTrace = getenv("OPENRA_GAMETRACE") ? fopen(getenv("OPENRA_GAMETRACE"), "w") : NULL;
        if (gameTrace)
            world_->WriteTrace(gameTrace, int(simTick_));
    }
    ++simTick_;
    for (size_t i = before; i < world_->Actors().size(); ++i)
        for (size_t k = 0; k < producing.size(); ++k)
            if (world_->Actors()[i].owner == localPlayer_ && world_->Actors()[i].type == producing[k])
            {
                sounds_.PlaySpeech("UnitReady");
                producing[k].clear();
            }
    // Camera.Position from the script: centre the view on each new request.
    if (const MissionScript* script = world_->Script())
        if (script->CameraRequests() != cameraSeen_)
        {
            cameraSeen_ = script->CameraRequests();
            const WPos p = script->CameraPosition();
            const int maxX = mission_->WorldW() - kMapViewW, maxY = mission_->WorldH() - kH;
            camera_.x = (p.x - world_->BoundsX() * 1024) * 32 / 1024 - kW / 2;
            camera_.y = (p.y - world_->BoundsY() * 1024) * 32 / 1024 - kH / 2;
            camera_.x = camera_.x < 0 ? 0 : camera_.x > maxX ? maxX : camera_.x;
            camera_.y = camera_.y < 0 ? 0 : camera_.y > maxY ? maxY : camera_.y;
        }
    UpdateShroudEdges(false);
    UpdateSpice(false);
    SyncActors();
    BuildingsTick(); // package A
    PlayCombatSounds(); // before SpawnDeaths: it sets the listener the death voices use
    SpawnDeaths();
    FxTick(); // package B
    // Media.PlaySpeechNotification: the script's speech for the local player (or everyone).
    if (const MissionScript* script = world_->Script())
        for (; speechSeen_ < script->Speech().size(); ++speechSeen_)
        {
            const ScriptSpeech& sp = script->Speech()[speechSeen_];
            if (sp.player < 0 || sp.player == localIndex_)
                sounds_.PlaySpeech(sp.notification.c_str());
        }
    // ProductionQueue.Tick: ReadyAudio once an item is done (the UI's side of it); an item is
    // forgotten once it has left the queue.
    if (localIndex_ >= 0)
    {
        std::vector<std::string> done;
        for (int q = 0, n = world_->QueueItemCount(localIndex_); q < n; ++q)
        {
            SimQueueItem it;
            if (world_->QueueItem(localIndex_, q, &it) && it.done)
                done.push_back(it.type);
        }
        for (size_t k = 0; k < readyTypes_.size(); ++k)
        {
            bool still = false;
            for (size_t d = 0; d < done.size(); ++d)
                still = still || done[d] == readyTypes_[k];
            if (!still)
                readyTypes_.erase(readyTypes_.begin() + long(k--));
        }
        for (int q = 0, n = world_->QueueItemCount(localIndex_); q < n; ++q)
        {
            SimQueueItem it;
            if (!world_->QueueItem(localIndex_, q, &it) || !it.done)
                continue;
            bool known = false;
            for (size_t k = 0; k < readyTypes_.size(); ++k)
                known = known || readyTypes_[k] == it.type;
            if (!known)
            {
                readyTypes_.push_back(it.type);
                sounds_.PlaySpeech("BuildingReady");
            }
        }
    }
}

bool Game::LoadImages(const PackFile& pack)
{
    const int idx = pack.FindEntry("actimg");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_AIM1)
        return false;
    std::vector<uint8_t> b(pack.EntrySize(idx));
    if (b.size() < 3 || !pack.ReadEntryConst(idx, &b[0], b.size()))
        return false;
    size_t p = 0;
    const size_t localLen = b[p++];
    if (p + localLen + 2 > b.size())
        return false;
    if (localLen > 0) // a skirmish pack has none: the lobby's local slot (StartSkirmish) stays
        localPlayer_.assign(reinterpret_cast<const char*>(&b[p]), localLen);
    p += localLen;
    const int count = PackFile::ReadU16(&b[p]);
    p += 2;
    images_.clear();
    std::vector<std::string> imageNames;
    actorImage_.assign(world_->Actors().size(), -1);
    turretImage_.clear();
    for (int i = 0; i < count; ++i)
    {
        if (p + 5 > b.size())
            return false;
        const uint32_t id = PackFile::ReadU32(&b[p]);
        const size_t len = b[p + 4];
        p += 5;
        if (p + len > b.size())
            return false;
        const std::string image(reinterpret_cast<const char*>(&b[p]), len);
        p += len;
        const int n = LoadImageEntry(pack, image, &imageNames);
        if (n < 0)
            return false;
        for (size_t a = 0; a < world_->Actors().size(); ++a)
            if (world_->Actors()[a].id == id)
                actorImage_[a] = n;
    }
    if (p != b.size())
        return false;

    // The types the simulation creates at runtime (PackBuilder D2kImages "typeimg") and the
    // production icons ("icon.<type>").
    typeImage_.clear();
    icons_.clear();
    // A skirmish pack has the types' images per faction ("typeimg#<faction>", PackBuilder d2kskirmish) when they differ: pass 0 is
    // the local faction's (keys plain: the actors without a faction), then one per faction in the game (keys "<type>#<faction>").
    const int passes = skFactions_.empty() ? 1 : 1 + int(skFactions_.size());
    p = 0;
    for (int pass = 0; pass < passes; ++pass)
    {
        const std::string faction = pass == 0 ? skLocalFaction_ : skFactions_[size_t(pass - 1)];
        int t = skFactions_.empty() ? -1 : pack.FindEntry(("typeimg#" + faction).c_str());
        if (t < 0 && pass > 0)
            continue; // the plain list serves every faction
        if (t < 0)
            t = pack.FindEntry("typeimg");
        if (t < 0 || pack.EntryType(t) != PACK_TYPE_TIM1)
            return false;
        std::vector<uint8_t> tb(pack.EntrySize(t));
        if (tb.size() < 2 || !pack.ReadEntryConst(t, &tb[0], tb.size()))
            return false;
        p = 2;
        for (int i = 0, types = PackFile::ReadU16(&tb[0]); i < types; ++i)
        {
            std::string str[2];
            for (int k = 0; k < 2; ++k)
            {
                if (p >= tb.size() || p + 1 + tb[p] > tb.size())
                    return false;
                str[k].assign(reinterpret_cast<const char*>(&tb[p + 1]), tb[p]);
                p += 1 + tb[p];
            }
            const int n = LoadImageEntry(pack, str[1], &imageNames);
            if (n < 0)
                return false;
            typeImage_.push_back(std::make_pair(pass == 0 ? str[0] : str[0] + "#" + faction, n));
        }
        if (p != tb.size())
            return false;
    }
    // A skirmish's actors at the start (the players' starting units) are not in "actimg": their image by type and owner faction.
    for (size_t a = 0; a < actorImage_.size() && !skFactions_.empty(); ++a)
        if (actorImage_[a] < 0)
            actorImage_[a] = FindTypeImage(world_->Actors()[a].type, ArtSuffix(world_->Actors()[a]));
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        if (pack.EntryType(int(e)) != PACK_TYPE_ICN1)
            continue;
        std::vector<uint8_t> ib(pack.EntrySize(int(e)));
        if (ib.size() < 4 || !pack.ReadEntryConst(int(e), &ib[0], ib.size()))
            return false;
        std::string iconName = pack.EntryName(int(e)) + 5; // after "icon."
        const size_t hash = iconName.find('#');           // skirmish: only the local faction's icons, stored by type
        if (hash != std::string::npos)
        {
            if (iconName.compare(hash + 1, std::string::npos, skLocalFaction_) != 0)
                continue;
            iconName.erase(hash);
        }
        Icon icon;
        icon.w = PackFile::ReadU16(&ib[0]);
        icon.h = PackFile::ReadU16(&ib[2]);
        if (ib.size() != 4u + size_t(icon.w) * icon.h)
            return false;
        icon.px.assign(ib.begin() + 4, ib.end());
        icons_.push_back(std::make_pair(iconName, icon));
    }
    return true;
}

int Game::LoadImageEntry(const PackFile& pack, const std::string& image, std::vector<std::string>* names)
{
    for (size_t n = 0; n < names->size(); ++n)
        if ((*names)[n] == image)
            return int(n);
    const int e = pack.FindEntry(("img." + image).c_str());
    if (e < 0 || pack.EntryType(e) != PACK_TYPE_IMG1)
        return -1;
    std::vector<uint8_t> f(pack.EntrySize(e));
    if (f.size() < 2 || !pack.ReadEntryConst(e, &f[0], f.size()))
        return -1;
    const int facings = PackFile::ReadU16(&f[0]);
    if (facings < 1 || f.size() != 2u + 2u * facings)
        return -1;
    std::vector<int> sprites;
    for (int k = 0; k < facings; ++k)
    {
        const int s = PackFile::ReadU16(&f[2 + 2 * k]);
        if (s >= mission_->Sprites().frameCount)
            return -1;
        sprites.push_back(s);
    }
    names->push_back(image);
    images_.push_back(sprites);
    return int(images_.size()) - 1;
}

// Util.IndexFacing: the sprite whose facing is nearest.
static int FacingIndex(int facing, int n)
{
    const int step = 1024 / n;
    return facing < 0 ? 0 : (((facing + step / 2) & 1023) / step) % n;
}

// "#<faction>" of a skirmish player's actor (the art entries that differ between the factions), "" otherwise.
std::string Game::ArtSuffix(const SimWorld::Actor& a) const
{
    if (skFactions_.empty() || a.ownerIndex < skFirstPlayer_ || a.ownerIndex >= skFirstPlayer_ + skPlayerCount_)
        return std::string();
    const int f = world_->SkirmishFaction(a.ownerIndex);
    return f < 0 ? std::string() : std::string("#") + world_->SkirmishFactionName(f);
}

// An art entry named "<name>#<faction>" belongs to a faction: it is loaded only when that faction plays.
bool Game::ArtWanted(const std::string& type) const
{
    const size_t hash = type.find('#');
    if (hash == std::string::npos || skFactions_.empty())
        return hash == std::string::npos;
    for (size_t i = 0; i < skFactions_.size(); ++i)
        if (type.compare(hash + 1, std::string::npos, skFactions_[i]) == 0)
            return true;
    return false;
}

int Game::FindTypeImage(const std::string& type, const std::string& suffix) const
{
    if (!suffix.empty())
    {
        const std::string key = type + suffix;
        for (size_t t = 0; t < typeImage_.size(); ++t)
            if (typeImage_[t].first == key)
                return typeImage_[t].second;
    }
    for (size_t t = 0; t < typeImage_.size(); ++t)
        if (typeImage_[t].first == type)
            return typeImage_[t].second;
    return -1;
}

int Game::ImageFor(size_t index) const
{
    const SimWorld::Actor& a = world_->Actors()[index];
    if (!world_->HasPosition(a))
        return -1; // upgrade.* actors: in the world, nowhere on the map
    // SpiceBloom: its growth sequence by stage ("<type>@<stage>" in typeimg).
    const int stage = world_->BloomStage(a);
    if (stage >= 0)
    {
        char key[64];
        snprintf(key, sizeof(key), "%s@%d", a.type.c_str(), stage);
        return FindTypeImage(key, std::string());
    }
    return index < actorImage_.size() ? actorImage_[index] : -1;
}

void Game::SyncActors()
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    while (actorImage_.size() < actors.size())
    {
        const SimWorld::Actor& na = actors[actorImage_.size()];
        actorImage_.push_back(FindTypeImage(na.type, ArtSuffix(na)));
        unitSelected_.push_back(false);
    }
    while (turretImage_.size() < actors.size()) // map actors too: typeimg "<type>^turret"
    {
        const SimWorld::Actor& na = actors[turretImage_.size()];
        turretImage_.push_back(FindTypeImage(na.type + "^turret", ArtSuffix(na)));
    }
}

bool Game::ActorRect(const SimWorld::Actor& a, int* x, int* y, int* w, int* h) const
{
    const size_t index = size_t(&a - &world_->Actors()[0]);
    const int image = ImageFor(index);
    if (image < 0 || !a.inWorld)
        return false;
    const std::vector<int>& facings = images_[size_t(image)];
    const int n = int(facings.size());
    // Util.IndexFacing: the sprite whose facing is nearest.
    const int step = 1024 / n;
    const int k = a.facing < 0 ? 0 : ((a.facing + step / 2) & 1023) / step;
    const SpriteFrame& f = mission_->Sprites().frames[facings[size_t(k % n)]];
    *x = (a.pos.x - world_->BoundsX() * 1024) * 32 / 1024 - camera_.x + f.ox;
    *y = (a.pos.y - a.pos.z - world_->BoundsY() * 1024) * 32 / 1024 - camera_.y + f.oy;
    *w = f.w;
    *h = f.h;
    return true;
}

// SelectionBarsAnnotationRenderable.DrawHealthBar: three 1 px lines 4..2 px above the box, dark
// track, LimeGreen / Yellow (Heavy, < 50%) / Red (Critical, < 25%) with the outer lines at half
// brightness, filled to HP / MaxHP.
void Game::DrawHealthBar(FrameBuffer& fb, const SimWorld::Actor& a, int x, int y, int w)
{
    const int maxHp = world_->MaxHp(a);
    if (maxHp <= 0 || a.hp <= 0 || w <= 0)
        return;
    const int r = a.hp * 100L < maxHp * 25L ? 255 : a.hp * 100L < maxHp * 50L ? 255 : 50;
    const int g = a.hp * 100L < maxHp * 25L ? 0 : a.hp * 100L < maxHp * 50L ? 255 : 205;
    const int b = a.hp * 100L < maxHp * 25L ? 0 : a.hp * 100L < maxHp * 50L ? 0 : 50;
    if (barCacheGen_ != fb.paletteGen)
    {
        barCacheGen_ = fb.paletteGen;
        memset(barColour_, 0, sizeof(barColour_));
    }
    const int key = r == 50 ? 0 : g == 255 ? 1 : 2;
    if (!barColour_[key][0])
    {
        barColour_[key][0] = Ui::NearestColour(fb, r, g, b);
        barColour_[key][1] = Ui::NearestColour(fb, r / 2, g / 2, b / 2);
        barColour_[key][2] = Ui::NearestColour(fb, 30, 30, 30);
        barColour_[key][3] = Ui::NearestColour(fb, 10, 10, 10);
    }
    const int fill = int(int64_t(w) * a.hp / maxHp);
    for (int line = 0; line < 3; ++line)
    {
        const int py = y - 4 + line;
        if (py < 0 || py >= fb.height)
            continue;
        for (int i = 0; i < w; ++i)
        {
            const int px = x + i;
            if (px < 0 || px >= fb.width)
                continue;
            fb.pixels[size_t(py) * fb.width + px] =
                i < fill ? barColour_[key][line == 1 ? 0 : 1] : barColour_[key][line == 1 ? 3 : 2];
        }
    }
}

void Game::DrawScriptUi(InputState& in, FrameBuffer& fb)
{
    const MissionScript* script = world_->Script();
    if (!script)
        return;
    const int now = world_->WorldTick();
    // TextNotificationsDisplay@CHAT_DISPLAY: the newest lines (LogLength 8) for 10 s, bottom-up.
    // shortcut: 10 s as 250 ticks of game time rather than wall time.
    const std::vector<ScriptMessage>& lines = script->Messages();
    int y = kH - 8;
    for (int i = int(lines.size()) - 1, shown = 0; i >= 0 && shown < 8; --i)
    {
        if (now - lines[size_t(i)].tick > 250)
            break;
        char prefix[64];
        snprintf(prefix, sizeof(prefix), "%s:", lines[size_t(i)].prefix.c_str());
        const int pw = lines[size_t(i)].prefix.empty() ? 0 : ui_.TextWidth(FONT_BOLD, prefix) + 4;
        // Wrapped to the map view; measure first, then draw from the bottom up.
        const int height = ui_.WrappedText(fb, FONT_REGULAR, lines[size_t(i)].text.c_str(), 8 + pw, -10000,
                                           kMapViewW - 16 - pw, COLOUR_WHITE, 0, 0);
        y -= height;
        if (pw)
            ui_.Text(fb, FONT_BOLD, prefix, 8, y, COLOUR_YELLOW);
        ui_.WrappedText(fb, FONT_REGULAR, lines[size_t(i)].text.c_str(), 8 + pw, y, kMapViewW - 16 - pw,
                        COLOUR_WHITE, 0, kH);
        y -= 2;
        ++shown;
    }
    // MISSION_TEXT (UserInterface.SetMissionText): centred at the top of the map view.
    if (!script->MissionText().empty())
        ui_.Text(fb, FONT_BOLD, script->MissionText().c_str(), 0, 30, COLOUR_WHITE, ALIGN_CENTER, kMapViewW);
    // ScriptContext.FatalError: OpenRA stops the game and shows the error.
    if (script->FatalError())
    {
        const int w = 360, h = 150, x = (kMapViewW - w) / 2, py = (kH - h) / 2;
        ui_.Panel(fb, "dialog", x, py, w, h);
        ui_.Text(fb, FONT_BOLD, "Mission script error", x, py + 16, COLOUR_RED, ALIGN_CENTER, w);
        ui_.WrappedText(fb, FONT_SMALL, script->Error().c_str(), x + 14, py + 44, w - 28, COLOUR_WHITE, 0, kH);
        if (ui_.Button(fb, in, ui_.Str("button-leave", "Leave"), x + (w - 140) / 2, py + h - 45, 140, 30))
            screen_ = MISSIONS;
        return;
    }
    // The result: once the local player's WinState is decided, after OpenRA's GameOverDelay.
    if (localIndex_ < 0 || script->WinState(localIndex_) == MissionScript::WIN_UNDEFINED)
        return;
    if (resultTick_ < 0)
    {
        resultTick_ = simTick_;
        music_.GameOver(); // music+settings: MusicPlaylist.GameOver, the score track
    }
    if (simTick_ - resultTick_ < 38) // shortcut: GameOverDelay 1500 ms as 38 ticks
        return;
    const bool won = script->WinState(localIndex_) == MissionScript::WIN_WON;
    const int w = 260, h = 120, x = (kMapViewW - w) / 2, py = (kH - h) / 2;
    ui_.Panel(fb, "dialog", x, py, w, h);
    char title[64];
    snprintf(title, sizeof(title), "%s", won ? ui_.Str("label-mission-accomplished", "Accomplished")
                                             : ui_.Str("label-mission-failed", "Failed"));
    ui_.Text(fb, FONT_BIG_BOLD, title, x, py + 20, COLOUR_WHITE, ALIGN_CENTER, w);
    if (ui_.Button(fb, in, ui_.Str("button-leave", "Leave"), x + (w - 140) / 2, py + h - 45, 140, 30))
        screen_ = MISSIONS;
}

void Game::DrawSidebar(InputState& in, FrameBuffer& fb)
{
    const int x0 = kMapViewW;
    ui_.Image(fb, "sidebar-top", x0, 0);
    // Without a radar-providing building OpenRA shows the faction insignia in the radar frame
    // (IngameRadarDisplayLogic; 01a starts without an outpost).
    char name[32];
    if (RadarAvailable())
        DrawRadar(in, fb, x0 + 12, 34, 202, 202);
    else
    {
        snprintf(name, sizeof(name), "insignia-%s", localPlayer_ == "Harkonnen" ? "harkonnen" :
                 localPlayer_ == "Ordos" ? "ordos" : "atreides");
        ui_.Image(fb, name, x0 + 63, 88);
    }
    // IngameCashCounterLogic: the shown value walks to cash + resources by 7% (at least 37) a frame.
    if (localIndex_ >= 0)
    {
        const int actual = world_->PlayerCash(localIndex_) + world_->PlayerResources(localIndex_);
        const int diff = abs(actual - displayCash_);
        int move = int(diff * 0.07f);
        move = move < 37 ? 37 : move;
        move = move > diff ? diff : move;
        displayCash_ += actual > displayCash_ ? move : -move;
        char text[16];
        snprintf(text, sizeof(text), "%d", displayCash_);
        ui_.Text(fb, FONT_BOLD, text, x0 + 29, 4 + 3, COLOUR_WHITE);
        // IngamePowerCounterLogic: excess power, red with the critical icon when negative.
        const int excess = world_->PowerProvided(localIndex_) - world_->PowerDrained(localIndex_);
        snprintf(text, sizeof(text), "%d", excess);
        const int px = x0 + kSidebarW - 50 - 30;
        ui_.Text(fb, FONT_BOLD, text, px, 4 + 3, excess < 0 ? COLOUR_RED : COLOUR_WHITE, ALIGN_RIGHT, 50);
        ui_.Image(fb, excess < 0 ? "power-critical" : "power-normal", px + 50, 4 + 3);
    }
    // Production (ClassicProductionLogic) from y 279: icon rows of 48 px and the bottom cap. At
    // 480 lines four rows fit (OpenRA asks for MinimumRows 5 on taller screens).
    const int py = 279;
    for (int r = 0; r < 4; ++r)
        ui_.Image(fb, "sidebar-iconrow", x0, py + r * 48);
    ui_.Image(fb, "sidebar-bottom", x0, py + 4 * 48);
    // ProductionTypeButtons (x 6, y 2 + Y; ProductionGroup = the queue's Group/Type). OpenRA spaces them 31
    // apart; at 480 lines the seventh (the starport) only fits 27 apart.
    static const struct { const char* icon; const char* queue; int y; } kTabs[] = {
        { "building", "Building", 0 }, { "upgrade", "Upgrade", 27 }, { "infantry", "Infantry", 54 },
        { "vehicle", "Vehicle", 81 }, { "armor", "Armor", 108 }, { "aircraft", "Aircraft", 135 },
        { "starport", "Starport", 162 },
    };
    const int tabCount = int(sizeof(kTabs) / sizeof(kTabs[0]));
    int queueOf[8];
    bool tabEnabled[8];
    for (int t = 0; t < tabCount; ++t)
    {
        queueOf[t] = localIndex_ >= 0 ? world_->QueueIndex(localIndex_, kTabs[t].queue) : -1;
        std::vector<std::string> items;
        if (queueOf[t] >= 0 && world_->QueueEnabled(localIndex_, queueOf[t]))
            world_->BuildableItemsAt(localIndex_, queueOf[t], &items);
        tabEnabled[t] = !items.empty();
    }
    // ClassicProductionLogic: when the open tab has nothing (e.g. its building is gone), the first
    // enabled one opens.
    if (productionTab_ < 0 || productionTab_ >= tabCount || !tabEnabled[productionTab_])
        for (int t = 0; t < tabCount; ++t)
            if (tabEnabled[t])
            {
                productionTab_ = t;
                break;
            }
    for (int t = 0; t < tabCount; ++t)
    {
        const int bx = x0 + 6, by = py + 2 + kTabs[t].y;
        const bool enabled = tabEnabled[t];
        ui_.Image(fb, !enabled ? "sidebar-button-disabled" : t == productionTab_ ? "sidebar-button-pressed" :
                                                             "sidebar-button", bx, by);
        snprintf(name, sizeof(name), "prod-%s%s", kTabs[t].icon, enabled ? "" : "-disabled");
        ui_.Image(fb, name, bx + 5, by + 5);
        if (enabled && in.mouseReleased[MOUSE_LEFT] && in.mouseX >= bx && in.mouseX < bx + 25 &&
            in.mouseY >= by && in.mouseY < by + 25)
            productionTab_ = t;
    }
    if (productionTab_ >= 0 && productionTab_ < tabCount && tabEnabled[productionTab_])
        DrawProduction(in, fb, x0 + 39, py + 1, queueOf[productionTab_], productionTab_ == 0);
    DrawOrderButtons(in, fb, x0); // package D: Repair and Sell
}

// SupportPowersWidget: the power buttons, their art and PowerButtonAt are in game/ui_chrome.cpp (package D).

void Game::PowerClicked(int i)
{
    std::string key;
    int left = 0, total = 0;
    bool ready = false, targeted = false;
    if (!world_->SupportPowerAt(localIndex_, i, &key, &left, &total, &ready, &targeted) || !ready)
        return;
    if (targeted)
    {
        powerTarget_ = key; // SupportPowerInstance.Target -> the power's order generator
        placing_.clear();
        return;
    }
    PendingOrder o; // ProduceActorPower.SelectTarget: the order at once, without a target
    o.tick = SimWorld::OrderTick(simTick_);
    o.actor = o.target = -1;
    o.cell = CPos::Make(0, 0, 0);
    o.kind = ORDER_POWER;
    o.type = key;
    orders_.push_back(o);
}

// ProductionPaletteWidget (IconSize 58x48, IconMargin 2,0): the Building queue's buildable items,
// three to a row; the item in production darkens by its remaining time, a finished one says READY.
// Left click: start one (StartProduction) or, when done, pick it up for placement.
void Game::DrawProduction(InputState& in, FrameBuffer& fb, int x0, int y0, int queue, bool buildings)
{
    std::vector<std::string> items;
    world_->BuildableItemsAt(localIndex_, queue, &items);
    const size_t maxItems = world_->QueueIsBulk(localIndex_, queue) ? 9 : 12; // the starport's fourth row: Purchase
    for (size_t i = 0; i < items.size() && i < maxItems; ++i)
    {
        const int ix = x0 + int(i % 3) * 60, iy = y0 + int(i / 3) * 48;
        const Icon* icon = NULL;
        for (size_t k = 0; k < icons_.size(); ++k)
            if (icons_[k].first == items[i])
                icon = &icons_[k].second;
        if (icon)
            for (int y = 0; y < icon->h && y < 48; ++y)
                for (int x = 0; x < icon->w && x < 58; ++x)
                {
                    const uint8_t v = icon->px[size_t(y) * icon->w + x];
                    if (v && iy + y < kH)
                        fb.pixels[size_t(iy + y) * fb.width + ix + x] = v;
                }
        // Its queue entries: how many, and the first one's progress.
        int count = 0;
        SimQueueItem first;
        memset(&first, 0, sizeof(first));
        bool any = false;
        for (int q = 0, n = world_->QueueItemCountAt(localIndex_, queue); q < n; ++q)
        {
            SimQueueItem it;
            if (world_->QueueItemAt(localIndex_, queue, q, &it) && items[i] == it.type)
            {
                if (!any)
                    first = it;
                any = true;
                ++count;
            }
        }
        const int ordered = world_->BulkReadyOfType(localIndex_, queue, items[i].c_str()); // the starport's order
        count += ordered;
        if (any && first.totalTime > 0 && !clock_.empty())
        {
            // The clock frame (TotalTime - RemainingTime) * (Length - 1) / TotalTime, centred on the
            // icon; its translucent chrome palette is a darkening here.
            const int f = (first.totalTime - first.remainingTime) * (int(clock_.size()) - 1) / first.totalTime;
            const ClockFrame& cf = clock_[size_t(f < 0 ? 0 : f)];
            const int cx = ix + 29 - cf.w / 2, cy = iy + 24 - cf.h / 2;
            for (int y = 0; y < cf.h; ++y)
                for (int x = 0; x < cf.w; ++x)
                    if (cf.mask[size_t(y) * cf.w + x] && cy + y >= 0 && cy + y < kH && cx + x >= 0 && cx + x < kW)
                    {
                        uint8_t& px = fb.pixels[size_t(cy + y) * fb.width + cx + x];
                        px = darkLut_[2][px];
                    }
        }
        if (any && first.done)
            ui_.Text(fb, FONT_BOLD, ui_.Str("productionpalette-sidebar-production-palette.ready", "READY"), ix,
                     iy + 16, COLOUR_WHITE, ALIGN_CENTER, 58);
        if (any && first.paused && !first.done) // ProductionPaletteWidget's HoldText
            ui_.Text(fb, FONT_BOLD, ui_.Str("productionpalette-sidebar-production-palette.hold", "ON HOLD"), ix, iy + 16,
                     COLOUR_WHITE, ALIGN_CENTER, 58);
        if (count > 1 || ordered > 0)
        {
            char text[12];
            snprintf(text, sizeof(text), "%d", count);
            ui_.Text(fb, FONT_TINY_BOLD, text, ix + 2, iy + 2, COLOUR_WHITE);
        }
        if (in.mouseReleased[MOUSE_LEFT] && in.mouseX >= ix && in.mouseX < ix + 58 && in.mouseY >= iy &&
            in.mouseY < iy + 48 && pressX_ >= ix && pressX_ < ix + 58)
        {
            if (any && first.done && buildings)
                placing_ = items[i];
            else if (any && first.paused)
                QueueOrder(ORDER_PAUSEPROD, -1, 0, CPos::Make(0, 0, 0), items[i].c_str()); // resume an item on hold
            else
            {
                PendingOrder o;
                o.tick = SimWorld::OrderTick(simTick_);
                o.actor = -1;
                o.target = in.Active(KEY_SHIFT) ? 5 : -1; // Shift: a batch of 5
                o.cell = CPos::Make(0, 0, 0);
                o.kind = ORDER_PRODUCE;
                o.type = items[i];
                orders_.push_back(o);
                // ClassicProductionQueue QueuedAudio: Training for the Infantry queue, Building otherwise
                sounds_.PlaySpeech(strcmp(world_->QueueType(localIndex_, queue), "Infantry") == 0 ? "Training"
                                                                                                    : "Building");
            }
        }
        else if (in.mouseReleased[MOUSE_RIGHT] && in.mouseX >= ix && in.mouseX < ix + 58 && in.mouseY >= iy &&
                 in.mouseY < iy + 48 && rightX_ >= ix && rightX_ < ix + 58)
            ProductionRightClick(queue, items[i], in.Active(KEY_CTRL), in.Active(KEY_SHIFT)); // package D: hold / cancel
    }
    // The starport (PurchaseWidgetLogic): the fourth row holds the Purchase button, or the delivery's countdown.
    if (world_->QueueIsBulk(localIndex_, queue))
    {
        int left = 0;
        const int by = y0 + 3 * 48 + 10;
        if (world_->BulkDelivery(localIndex_, queue, &left))
        {
            // WidgetUtils.FormatTime(DeliveryDelay, Timestep): whole seconds rounded up (the default 40 ms timestep)
            const int secs = left > 0 ? (left * 40 + 999) / 1000 : 0;
            char text[48];
            snprintf(text, sizeof(text), "%s %d:%02d", ui_.Str("purchase-panel-label-delivery", "DELIVERY IN:"), secs / 60, secs % 60);
            ui_.Text(fb, FONT_BOLD, text, x0, by + 6, COLOUR_WHITE, ALIGN_CENTER, 178);
        }
        else if (ui_.Button(fb, in, ui_.Str("purchase-button", "Purchase"), x0 + 29, by, 120, 26,
                            world_->BulkReadyCount(localIndex_, queue) > 0))
        {
            PendingOrder o;
            o.tick = SimWorld::OrderTick(simTick_);
            o.actor = o.target = -1;
            o.cell = CPos::Make(0, 0, 0);
            o.kind = ORDER_PURCHASE;
            o.type = world_->QueueType(localIndex_, queue);
            orders_.push_back(o);
        }
    }
}

void Game::DrawActors(FrameBuffer& fb)
{
    // Back to front by world y, as OpenRA sorts renderables.
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    std::vector<size_t> order;
    for (size_t i = 0; i < actors.size(); ++i)
        if (ImageFor(i) >= 0 && actors[i].inWorld && Seen(actors[i]))
            order.push_back(i);
    for (size_t i = 1; i < order.size(); ++i)
        for (size_t j = i; j > 0 && actors[order[j]].pos.y < actors[order[j - 1]].pos.y; --j)
        {
            const size_t t = order[j];
            order[j] = order[j - 1];
            order[j - 1] = t;
        }
    // Player colour banks in the order the mission palette was built (PackBuilder D2kMission).
    for (size_t o = 0; o < order.size(); ++o)
    {
        const SimWorld::Actor& a = actors[order[o]];
        int x, y, w, h;
        ActorRect(a, &x, &y, &w, &h);
        const std::vector<int>& facings = images_[size_t(ImageFor(order[o]))];
        const int wall = world_->WallConnections(a); // WithWallSpriteBody: the frame is the connection mask
        const int k = wall >= 0 ? wall : FacingIndex(a.facing, int(facings.size()));
        const SpriteFrame& f = mission_->Sprites().frames[facings[size_t(k) % facings.size()]];
        const int bank = PlayerBankOf(a.owner);
        uint8_t lut[256];
        // gaps-ui: a building we may later see frozen (FrozenActorLayer): record the sprites drawn for it
        frozenRec_ = NULL;
        bool fzVisible = false, fzValid = false;
        int fzHp = 0;
        if (a.eco >= 0 && a.ownerIndex != localIndex_ && localIndex_ >= 0 &&
            world_->FrozenState(localIndex_, a, &fzVisible, &fzValid, &fzHp)) // FrozenUnderFog actors only
        {
            if (frozenSnap_.size() < actors.size())
            {
                FrozenSnap none;
                memset(&none, 0, sizeof(none));
                frozenSnap_.resize(actors.size(), none);
            }
            frozenRec_ = &frozenSnap_[order[o]];
            frozenRec_->n = 0;
            frozenRec_->tintAlpha = 0;
            frozenRec_->wx = x + camera_.x;
            frozenRec_->wy = y + camera_.y;
            frozenRecX_ = x;
            frozenRecY_ = y;
        }
        const int cargo = world_->CargoOf(a);
        if (cargo >= 0 && ImageFor(size_t(cargo)) >= 0)
        {
            // Carryall.Render: the carried unit's preview at the carrier's position + LocalOffset (0,0,-128),
            // facing as the carrier, drawn under it.
            const SimWorld::Actor& c = actors[size_t(cargo)];
            const std::vector<int>& cf = images_[size_t(ImageFor(size_t(cargo)))];
            const SpriteFrame& g = mission_->Sprites().frames[cf[size_t(FacingIndex(a.facing, int(cf.size())))]];
            const int cbank = PlayerBankOf(c.owner);
            BuildPlayerLutRange(cbank, 240, 16, 128, lut);
            DrawCargoShadow(fb, order[o], g, x - f.ox + g.ox, y - f.oy + g.oy + 128 * 32 / 1024); // WithShadow clones the preview
            BlitSprite(fb, g.pixels, g.w, g.h, x - f.ox + g.ox, y - f.oy + g.oy + 128 * 32 / 1024, lut);
        }
        BuildPlayerLutRange(bank, 240, 16, 128, lut);
        // package A draws buildings (make / damaged / overlay art); everything else goes through package C's
        // unit body (frame by state, shadow, cloak, harvest / worm overlays; the plain sprite without unit art).
        if (!DrawBuildingBody(fb, order[o], x, y, f, lut)) // package A
        {
            DrawUnitBody(fb, order[o], f, x, y, lut); // package C
            DrawOverlays(fb, order[o], x, y, f, lut);
        }
        const int turret = order[o] < turretImage_.size() ? turretImage_[order[o]] : -1;
        if (turret >= 0 && world_->TurretFacing(a) >= 0 && !a.buildIncomplete) // package A: WithSpriteTurret needs !build-incomplete
        {
            // WithSpriteTurret: the turret sprite over the body at the actor's position (body x/y minus the body offset).
            const std::vector<int>& tf = images_[size_t(turret)];
            const SpriteFrame& t = mission_->Sprites().frames[tf[size_t(FacingIndex(world_->TurretFacing(a), int(tf.size())))]];
            BlitLayer(fb, t, x - f.ox + t.ox, y - f.oy + t.oy, lut);
        }
        frozenRec_ = NULL;
        // selection box, bars and decorations: DrawChromeAnnotations (package D)
    }
}

void Game::OrderMove(const InputState& in)
{
    // A right drag pans the view (Camera); only a click is an order.
    if (abs(in.mouseX - rightX_) > 8 || abs(in.mouseY - rightY_) > 8)
        return;
    const int cx = (in.mouseX + camera_.x) / 32 + world_->BoundsX();
    const int cy = (in.mouseY + camera_.y) / 32 + world_->BoundsY();
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const int hover = ActorUnderMouse(in);
    const bool enemy = hover >= 0 && IsEnemy(actors[size_t(hover)]);
    bool voiced = false;
    for (size_t i = 0; i < actors.size(); ++i)
    {
        if (!unitSelected_[i] || !actors[i].inWorld)
            continue;
        if (actors[i].mobileType < 0)
        {
            // A selected turret: Ctrl force fire at an actor or the ground (simgaps)
            if (in.Active(KEY_CTRL) && world_->HasAttack(actors[i]) && ModifiedUnitOrder(in, int(i), hover, enemy, cx, cy))
                continue;
            // A selected production building: right click sets its rally point ("SetRallyPoint").
            if (!enemy && !world_->RallyPath(actors[i]).empty())
            {
                PendingOrder o;
                o.tick = SimWorld::OrderTick(simTick_);
                o.actor = int(i);
                o.target = -1;
                o.cell = CPos::Make(cx, cy, 0);
                o.kind = ORDER_RALLY;
                orders_.push_back(o);
            }
            continue;
        }
        // Transforms' DeployOrderTargeter: a right click on the selected unit itself deploys it (the mcv)
        if (hover == int(i) && actors[i].eco >= 0 && world_->EcoOf(actors[i]).hasTransform && world_->CanDeployTransform(int(i)))
        {
            PendingOrder o;
            o.tick = SimWorld::OrderTick(simTick_);
            o.actor = int(i);
            o.target = -1;
            o.cell = CPos::Make(cx, cy, 0);
            o.kind = ORDER_DEPLOY;
            orders_.push_back(o);
            continue;
        }
        // Repairable's EnterAlliedActorTargeter "Repair": a damaged unit onto one of its RepairActors (the repair pad)
        if (hover >= 0 && !enemy && world_->CanRepairAt(actors[i], actors[size_t(hover)]))
        {
            PendingOrder o;
            o.tick = SimWorld::OrderTick(simTick_);
            o.actor = int(i);
            o.target = hover;
            o.cell = CPos::Make(cx, cy, 0);
            o.kind = ORDER_REPAIR;
            orders_.push_back(o);
            continue;
        }
        if (ModifiedUnitOrder(in, int(i), hover, enemy, cx, cy)) // package D: force fire / move, capture
            continue;
        // Units that cannot attack ignore an attack click, as OpenRA's targeters offer them none.
        const bool attack = enemy && world_->HasAttack(actors[i]);
        if (!attack && (enemy || actors[i].mobileType < 0))
            continue;
        if (!voiced)
            sounds_.PlayVoice(actors[i].type, actors[i].owner, "Action"); // AttackBase/Mobile Voice: Action
        voiced = true;
        PendingOrder o;
        o.tick = SimWorld::OrderTick(simTick_);
        o.actor = int(i);
        o.target = attack ? hover : -1;
        o.kind = ORDER_UNIT;
        o.cell = CPos::Make(cx, cy, 0);
        orders_.push_back(o);
    }
}

bool Game::IsEnemy(const SimWorld::Actor& a) const
{
    // shortcut: player relationships as 01a sets them (everyone but Neutral is hostile to us).
    return a.inWorld && a.hp > 0 && a.owner != localPlayer_ && a.owner != "Neutral" && Seen(a);
}

bool Game::Seen(const SimWorld::Actor& a) const
{
    // (frozen actors: DrawFrozenActors, package D)
    return localIndex_ < 0 || world_->CanBeViewedByPlayer(a, localIndex_);
}

bool Game::LoadRadar(const PackFile& pack)
{
    radarW_ = radarH_ = 0;
    radarTypes_.clear();
    const int e = pack.FindEntry("radar");
    if (e < 0 || pack.EntryType(e) != PACK_TYPE_RDR1)
        return false;
    std::vector<uint8_t> b(pack.EntrySize(e));
    if (b.size() < 4 || !pack.ReadEntryConst(e, &b[0], b.size()))
        return false;
    const int w = PackFile::ReadU16(&b[0]), h = PackFile::ReadU16(&b[2]);
    size_t p = 4 + size_t(w) * h * 2;
    if (p + 5 > b.size() || w != world_->MapWidth() || h != world_->MapHeight())
        return false;
    radarTerrain_.assign(b.begin() + 4, b.begin() + long(p));
    radarSpice_[0] = b[p];
    radarSpice_[1] = b[p + 1];
    radarConcrete_[0] = b[p + 2];
    radarConcrete_[1] = b[p + 3];
    p += 4;
    const int types = b[p++];
    for (int t = 0; t < types; ++t)
    {
        if (p >= b.size() || p + 1 + b[p] > b.size())
            return false;
        radarTypes_.push_back(std::string(reinterpret_cast<const char*>(&b[p + 1]), b[p]));
        p += 1 + b[p];
    }
    radarW_ = w;
    radarH_ = h;
    return p == b.size();
}

// IngameRadarDisplayLogic: the radar is up while one of the player's ProvidesRadar actors is
// enabled -- the D2k outpost's RequiresCondition !disabled, i.e. not on low power.
bool Game::RadarAvailable() const
{
    if (radarW_ == 0 || localIndex_ < 0 ||
        world_->PowerProvided(localIndex_) < world_->PowerDrained(localIndex_))
        return false;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    for (size_t i = 0; i < actors.size(); ++i)
        if (actors[i].inWorld && actors[i].owner == localPlayer_)
            for (size_t t = 0; t < radarTypes_.size(); ++t)
                if (actors[i].type == radarTypes_[t])
                    return true;
    return false;
}

// RadarWidget: the map bounds scaled to the panel (whole pixels per cell here), each cell its
// colour pair (left / right half), shroud black, fog darkened, owner-coloured actor cells
// (AppearsOnRadar; enemies only where seen), the view as a white frame; a click centres the view.
void Game::DrawRadar(InputState& in, FrameBuffer& fb, int x, int y, int w, int h)
{
    const int bx = world_->BoundsX(), by = world_->BoundsY();
    const int cols = mission_->WorldW() / 32, rows = mission_->WorldH() / 32;
    if (cols <= 0 || rows <= 0)
        return;
    // shortcut: whole pixels per cell; RadarWidget scales by a fractional factor.
    const int scale = (w / cols < h / rows ? w / cols : h / rows) > 0 ? (w / cols < h / rows ? w / cols : h / rows) : 1;
    const int ox = x + (w - cols * scale) / 2, oy = y + (h - rows * scale) / 2;
    const uint8_t black = darkLut_[0][0];
    std::vector<uint8_t> cell(size_t(cols) * rows * 2);
    for (int cy = 0; cy < rows; ++cy)
        for (int cx = 0; cx < cols; ++cx)
        {
            const CPos c = CPos::Make(cx + bx, cy + by, 0);
            uint8_t l, r;
            if (!world_->IsExplored(localIndex_, c))
                l = r = black;
            else
            {
                const size_t m = (size_t(c.Y()) * radarW_ + c.X()) * 2;
                l = radarTerrain_[m];
                r = radarTerrain_[m + 1];
                const size_t k = size_t(c.Y()) * world_->MapWidth() + c.X();
                if (k < concreteShown_.size() && concreteShown_[k])
                {
                    l = radarConcrete_[0];
                    r = radarConcrete_[1];
                }
                else if (k < spiceDensity_.size() && spiceDensity_[k])
                {
                    l = radarSpice_[0];
                    r = radarSpice_[1];
                }
                if (!world_->IsVisible(localIndex_, c))
                {
                    l = darkLut_[2][l];
                    r = darkLut_[2][r];
                }
            }
            cell[(size_t(cy) * cols + cx) * 2] = l;
            cell[(size_t(cy) * cols + cx) * 2 + 1] = r;
        }
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    for (size_t i = 0; i < actors.size(); ++i)
    {
        const SimWorld::Actor& a = actors[i];
        if (!a.inWorld || !world_->HasPosition(a) || !Seen(a))
            continue;
        const int bank = PlayerBankOf(a.owner);
        if (bank < 0)
            continue;
        uint8_t lut[256];
        BuildPlayerLutRange(bank, 240, 16, 128, lut);
        const uint8_t colour = lut[248];
        const int cx = a.pos.x / 1024 - bx, cy = a.pos.y / 1024 - by;
        if (cx >= 0 && cy >= 0 && cx < cols && cy < rows)
            cell[(size_t(cy) * cols + cx) * 2] = cell[(size_t(cy) * cols + cx) * 2 + 1] = colour;
    }
    for (int cy = 0; cy < rows; ++cy)
        for (int py = 0; py < scale; ++py)
        {
            uint8_t* row = fb.pixels + size_t(oy + cy * scale + py) * fb.width;
            for (int cx = 0; cx < cols; ++cx)
                for (int px = 0; px < scale; ++px)
                    row[ox + cx * scale + px] = cell[(size_t(cy) * cols + cx) * 2 + (px < scale / 2 ? 0 : 1)];
        }
    // The view (the whole window under the sidebar, as OpenRA's viewport).
    const uint8_t white = ui_.Colour(COLOUR_WHITE);
    const int vx0 = ox + camera_.x * scale / 32, vy0 = oy + camera_.y * scale / 32;
    const int vx1 = ox + (camera_.x + kMapViewW) * scale / 32, vy1 = oy + (camera_.y + kH) * scale / 32;
    for (int xx = vx0; xx <= vx1; ++xx)
        for (int k = 0; k < 2; ++k)
        {
            const int yy = k ? vy1 : vy0;
            if (xx >= ox && xx < ox + cols * scale && yy >= oy && yy < oy + rows * scale)
                fb.pixels[size_t(yy) * fb.width + xx] = white;
        }
    for (int yy = vy0; yy <= vy1; ++yy)
        for (int k = 0; k < 2; ++k)
        {
            const int xx = k ? vx1 : vx0;
            if (xx >= ox && xx < ox + cols * scale && yy >= oy && yy < oy + rows * scale)
                fb.pixels[size_t(yy) * fb.width + xx] = white;
        }
    // A left press or drag on the radar centres the view there.
    if (in.mouseDown[MOUSE_LEFT] && in.mouseX >= ox && in.mouseX < ox + cols * scale && in.mouseY >= oy &&
        in.mouseY < oy + rows * scale && pressX_ >= ox && pressX_ < ox + cols * scale)
    {
        const int maxX = mission_->WorldW() - kMapViewW, maxY = mission_->WorldH() - kH;
        camera_.x = (in.mouseX - ox) * 32 / scale - kMapViewW / 2;
        camera_.y = (in.mouseY - oy) * 32 / scale - kH / 2;
        camera_.x = camera_.x < 0 ? 0 : camera_.x > maxX ? maxX : camera_.x;
        camera_.y = camera_.y < 0 ? 0 : camera_.y > maxY ? maxY : camera_.y;
    }
}

bool Game::LoadDeathArt(const PackFile& pack)
{
    deathArt_.clear();
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        if (pack.EntryType(int(e)) != PACK_TYPE_DTH1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.size() < 2 || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            return false;
        DeathArtInfo d;
        d.type = pack.EntryName(int(e)) + 6; // after "death."
        if (!ArtWanted(d.type))
            continue;
        size_t p = 0;
        d.kind = b[p++];
        const int count = b[p++];
        for (int i = 0; i < count; ++i)
        {
            DeathSeq s;
            if (p >= b.size() || p + 1 + b[p] + 3 > b.size())
                return false;
            s.damageType.assign(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
            p += 1 + b[p];
            s.tickMs = PackFile::ReadU16(&b[p]);
            const int frames = b[p + 2];
            p += 3;
            if (p + 2u * frames > b.size() || s.tickMs <= 0)
                return false;
            for (int f = 0; f < frames; ++f)
            {
                const int sprite = PackFile::ReadU16(&b[p + 2 * f]);
                if (sprite >= mission_->Sprites().frameCount)
                    return false;
                s.frames.push_back(sprite);
            }
            p += 2u * frames;
            d.seqs.push_back(s);
        }
        if (p != b.size())
            return false;
        deathArt_.push_back(d);
    }
    return true;
}

// The combat sounds of the tick just run: the sim's cosmetic fire / impact events (SimWorld::SoundEvents), played
// like OpenRA's Armament.FireBarrel (WeaponInfo.Report at the shooter) and CreateEffectWarhead.DoImpact
// (ImpactSounds at the impact). The clips are picked with the sound engine's own PRNG (OpenRA: LocalRandom).
// Shortcuts: no fog or visibility gating (Sound.Play has none either; only distance attenuates, see
// Sounds::PlayAt); impact sounds follow CreateEffectWarhead's valid actor / terrain check (the sim's effectMask per
// impact, "impf.<weapon>" in the pack; older packs: every impact); a sound beyond about 70 cells is not started.
void Game::PlayCombatSounds()
{
    // Game.cs: Sound.SetListenerPosition(Viewport.CenterPosition), the centre of the window (as the camera's).
    sounds_.SetListener((camera_.x + kW / 2) * 1024 / 32 + world_->BoundsX() * 1024,
                        (camera_.y + kH / 2) * 1024 / 32 + world_->BoundsY() * 1024);
    const std::vector<SimWorld::SoundEvent>& events = world_->SoundEvents();
    for (size_t i = 0; i < events.size(); ++i)
    {
        const SimWorld::SoundEvent& e = events[i];
        const int set = e.weapon >= 0 && size_t(e.weapon) < weaponSound_.size() ? weaponSound_[size_t(e.weapon)] : -1;
        if (e.kind == SimWorld::SOUND_FIRED)
            sounds_.PlayFire(set, e.pos.x, e.pos.y, e.pos.z, uint32_t(simTick_));
        else
        {
            // CreateEffectWarhead.IsValidImpact (gaps-sim): the sim evaluated each CreateEffect warhead at the impact
            uint32_t skip = 0;
            for (int n = 0; n < 32; ++n)
            {
                const int k = world_->ImpactFilterOf(e.weapon, true, n);
                if (k < 0)
                    break;
                if (((e.effectMask >> k) & 1) == 0)
                    skip |= uint32_t(1) << n;
            }
            sounds_.PlayImpact(set, e.pos.x, e.pos.y, e.pos.z, uint32_t(simTick_), skip);
        }
    }
    if (simTick_ % 500 == 0)
        sounds_.LogWorldStats();
}

// WithDeathAnimation.Killed (the first DeathTypes entry the killing blow's damage types contain;
// one sequence each, so no SharedRandom draw) or FireWarheadsOnDeath's CreateEffect explosion, for
// actors that died this tick where the local player can see them.
void Game::SpawnDeaths()
{
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    wasInWorld_.resize(actors.size(), true);
    for (size_t i = 0; i < actors.size(); ++i)
    {
        const SimWorld::Actor& a = actors[i];
        const bool died = wasInWorld_[i] && !a.inWorld && a.isDead;
        wasInWorld_[i] = a.inWorld;
        if (!died)
            continue;
        {
            // DeathSounds.Killed: the Die voice at the actor's position when the killing blow's damage types overlap
            // DeathTypes (OpenRA.Mods.Common/Traits/Sound/DeathSounds.cs); no fog check (Sound.cs has none).
            const char* names[32];
            int count = 0;
            for (int bit = 0; bit < world_->CombatNameCount() && bit < 32; ++bit)
                if (a.deathTypes & (1u << bit))
                    names[count++] = world_->CombatName(bit);
            sounds_.PlayDeath(a.type, a.owner, names, count, a.pos.x, a.pos.y, a.pos.z, uint32_t(simTick_));
        }
        const DeathArtInfo* art = NULL;
        const std::string deathKey = a.type + ArtSuffix(a);
        for (size_t k = 0; k < deathArt_.size(); ++k)
            if (deathArt_[k].type == a.type || deathArt_[k].type == deathKey)
                art = &deathArt_[k];
        if (!art || art->seqs.empty())
            continue;
        if (art->kind == 2 && fx_.Active())
            continue; // package B: FireWarheadsOnDeath's weapon impact explosions are drawn by FxTick (all warheads)
        const CPos cell = CPos::Make(a.pos.x / 1024, a.pos.y / 1024, 0);
        if (localIndex_ >= 0 && !world_->IsVisible(localIndex_, cell))
            continue;
        const DeathSeq* seq = NULL;
        if (art->kind == 2)
            seq = &art->seqs[0];
        else
            for (size_t k = 0; k < art->seqs.size() && !seq; ++k)
                for (int bit = 0; bit < world_->CombatNameCount() && bit < 32; ++bit)
                    if ((a.deathTypes & (1u << bit)) && art->seqs[k].damageType == world_->CombatName(bit))
                        seq = &art->seqs[k];
        if (!seq)
            continue; // no FallbackSequence in the supported rules: OpenRA plays nothing either
        Effect fx;
        fx.pos = a.pos;
        fx.seq = seq;
        fx.start = simTick_;
        fx.bank = -1;
        if (art->kind == 1) // DeathSequencePalette "player"
            fx.bank = PlayerBankOf(a.owner);
        effects_.push_back(fx);
    }
}

void Game::DrawEffects(FrameBuffer& fb)
{
    for (size_t i = 0; i < effects_.size();)
    {
        const Effect& fx = effects_[i];
        // Animation.Tick(40) per world tick: frame = elapsed ms / the sequence's Tick.
        const int frame = int((simTick_ - fx.start) * 40 / fx.seq->tickMs);
        if (frame >= int(fx.seq->frames.size()))
        {
            effects_.erase(effects_.begin() + long(i));
            continue;
        }
        const SpriteFrame& f = mission_->Sprites().frames[fx.seq->frames[size_t(frame)]];
        const int x = (fx.pos.x - world_->BoundsX() * 1024) * 32 / 1024 - camera_.x + f.ox;
        const int y = (fx.pos.y - fx.pos.z - world_->BoundsY() * 1024) * 32 / 1024 - camera_.y + f.oy;
        uint8_t lut[256];
        BuildPlayerLutRange(fx.bank, 240, 16, 128, lut);
        if (x < kMapViewW)
            BlitSprite(fb, f.pixels, f.w, f.h, x, y, lut);
        ++i;
    }
}

bool Game::LoadOverlayArt(const PackFile& pack)
{
    overlayArt_.clear();
    overlayOf_.clear();
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        if (pack.EntryType(int(e)) != PACK_TYPE_OVL1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.size() < 1 || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            return false;
        OverlayArtInfo art;
        art.type = pack.EntryName(int(e)) + 4; // after "ovl."
        if (!ArtWanted(art.type))
            continue;
        size_t p = 0;
        const int count = b[p++];
        for (int l = 0; l < count; ++l)
        {
            if (p + 4 > b.size())
                return false;
            OverlayLayer layer;
            layer.flags = b[p];
            layer.tickMs = PackFile::ReadU16(&b[p + 1]);
            const int variants = b[p + 3];
            p += 4;
            if (layer.tickMs <= 0 || variants == 0)
                return false;
            for (int v = 0; v < variants; ++v)
            {
                if (p + 2 > b.size())
                    return false;
                OverlayVariant var;
                var.state = b[p];
                const int frames = b[p + 1];
                p += 2;
                if (frames == 0 || p + size_t(frames) * 2 > b.size())
                    return false;
                for (int f = 0; f < frames; ++f)
                {
                    const int s = PackFile::ReadU16(&b[p + 2 * size_t(f)]);
                    if (s >= mission_->Sprites().frameCount)
                        return false;
                    var.frames.push_back(s);
                }
                p += size_t(frames) * 2;
                layer.variants.push_back(var);
            }
            if (layer.variants.back().state != 0)
                return false;
            art.layers.push_back(layer);
        }
        if (p != b.size())
            return false;
        overlayArt_.push_back(art);
    }
    return true;
}

// WithIdleOverlay: each overlay over the body (ZOffset +1), the actor's palette, repeating its sequence
// (Animation.Tick(40) per world tick), the damage-state variant RenderSprites.NormalizeSequence picks.
// RequiresCondition !build-incomplete / !severe-damaged hide it; PauseOnCondition disabled (low power) pauses it.
// shortcuts: the animation phase counts from the mission start, not from the actor's creation; a paused
// overlay shows its first frame instead of the frame it stopped at; ToggleConditionOnOrder's powerdown is ignored.
void Game::DrawOverlays(FrameBuffer& fb, size_t index, int bodyX, int bodyY, const SpriteFrame& body, const uint8_t* lut)
{
    if (overlayArt_.empty())
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    if (overlayOf_.size() < actors.size())
        overlayOf_.resize(actors.size(), -2);
    const SimWorld::Actor& a = actors[index];
    if (overlayOf_[index] == -2)
    {
        overlayOf_[index] = -1;
        const std::string key = a.type + ArtSuffix(a);
        for (size_t t = 0; t < overlayArt_.size(); ++t)
            if (overlayArt_[t].type == a.type || overlayArt_[t].type == key)
                overlayOf_[index] = int(t);
    }
    if (overlayOf_[index] < 0)
        return;
    // Health.DamageState: Critical < 25 %, Heavy < 50 %, Medium < 75 %, Light < 100 %.
    const int64_t maxHp = world_->MaxHp(a), hp = a.hp;
    const int state = maxHp <= 0 || hp >= maxHp ? 1 : hp * 100 < maxHp * 25 ? 16 : hp * 100 < maxHp * 50 ? 8
                                                     : hp * 100 < maxHp * 75 ? 4 : 2;
    const int owner = world_->PlayerIndex(a.owner.c_str());
    const bool lowPower = owner >= 0 && world_->ActorDisabled(a); // "disabled": low power or powered down
    const OverlayArtInfo& art = overlayArt_[size_t(overlayOf_[index])];
    for (size_t l = 0; l < art.layers.size(); ++l)
    {
        const OverlayLayer& layer = art.layers[l];
        if (((layer.flags & kOvlNotBuilding) && a.buildIncomplete) || ((layer.flags & kOvlNotSevere) && state >= 8))
            continue;
        const OverlayVariant* v = &layer.variants.back();
        for (size_t k = 0; k + 1 < layer.variants.size(); ++k)
            if (state >= layer.variants[k].state)
            {
                v = &layer.variants[k];
                break;
            }
        const bool paused = (layer.flags & kOvlPauseLowPower) && lowPower;
        const size_t frame = paused ? 0 : size_t((simTick_ * 40 / layer.tickMs) % long(v->frames.size()));
        const SpriteFrame& f = mission_->Sprites().frames[v->frames[frame]];
        // Same anchor as the body: body top-left minus the body's offset plus the overlay's.
        BlitLayer(fb, f, bodyX - body.ox + f.ox, bodyY - body.oy + f.oy, lut);
    }
}

bool Game::LoadBibArt(const PackFile& pack)
{
    bibArt_.clear();
    bibOf_.clear();
    bibSprites_.clear();
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        if (pack.EntryType(int(e)) != PACK_TYPE_BIB1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.size() < 2 || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            return false;
        BibArtInfo bib;
        bib.type = pack.EntryName(int(e)) + 4; // after "bib."
        if (!ArtWanted(bib.type))
            continue;
        size_t p = 0;
        const int cells = b[p++];
        if (cells == 0 || p + size_t(cells) * 6 + 1 > b.size())
            return false;
        for (int i = 0; i < cells; ++i)
        {
            BibCell c;
            c.dx = b[p];
            c.dy = b[p + 1];
            c.ox = int16_t(PackFile::ReadU16(&b[p + 2]));
            c.oy = int16_t(PackFile::ReadU16(&b[p + 4]));
            p += 6;
            bib.cells.push_back(c);
        }
        const int variants = b[p++];
        for (int v = 0; v < variants; ++v)
        {
            if (p >= b.size() || p + 1 + b[p] + size_t(cells) * 2 > b.size())
                return false;
            std::pair<std::string, std::vector<int> > var;
            var.first.assign(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
            p += 1 + b[p];
            for (int i = 0; i < cells; ++i)
            {
                const int s = PackFile::ReadU16(&b[p + 2 * size_t(i)]);
                if (s >= mission_->Sprites().frameCount)
                    return false;
                var.second.push_back(s);
            }
            p += size_t(cells) * 2;
            bib.variants.push_back(var);
        }
        if (p != b.size() || bib.variants.empty() || !bib.variants[0].first.empty())
            return false;
        bibArt_.push_back(bib);
    }
    return true;
}

// WithBuildingBib: the bib cells under each seen building, terrain palette (no player remap). The
// bib renderables sort at the top of the footprint (ZOffset -(offset.Y + CenterOffset.Y + 512)) and
// cover only the bottom rows, so they lie under every actor.
// shortcut: all bibs are drawn before all actors instead of being sorted with them.
void Game::DrawBibs(FrameBuffer& fb)
{
    if (bibArt_.empty())
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    if (bibOf_.size() < actors.size())
    {
        bibOf_.resize(actors.size(), -2);
        bibSprites_.resize(actors.size());
    }
    uint8_t lut[256];
    BuildPlayerLutRange(-1, 240, 16, 128, lut); // identity
    for (size_t i = 0; i < actors.size(); ++i)
    {
        const SimWorld::Actor& a = actors[i];
        if (!a.inWorld || bibOf_[i] == -1)
            continue;
        if (bibOf_[i] == -2)
        {
            // WithBuildingBib.AddedToWorld: "bib-<terrain>" when the image has it, else "bib", per cell.
            bibOf_[i] = -1;
            const std::string key = a.type + ArtSuffix(a);
            for (size_t t = 0; t < bibArt_.size(); ++t)
                if (bibArt_[t].type == a.type || bibArt_[t].type == key)
                    bibOf_[i] = int(t);
            if (bibOf_[i] < 0)
                continue;
            const BibArtInfo& bib = bibArt_[size_t(bibOf_[i])];
            bibSprites_[i].clear();
            for (size_t c = 0; c < bib.cells.size(); ++c)
            {
                const CPos cell = CPos::Make(a.cell.X() + bib.cells[c].dx, a.cell.Y() + bib.cells[c].dy, 0);
                const char* terrain = world_->TerrainTypeAt(cell);
                size_t v = 0;
                for (size_t k = 1; terrain && k < bib.variants.size(); ++k)
                    if (bib.variants[k].first == terrain)
                        v = k;
                bibSprites_[i].push_back(bib.variants[v].second[c]);
            }
        }
        if (!Seen(a))
            continue;
        const BibArtInfo& bib = bibArt_[size_t(bibOf_[i])];
        for (size_t c = 0; c < bib.cells.size(); ++c)
        {
            const SpriteFrame& f = mission_->Sprites().frames[bibSprites_[i][c]];
            const int x = (a.pos.x + bib.cells[c].ox - world_->BoundsX() * 1024) * 32 / 1024 - camera_.x + f.ox;
            const int y = (a.pos.y + bib.cells[c].oy - world_->BoundsY() * 1024) * 32 / 1024 - camera_.y + f.oy;
            if (x < kMapViewW && x + f.w > 0 && y < kH && y + f.h > 0)
                BlitSprite(fb, f.pixels, f.w, f.h, x, y, lut);
        }
    }
}

bool Game::LoadSpiceArt(const PackFile& pack)
{
    // The concrete tiles come with the spice art (both are terrain overlays).
    const int ci = pack.FindEntry("concreteart");
    if (ci < 0 || pack.EntryType(ci) != PACK_TYPE_CON1)
        return false;
    concreteArt_.assign(pack.EntrySize(ci), 0);
    if (concreteArt_.empty() || !pack.ReadEntryConst(ci, &concreteArt_[0], concreteArt_.size()))
        return false;
    concreteTiles_ = concreteArt_[0];
    if (concreteTiles_ == 0 || concreteArt_.size() != 1u + size_t(concreteTiles_) * 32 * 32)
        return false;
    const int idx = pack.FindEntry("spiceart");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_SPC1)
        return false;
    spiceArt_.assign(pack.EntrySize(idx), 0);
    if (spiceArt_.size() < 3 || !pack.ReadEntryConst(idx, &spiceArt_[0], spiceArt_.size()))
        return false;
    const uint8_t* b = &spiceArt_[0];
    const size_t n = spiceArt_.size();
    size_t p = 0;
    if (b[p++] != 1)
        return false;
    spiceVariants_ = b[p++];
    spiceFrames_ = b[p++];
    if (spiceVariants_ == 0 || spiceFrames_ < 50)
        return false; // D2kResourceRenderer.SpriteMap uses frames up to 49
    spiceSprites_.clear();
    for (int k = 0; k < spiceVariants_ * spiceFrames_; ++k)
    {
        if (p + 4 > n)
            return false;
        ShroudSprite sp;
        sp.x = int8_t(b[p]);
        sp.y = int8_t(b[p + 1]);
        sp.w = b[p + 2];
        sp.h = b[p + 3];
        p += 4;
        if (p + size_t(sp.w) * sp.h > n)
            return false;
        sp.levels = b + p;
        p += size_t(sp.w) * sp.h;
        spiceSprites_.push_back(sp);
    }
    return p == n;
}

// D2kResourceRenderer.SpriteMap: ClearSides (1 Left, 2 Top, 4 Right, 8 Bottom, 16 TopLeft,
// 32 TopRight, 64 BottomLeft, 128 BottomRight) -> frame.
static int SpiceSpriteIndex(int clear)
{
    static const struct { uint8_t sides, frame; } kMap[] = {
        { 1 | 2 | 240, 2 }, { 2 | 4 | 240, 3 }, { 1 | 8 | 240, 4 }, { 4 | 8 | 240, 5 }, { 1 | 240, 6 },
        { 4 | 240, 7 }, { 2 | 240, 8 }, { 8 | 240, 9 }, { 1 | 2 | 16 | 32 | 64, 10 }, { 2 | 4 | 16 | 32 | 128, 11 },
        { 1 | 8 | 16 | 64 | 128, 12 }, { 4 | 8 | 32 | 64 | 128, 13 }, { 1 | 2 | 4 | 240, 14 }, { 1 | 4 | 8 | 240, 15 },
        { 1 | 2 | 8 | 240, 16 }, { 2 | 4 | 8 | 240, 17 }, { 2 | 16 | 32, 18 }, { 4 | 32 | 128, 19 },
        { 1 | 16 | 64, 20 }, { 8 | 64 | 128, 21 }, { 16, 22 }, { 32, 23 }, { 64, 24 }, { 128, 25 },
        { 1 | 16 | 64 | 128, 26 }, { 4 | 32 | 64 | 128, 27 }, { 2 | 16 | 32 | 128, 28 }, { 2 | 16 | 32 | 64, 29 },
        { 32 | 64 | 128, 30 }, { 16 | 64 | 128, 31 }, { 16 | 32 | 128, 32 }, { 16 | 32 | 64, 33 }, { 32 | 128, 34 },
        { 16 | 32, 35 }, { 32 | 64, 36 }, { 16 | 64, 37 }, { 64 | 128, 38 }, { 16 | 128, 39 }, { 240, 40 },
        { 1 | 4 | 240, 41 }, { 2 | 8 | 240, 42 }, { 255, 44 }, { 1 | 16 | 32 | 64, 46 }, { 4 | 16 | 32 | 128, 47 },
        { 8 | 32 | 64 | 128, 48 }, { 8 | 16 | 64 | 128, 49 },
    };
    for (size_t i = 0; i < sizeof(kMap) / sizeof(kMap[0]); ++i)
        if (kMap[i].sides == clear)
            return kMap[i].frame;
    return -1;
}

// D2kResourceRenderer.UpdateRenderedSpriteInner for one cell, from the rendered contents.
void Game::SpiceFrame(int x, int y)
{
    const int w = world_->MapWidth(), h = world_->MapHeight();
    if (x < 0 || y < 0 || x >= w || y >= h)
        return;
    uint8_t& frame = spiceFrame_[size_t(y) * w + x];
    const int density = spiceDensity_[size_t(y) * w + x];
    if (density == 0)
    {
        frame = 255;
        return;
    }
    struct { int dx, dy, bits; } const kN[8] = {
        { 0, -1, 2 | 16 | 32 }, { -1, 0, 1 | 16 | 64 }, { 1, 0, 4 | 32 | 128 }, { 0, 1, 8 | 64 | 128 },
        { -1, -1, 16 }, { 1, -1, 32 }, { -1, 1, 64 }, { 1, 1, 128 },
    };
    int clear = 0;
    for (int k = 0; k < 8; ++k)
    {
        const int nx = x + kN[k].dx, ny = y + kN[k].dy;
        const bool contains = nx >= 0 && ny >= 0 && nx < w && ny < h && spiceDensity_[size_t(ny) * w + nx] != 0;
        if (!contains)
            clear |= kN[k].bits;
    }
    if (clear == 0)
        frame = uint8_t(density > world_->ResourceMaxDensity() / 2 ? 1 : 0);
    else
    {
        const int i = SpiceSpriteIndex(clear);
        frame = uint8_t(i < 0 ? 0 : i); // OpenRA throws for a missing ClearSides: never seen in D2k maps
    }
}

// ResourceRenderer: everything at load; afterwards a cell's rendered contents follow the
// simulation only while the player sees it (TickRender skips cells that FogObscures), and a
// changed cell redraws itself and its neighbours (D2kResourceRenderer.UpdateRenderedSprite).
void Game::UpdateSpice(bool all)
{
    const int w = world_->MapWidth(), h = world_->MapHeight();
    if (all || concreteShown_.size() != size_t(w) * size_t(h))
        concreteShown_.assign(size_t(w) * h, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const CPos cell = CPos::Make(x, y, 0);
            if (all || localIndex_ < 0 || world_->IsVisible(localIndex_, cell))
                concreteShown_[size_t(y) * w + x] = world_->HasConcrete(cell) ? 1 : 0;
        }
    if (all || spiceDensity_.size() != size_t(w) * size_t(h))
    {
        spiceDensity_.assign(size_t(w) * h, 0);
        spiceFrame_.assign(size_t(w) * h, 255);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                spiceDensity_[size_t(y) * w + x] = uint8_t(world_->ResourceDensity(CPos::Make(x, y, 0)));
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                SpiceFrame(x, y);
        return;
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const CPos cell = CPos::Make(x, y, 0);
            const int d = world_->ResourceDensity(cell);
            if (d == spiceDensity_[size_t(y) * w + x] || (localIndex_ >= 0 && !world_->IsVisible(localIndex_, cell)))
                continue;
            spiceDensity_[size_t(y) * w + x] = uint8_t(d);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    SpiceFrame(x + dx, y + dy);
        }
}

void Game::DrawSpice(FrameBuffer& fb)
{
    if (spiceFrames_ == 0)
        return;
    const int w = world_->MapWidth(), h = world_->MapHeight();
    const int cx0 = camera_.x / 32 - 1, cy0 = camera_.y / 32 - 1;
    for (int cy = cy0; cy * 32 - camera_.y < kH + 32; ++cy)
        for (int cx = cx0; cx * 32 - camera_.x < kMapViewW + 32; ++cx)
        {
            const int x = cx + world_->BoundsX(), y = cy + world_->BoundsY();
            if (x < 0 || y < 0 || x >= w || y >= h)
                continue;
            if (concreteShown_[size_t(y) * w + x])
            {
                // PickAny: OpenRA picks the tile with Game.CosmeticRandom; here a hash of the cell.
                const int t = int((unsigned(x) * 5u + unsigned(y) * 11u) % unsigned(concreteTiles_));
                const uint8_t* tile = &concreteArt_[1 + size_t(t) * 32 * 32];
                const int x0 = cx * 32 - camera_.x, y0 = cy * 32 - camera_.y;
                for (int yy = 0; yy < 32; ++yy)
                {
                    const int py = y0 + yy;
                    if (py < 0 || py >= kH)
                        continue;
                    for (int xx = 0; xx < 32; ++xx)
                    {
                        const int px = x0 + xx;
                        if (px >= 0 && px < kMapViewW && tile[yy * 32 + xx])
                            fb.pixels[size_t(py) * fb.width + px] = tile[yy * 32 + xx];
                    }
                }
            }
            const int frame = spiceFrame_[size_t(y) * w + x];
            if (frame == 255)
                continue;
            // OpenRA picks the variant with World.LocalRandom (cosmetic): a fixed hash of the cell.
            const int variant = int((unsigned(x) * 7u + unsigned(y) * 13u) % unsigned(spiceVariants_));
            const ShroudSprite& s = spiceSprites_[size_t(variant * spiceFrames_ + frame)];
            const int x0 = cx * 32 - camera_.x + s.x, y0 = cy * 32 - camera_.y + s.y;
            for (int yy = 0; yy < s.h; ++yy)
            {
                const int py = y0 + yy;
                if (py < 0 || py >= kH)
                    continue;
                uint8_t* row = fb.pixels + size_t(py) * fb.width;
                const uint8_t* src = s.levels + size_t(yy) * s.w;
                for (int xx = 0; xx < s.w; ++xx)
                {
                    const int px = x0 + xx;
                    if (src[xx] && px >= 0 && px < kMapViewW)
                        row[px] = src[xx];
                }
            }
        }
}

bool Game::LoadShroudArt(const PackFile& pack)
{
    const int idx = pack.FindEntry("shroudart");
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_SHA1)
        return false;
    shroudArt_.assign(pack.EntrySize(idx), 0);
    if (shroudArt_.size() < 6 || !pack.ReadEntryConst(idx, &shroudArt_[0], shroudArt_.size()))
        return false;
    const uint8_t* b = &shroudArt_[0];
    const size_t n = shroudArt_.size();
    size_t p = 0;
    if (b[p++] != 1)
        return false; // unknown version
    shroudVariants_ = b[p++];
    shroudPerVariant_ = b[p++];
    const int indexCount = b[p++];
    if (indexCount + 1 != shroudPerVariant_ || p + size_t(indexCount) + 2 > n)
        return false;
    memset(edgeToSprite_, 0xff, sizeof(edgeToSprite_));
    for (int i = 0; i < indexCount; ++i)
        edgeToSprite_[b[p++] & 15] = uint8_t(i);
    edgeToSprite_[b[p++] & 15] = uint8_t(shroudPerVariant_ - 1);
    if (b[p++] != 0)
        return false; // UseExtendedIndex
    for (int pass = 0; pass < 2; ++pass)
    {
        shroudSprites_[pass].clear();
        for (int k = 0; k < shroudVariants_ * shroudPerVariant_; ++k)
        {
            if (p + 4 > n)
                return false;
            ShroudSprite sp;
            sp.x = int8_t(b[p]);
            sp.y = int8_t(b[p + 1]);
            sp.w = b[p + 2];
            sp.h = b[p + 3];
            p += 4;
            if (p + size_t(sp.w) * sp.h > n)
                return false;
            sp.levels = b + p;
            p += size_t(sp.w) * sp.h;
            shroudSprites_[pass].push_back(sp);
        }
    }
    // The fast fill in DrawShroud is exact only when every variant's full shroud sprite is a level-0 cell.
    fullShroudBlack_ = true;
    for (int v = 0; v < shroudVariants_; ++v)
    {
        const ShroudSprite& f = shroudSprites_[0][size_t(v * shroudPerVariant_ + shroudPerVariant_ - 1)];
        fullShroudBlack_ = fullShroudBlack_ && f.x == 0 && f.y == 0 && f.w == 32 && f.h == 32;
        for (int i = 0; fullShroudBlack_ && i < 32 * 32; ++i)
            fullShroudBlack_ = f.levels[i] == 0;
    }
    return p == n;
}

// ShroudRenderer.GetEdges with UseExtendedIndex false: a hidden side shades its two corners, a hidden
// diagonal its corner; cells outside the map count as hidden. Corner bits: 1 TL, 2 TR, 4 BR, 8 BL.
int Game::CellEdges(CPos cell, bool fogMask) const
{
    const int x = cell.X(), y = cell.Y();
    struct { int dx, dy, bits; } const kN[8] = {
        { 0, -1, 1 | 2 }, { 1, 0, 2 | 4 }, { 0, 1, 4 | 8 }, { -1, 0, 1 | 8 },
        { -1, -1, 1 }, { 1, -1, 2 }, { 1, 1, 4 }, { -1, 1, 8 },
    };
    int edges = 0;
    for (int k = 0; k < 8; ++k)
    {
        const CPos n = CPos::Make(x + kN[k].dx, y + kN[k].dy, 0);
        const bool seen = fogMask ? world_->IsVisible(localIndex_, n) : world_->IsExplored(localIndex_, n);
        if (!seen)
            edges |= kN[k].bits;
    }
    return edges;
}

void Game::UpdateShroudEdges(bool all)
{
    if (localIndex_ < 0)
        return;
    const int w = world_->MapWidth(), h = world_->MapHeight();
    const size_t n = size_t(w) * size_t(h);
    if (shroudEdges_.size() != n)
    {
        shroudEdges_.assign(n, 0);
        all = true;
    }
    struct Local
    {
        static void One(Game& g, int x, int y, int w, int h)
        {
            if (x < 0 || y < 0 || x >= w || y >= h)
                return;
            const CPos cell = CPos::Make(x, y, 0);
            int shroud, fog;
            if (!g.world_->IsExplored(g.localIndex_, cell))
                shroud = fog = 15; // notVisibleEdgesPair
            else
            {
                shroud = g.CellEdges(cell, false);
                fog = g.world_->IsVisible(g.localIndex_, cell) ? g.CellEdges(cell, true) : 15;
            }
            g.shroudEdges_[size_t(y) * w + x] = uint8_t(shroud | fog << 4);
        }
    };
    if (all)
    {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                Local::One(*this, x, y, w, h);
        return;
    }
    // ShroudRenderer.UpdateShroudCell: a changed cell dirties itself and its 8 neighbours.
    const std::vector<CPos>& changed = world_->ShroudChanges(localIndex_);
    for (size_t i = 0; i < changed.size(); ++i)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                Local::One(*this, changed[i].X() + dx, changed[i].Y() + dy, w, h);
}

void Game::DrawShroudSprite(FrameBuffer& fb, const ShroudSprite& s, int x0, int y0)
{
    for (int yy = 0; yy < s.h; ++yy)
    {
        const int y = y0 + s.y + yy;
        if (y < 0 || y >= kH)
            continue;
        uint8_t* row = fb.pixels + size_t(y) * fb.width;
        const uint8_t* lv = s.levels + size_t(yy) * s.w;
        for (int xx = 0; xx < s.w; ++xx)
        {
            const int x = x0 + s.x + xx;
            if (lv[xx] < 4 && x >= 0 && x < kMapViewW)
                row[x] = darkLut_[lv[xx]][row[x]];
        }
    }
}

// ShroudRenderer.RenderShroud: per cell the fog sprite, then the shroud sprite, of the cell's
// variant (OpenRA picks it with the cosmetic random; here a fixed hash of the cell).
void Game::DrawShroud(FrameBuffer& fb)
{
    if (localIndex_ < 0 || shroudPerVariant_ == 0)
        return;
    if (darkLutGen_ != fb.paletteGen)
    {
        darkLutGen_ = fb.paletteGen;
        for (int l = 0; l < 4; ++l)
            for (int i = 0; i < 256; ++i)
                darkLut_[l][i] = l == 0 ? Ui::NearestColour(fb, 0, 0, 0)
                                        : Ui::NearestColour(fb, int((fb.palette[i] >> 16) & 255) * l / 4,
                                                            int((fb.palette[i] >> 8) & 255) * l / 4,
                                                            int(fb.palette[i] & 255) * l / 4);
    }
    // One cell of margin: edge sprites may reach into the neighbouring cells.
    const int cx0 = camera_.x / 32 - 1, cy0 = camera_.y / 32 - 1;
    for (int cy = cy0; cy * 32 - camera_.y < kH + 32; ++cy)
        for (int cx = cx0; cx * 32 - camera_.x < kMapViewW + 32; ++cx)
        {
            const CPos cell = CPos::Make(cx + world_->BoundsX(), cy + world_->BoundsY(), 0);
            int shroud = 15, fog = 15; // outside the map: hidden
            if (cell.X() >= 0 && cell.Y() >= 0 && cell.X() < world_->MapWidth() && cell.Y() < world_->MapHeight())
            {
                const uint8_t e = shroudEdges_[size_t(cell.Y()) * world_->MapWidth() + cell.X()];
                shroud = e & 15;
                fog = e >> 4;
            }
            if (shroud == 0 && fog == 0)
                continue;
            const int variant = int((unsigned(cell.X()) * 7u + unsigned(cell.Y()) * 13u) % unsigned(shroudVariants_));
            const int x0 = cx * 32 - camera_.x, y0 = cy * 32 - camera_.y;
            if (shroud == 15 && shroudSprites_[0][size_t(variant * shroudPerVariant_ + edgeToSprite_[15])].x == 0 &&
                fullShroudBlack_)
            {
                // The full shroud sprite is the whole cell at level 0: plain black, nothing under it shows.
                const int xa = x0 < 0 ? 0 : x0, xb = x0 + 32 < kMapViewW ? x0 + 32 : kMapViewW;
                for (int y = y0 < 0 ? 0 : y0; y < y0 + 32 && y < kH && xa < xb; ++y)
                    memset(fb.pixels + size_t(y) * fb.width + xa, darkLut_[0][0], size_t(xb - xa));
                continue;
            }
            if (fog && edgeToSprite_[fog] != 0xff)
                DrawShroudSprite(fb, shroudSprites_[1][size_t(variant * shroudPerVariant_ + edgeToSprite_[fog])], x0, y0);
            if (shroud && edgeToSprite_[shroud] != 0xff)
                DrawShroudSprite(fb, shroudSprites_[0][size_t(variant * shroudPerVariant_ + edgeToSprite_[shroud])],
                                 x0, y0);
        }
}

void Game::PauseMenu(InputState& in, FrameBuffer& fb)
{
    if (SaveBrowserOpen()) // save/load: the save dialog replaces the menu
    {
        SaveBrowser(in, fb, true);
        return;
    }
    // GameInfoObjectivesLogic: the local player's objectives and their state, above the buttons.
    const MissionScript* script = world_ ? world_->Script() : NULL;
    if (script && localIndex_ >= 0 && script->HasObjectives(localIndex_))
    {
        const std::vector<ScriptObjective>& obj = script->Objectives(localIndex_);
        const int ow = 560, ox = (kW - ow) / 2, oy = 20, textW = ow - 24 - 120;
        // Measure the wrapped descriptions first (WrappedText draws nothing outside its clip).
        std::vector<int> heights;
        int oh = 44;
        for (size_t i = 0; i < obj.size(); ++i)
        {
            heights.push_back(ui_.WrappedText(fb, FONT_REGULAR, obj[i].description.c_str(), 0, -10000, textW,
                                              COLOUR_WHITE, 0, 0) + 4);
            oh += heights.back();
        }
        ui_.Panel(fb, "dialog", ox, oy, ow, oh);
        ui_.Text(fb, FONT_BOLD, ui_.Str("button-game-info-objectives", "Objectives"), ox, oy + 10, COLOUR_WHITE,
                 ALIGN_CENTER, ow);
        for (size_t i = 0, ly = size_t(oy + 34); i < obj.size(); ly += size_t(heights[i]), ++i)
        {
            const char* state = obj[i].state == ScriptObjective::COMPLETED ? ui_.Str("label-mission-accomplished", "Accomplished")
                              : obj[i].state == ScriptObjective::FAILED ? ui_.Str("label-mission-failed", "Failed")
                                                                         : ui_.Str("label-mission-in-progress", "In progress");
            ui_.WrappedText(fb, FONT_REGULAR, obj[i].description.c_str(), ox + 12, int(ly), textW,
                            obj[i].required ? COLOUR_WHITE : COLOUR_GREY, 0, kH);
            ui_.Text(fb, FONT_REGULAR, state, ox + ow - 12 - 110, int(ly),
                     obj[i].state == ScriptObjective::FAILED ? COLOUR_RED : COLOUR_YELLOW, ALIGN_RIGHT, 110);
        }
    }
    const int w = 200, h = 215, x = (kW - w) / 2, y = (kH - h) / 2 + 60, bx = x + (w - 140) / 2;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("label-menu-buttons-title", "Options"), x, y + 18, COLOUR_WHITE, ALIGN_CENTER, w);
    if (ui_.Button(fb, in, "Resume", bx, y + 55, 140, 30) || in.keyPressed[KEY_ESCAPE])
        screen_ = PLAYING;
    // skirmish-ui: no save of a skirmish yet (the save header needs the skirmish lines: TODO in savegame.cpp)
    if (ui_.Button(fb, in, ui_.Str("button-ingame-save-game", "Save Game"), bx, y + 100, 140, 30, true)) // save/load
        OpenSaveBrowser(true);
    if (ui_.Button(fb, in, skirmishGame_ ? "Abort Game" : "Abort Mission", bx, y + 145, 140, 30))
    {
        if (skirmishGame_)
            LeaveSkirmish(fb);
        else
            screen_ = MISSIONS;
    }
}

} // namespace openra_port
