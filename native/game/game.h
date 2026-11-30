// game/game.h -- the screens of the game: main menu, singleplayer, mission browser, settings,
// playing a mission and its pause menu. Layouts follow mods/d2k/chrome/*.yaml, fitted to 640x480;
// the main menu draws over a live mission map like OpenRA's shellmap.
#ifndef OPENRA_NATIVE_GAME_GAME_H
#define OPENRA_NATIVE_GAME_GAME_H

#include <stddef.h>
#include <stdint.h>

#include "../engine/camera.h"
#include "../engine/livescene.h"
#include "../platform/input.h"
#include "../platform/platform_frame.h"
#include "../ui/ui.h"

namespace openra_port {

struct GameSettings
{
    bool edgeScroll;
    int scrollSpeed;   // 0 slow, 1 normal, 2 fast
    bool dragScroll;   // right-button drag pans (OpenRA "Alternate Mouse Panning" off = right drag)
    int difficulty;    // 0 easy, 1 normal, 2 hard (map lobby option)

    GameSettings() : edgeScroll(true), scrollSpeed(1), dragScroll(true), difficulty(0) {}

    // Reads `path` if it exists; unknown or missing keys keep their defaults.
    void Load(const char* path);
    // Rewrites `path` keeping its other lines and comments. False when it cannot be written.
    bool Save(const char* path) const;
    ScrollSettings Scroll() const;
};

class Game
{
public:
    Game();
    ~Game();

    // dataDir: where ui.pack and <map>.pack live (e.g. "RAM:"). settingsPath: the ini file.
    // The first available campaign map is the menu background.
    bool Init(const char* dataDir, const char* settingsPath, FrameBuffer& fb, char* err, size_t errLen);

    // One frame: input, then drawing into fb. False once the player chose Quit.
    bool Frame(InputState& in, FrameBuffer& fb, uint32_t frame);

private:
    enum Screen { MAIN, SINGLEPLAYER, MISSIONS, SETTINGS, PLAYING, PAUSE };
    enum { kMaxMissions = 64 };

    struct Mission
    {
        const char* dir;     // map directory name, e.g. "atreides-01a"
        int dirLen;
        const char* title;
        int titleLen;
        const char* campaign;
        int campaignLen;
        bool available;      // its pack exists in dataDir
    };

    void MainMenu(InputState& in, FrameBuffer& fb);
    void SingleplayerMenu(InputState& in, FrameBuffer& fb);
    void MissionBrowser(InputState& in, FrameBuffer& fb);
    void SettingsMenu(InputState& in, FrameBuffer& fb);
    void Playing(InputState& in, FrameBuffer& fb, uint32_t frame);
    void PauseMenu(InputState& in, FrameBuffer& fb);
    bool StartMission(int index, FrameBuffer& fb);
    void PackPath(int index, char* out, size_t outLen) const;

    Ui ui_;
    LiveScene background_;
    LiveScene* mission_; // the mission being played, NULL in the menus
    Camera camera_;
    GameSettings settings_;
    Screen screen_;
    Mission missions_[kMaxMissions];
    int missionCount_;
    int selected_;
    int listScroll_;
    bool quit_;
    char dataDir_[128];
    char settingsPath_[128];
    char status_[96];
};

} // namespace openra_port

#endif
