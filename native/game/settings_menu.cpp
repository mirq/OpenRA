// game/settings_menu.cpp -- the Settings screen (OpenRA's settings panels, fitted to 640x480), the audio
// preferences in openra.ini ([audio] soundvolume, musicvolume, mute, music, mutemenumusic, shuffle,
// repeat) and the glue between the game and the music player (audio/music.h). music+settings.
//
// OpenRA reference: SettingsLogic and its Audio / Input / Display panels (Settings.cs: SoundSettings
// SoundVolume, MusicVolume, Mute, MuteBackgroundMusic, Shuffle, Repeat; the "voice" and speech clips use
// SoundVolume, there is no separate voice volume; VideoVolume has no use here: no videos), MusicPlaylist.
#include "game.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <map>
#include <string>

#include "../engine/log.h"
#include "../engine/settings_ini.h"

namespace openra_port {

namespace {

const int kW = LiveScene::kViewW;
const int kH = LiveScene::kViewH;

enum { kTabAudio, kTabInput, kTabGame, kTabDisplay, kTabCount };
const char* const kTabNames[kTabCount] = { "Audio", "Input", "Game", "Display" };
const char* const kSpeedNames[3] = { "Slow", "Normal", "Fast" };
const char* const kDifficultyNames[3] = { "Easy", "Normal", "Hard" };
const char* const kDifficultyKeys[3] = { "options-difficulty.easy", "options-difficulty.normal",
                                         "options-difficulty.hard" };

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

int IntSetting(const std::map<std::string, std::string>& s, const char* key, int lo, int hi, int fallback)
{
    std::map<std::string, std::string>::const_iterator it = s.find(key);
    if (it == s.end())
        return fallback;
    const int v = atoi(it->second.c_str());
    return v < lo || v > hi ? fallback : v;
}

// 0/1, true/false, yes/no, on/off (any case); anything else keeps the fallback.
bool BoolSetting(const std::map<std::string, std::string>& s, const char* key, bool fallback)
{
    std::map<std::string, std::string>::const_iterator it = s.find(key);
    if (it == s.end())
        return fallback;
    const std::string v = AmigaSettings::Lower(it->second);
    if (v == "1" || v == "true" || v == "yes" || v == "on")
        return true;
    if (v == "0" || v == "false" || v == "no" || v == "off")
        return false;
    return fallback;
}

// A slider percent (linear gain, OpenAL) as the mixer's attenuation in hundredths of a decibel.
int32_t PercentToDb(int percent)
{
    if (percent <= 0)
        return AUDIO_VOLUME_MIN;
    if (percent >= 100)
        return 0;
    return int32_t(2000.0 * log10(double(percent) / 100.0));
}

} // namespace

void Game::AudioPrefsLoad()
{
    std::string text;
    if (ReadText(settingsPath_, &text))
    {
        std::map<std::string, std::string> s;
        AmigaSettings::Parse(text, s);
        audio_.soundVolume = IntSetting(s, "audio.soundvolume", 0, 100, audio_.soundVolume);
        audio_.musicVolume = IntSetting(s, "audio.musicvolume", 0, 100, audio_.musicVolume);
        audio_.mute = BoolSetting(s, "audio.mute", audio_.mute);
        audio_.musicOn = BoolSetting(s, "audio.music", audio_.musicOn);
        audio_.muteMenuMusic = BoolSetting(s, "audio.mutemenumusic", audio_.muteMenuMusic);
        audio_.shuffle = BoolSetting(s, "audio.shuffle", audio_.shuffle);
        audio_.repeat = BoolSetting(s, "audio.repeat", audio_.repeat);
    }
    AudioApply();
}

bool Game::AudioPrefsSave() const
{
    std::string text;
    ReadText(settingsPath_, &text);
    const struct { const char* key; int value; } items[] = {
        { "soundvolume", audio_.soundVolume }, { "musicvolume", audio_.musicVolume }, { "mute", audio_.mute },
        { "music", audio_.musicOn }, { "mutemenumusic", audio_.muteMenuMusic }, { "shuffle", audio_.shuffle },
        { "repeat", audio_.repeat },
    };
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); ++i)
    {
        char value[16];
        snprintf(value, sizeof(value), "%d", items[i].value);
        std::string out;
        if (!AmigaSettings::Rewrite(text, "audio", items[i].key, value, &out))
            return false;
        text.swap(out);
    }
    FILE* f = fopen(settingsPath_, "wb");
    if (!f)
        return false;
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return fclose(f) == 0 && ok;
}

void Game::AudioApply()
{
    sounds_.SetVolume(audio_.mute ? int32_t(AUDIO_VOLUME_MIN) : PercentToDb(audio_.soundVolume));
    music_.SetVolume(audio_.musicVolume);
    music_.SetMute(audio_.mute);
    music_.SetShuffle(audio_.shuffle);
    music_.SetRepeat(audio_.repeat);
    music_.SetMuteBackground(audio_.muteMenuMusic);
    music_.SetEnabled(audio_.musicOn);
}

// The sound output exists (Game::SetAudio): the music plays in its mixer. music.pack lies beside ui.pack;
// without it the game has no music, silently.
void Game::MusicAttach()
{
    char path[192];
    snprintf(path, sizeof(path), "%smusic.pack", dataDir_);
    if (music_.LoadPack(path))
        music_.Attach(sounds_.MixerPtr());
    AudioApply();
}

void Game::MusicFrame(bool inGame)
{
    const int context = inGame ? 1 : 0;
    if (context != musicContext_)
    {
        musicContext_ = context;
        if (inGame)
            music_.EnterMission(uint32_t(time(NULL)));
        else
            music_.EnterMenu();
    }
    music_.Update();
}

// A horizontal slider 0..100 in steps of 5, dragged with the left button. True when the value changed.
bool Game::Slider(FrameBuffer& fb, InputState& in, int id, int x, int y, int w, int* percent)
{
    const int knobW = 14, knobH = 24;
    const bool inside = in.mouseSeen && in.mouseX >= x - 4 && in.mouseX < x + w + 4 && in.mouseY >= y && in.mouseY < y + knobH;
    if (in.mousePressed[MOUSE_LEFT] && inside)
        dragSlider_ = id;
    bool changed = false;
    if (dragSlider_ == id)
    {
        if (in.mouseDown[MOUSE_LEFT])
        {
            int v = ((in.mouseX - x - knobW / 2) * 100 + (w - knobW) / 2) / (w - knobW);
            v = (v + 2) / 5 * 5; // nearest step of 5
            v = v < 0 ? 0 : (v > 100 ? 100 : v);
            if (v != *percent)
            {
                *percent = v;
                changed = true;
            }
        }
        else
            dragSlider_ = -1;
    }
    ui_.Panel(fb, "button-pressed", x, y + 8, w, 8);
    ui_.Panel(fb, dragSlider_ == id ? "button-highlighted" : (inside ? "button-hover" : "button"),
              x + *percent * (w - knobW) / 100, y, knobW, knobH);
    return changed;
}

void Game::SettingsTabAudio(InputState& in, FrameBuffer& fb, int x, int y, int w)
{
    char buf[96];
    bool changed = false;
    const int sx = x + 130, sw = w - 130 - 60;
    ui_.Text(fb, FONT_REGULAR, "Sound Volume:", x, y + 5, COLOUR_WHITE);
    changed |= Slider(fb, in, 0, sx, y, sw, &audio_.soundVolume);
    snprintf(buf, sizeof(buf), "%d%%", audio_.soundVolume);
    ui_.Text(fb, FONT_REGULAR, buf, sx + sw + 10, y + 5, COLOUR_WHITE);
    ui_.Text(fb, FONT_REGULAR, "Music Volume:", x, y + 35, COLOUR_WHITE);
    changed |= Slider(fb, in, 1, sx, y + 30, sw, &audio_.musicVolume);
    snprintf(buf, sizeof(buf), "%d%%", audio_.musicVolume);
    ui_.Text(fb, FONT_REGULAR, buf, sx + sw + 10, y + 35, COLOUR_WHITE);

    const int cw = w / 2 - 5;
    const bool mute = audio_.mute, music = audio_.musicOn, menu = audio_.muteMenuMusic, shuf = audio_.shuffle,
               rep = audio_.repeat;
    ui_.Checkbox(fb, in, "Mute Sound", x, y + 68, cw, 20, &audio_.mute);
    ui_.Checkbox(fb, in, "Music", x + w / 2, y + 68, cw, 20, &audio_.musicOn);
    ui_.Checkbox(fb, in, "Mute Menu Music", x, y + 94, cw, 20, &audio_.muteMenuMusic);
    ui_.Checkbox(fb, in, "Shuffle", x + w / 2, y + 94, cw, 20, &audio_.shuffle);
    ui_.Checkbox(fb, in, "Repeat", x + w / 2, y + 120, cw, 20, &audio_.repeat);
    changed |= mute != audio_.mute || music != audio_.musicOn || menu != audio_.muteMenuMusic ||
               shuf != audio_.shuffle || rep != audio_.repeat;
    if (changed)
        AudioApply();

    // The music player (MusicPlayerLogic): the track now playing, previous / stop-play / next.
    ui_.Text(fb, FONT_BOLD, "Music Player", x, y + 156, COLOUR_YELLOW);
    if (!music_.Available())
    {
        ui_.Text(fb, FONT_REGULAR, "No music installed (music.pack)", x, y + 182, COLOUR_GREY);
        return;
    }
    if (music_.Playing())
        snprintf(buf, sizeof(buf), "%.60s  %d:%02d / %d:%02d", music_.CurrentTitle(), music_.PlayedSeconds() / 60,
                 music_.PlayedSeconds() % 60, music_.CurrentSeconds() / 60, music_.CurrentSeconds() % 60);
    else
        snprintf(buf, sizeof(buf), "%s", audio_.musicOn ? "Stopped" : "Music is off");
    ui_.Text(fb, FONT_REGULAR, buf, x, y + 182, COLOUR_WHITE);
    const int bw = (w - 20) / 3;
    if (ui_.Button(fb, in, "Previous", x, y + 206, bw, 28))
        music_.Prev();
    if (ui_.Button(fb, in, music_.Playing() ? "Stop" : "Play", x + bw + 10, y + 206, bw, 28, audio_.musicOn))
    {
        if (music_.Playing())
            music_.Stop();
        else
            music_.PlayCurrent();
    }
    if (ui_.Button(fb, in, "Next", x + 2 * (bw + 10), y + 206, bw, 28))
        music_.Next();
}

void Game::SettingsMenu(InputState& in, FrameBuffer& fb)
{
    const int w = 460, h = 420, x = (kW - w) / 2, y = (kH - h) / 2, cx = x + 25, cw = w - 50;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, ui_.Str("button-settings-title", "Settings"), x, y + 15, COLOUR_WHITE, ALIGN_CENTER, w);
    const int tw = (cw - 3 * 6) / kTabCount;
    for (int t = 0; t < kTabCount; ++t)
        if (ui_.Button(fb, in, kTabNames[t], cx + t * (tw + 6), y + 42, tw, 28, true, t == settingsTab_))
            settingsTab_ = t;
    {
        // The open tab: a yellow bar under its button.
        const uint8_t yellow = ui_.Colour(COLOUR_YELLOW);
        const int bx = cx + settingsTab_ * (tw + 6);
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < tw; ++c)
                fb.pixels[size_t(y + 72 + r) * size_t(fb.width) + size_t(bx + c)] = yellow;
    }
    const int cy = y + 90;
    if (settingsTab_ == kTabAudio)
        SettingsTabAudio(in, fb, cx, cy, cw);
    else if (settingsTab_ == kTabInput)
    {
        ui_.Checkbox(fb, in, ui_.Str("checkbox-edgescroll-container", "Screen Edge Panning"), cx, cy, 300, 20,
                     &settings_.edgeScroll);
        ui_.Checkbox(fb, in, "Right-Drag Panning", cx, cy + 30, 300, 20, &settings_.dragScroll);
        ui_.Text(fb, FONT_REGULAR, "Scroll Speed:", cx, cy + 71, COLOUR_WHITE);
        if (ui_.Button(fb, in, kSpeedNames[settings_.scrollSpeed], cx + 130, cy + 65, 110, 28))
            settings_.scrollSpeed = (settings_.scrollSpeed + 1) % 3;
        ui_.Text(fb, FONT_SMALL, "Edge panning moves the map with the pointer at the screen edge;", cx, cy + 115,
                 COLOUR_GREY);
        ui_.Text(fb, FONT_SMALL, "right-drag pans while the right button is held. Arrows scroll too.", cx, cy + 130,
                 COLOUR_GREY);
    }
    else if (settingsTab_ == kTabGame)
    {
        ui_.Text(fb, FONT_REGULAR, ui_.Str("dropdown-missionbrowser-difficulty.label", "Difficulty:"), cx, cy + 6,
                 COLOUR_WHITE);
        if (ui_.Button(fb, in, ui_.Str(kDifficultyKeys[settings_.difficulty], kDifficultyNames[settings_.difficulty]),
                       cx + 130, cy, 110, 28))
            settings_.difficulty = (settings_.difficulty + 1) % 3;
        ui_.Text(fb, FONT_SMALL, "The difficulty a mission starts with (the Missions screen can change it).", cx,
                 cy + 45, COLOUR_GREY);
    }
    else
    {
        // The display is fixed by the target: nothing here can be changed.
        ui_.Text(fb, FONT_REGULAR, "Screen: 640 x 480, 8 bit palette", cx, cy, COLOUR_WHITE);
        ui_.Text(fb, FONT_REGULAR, "Output: the RTG card's own mode (CyberGraphX)", cx, cy + 24, COLOUR_WHITE);
        ui_.Text(fb, FONT_REGULAR, "Frame rate: 50 Hz, simulation 25 ticks/s", cx, cy + 48, COLOUR_WHITE);
        ui_.Text(fb, FONT_SMALL, "No display option applies on this target.", cx, cy + 85, COLOUR_GREY);
    }
    if (ui_.Button(fb, in, ui_.Str("button-back", "Back"), x + (w - 140) / 2, y + h - 50, 140, 30) ||
        in.keyPressed[KEY_ESCAPE])
    {
        dragSlider_ = -1;
        if (!settings_.Save(settingsPath_) || !AudioPrefsSave())
            LogLine("game: could not save %s", settingsPath_);
        screen_ = MAIN;
    }
}

} // namespace openra_port
