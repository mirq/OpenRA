// audio/music.h -- the game's music: tracks streamed from music.pack (PackBuilder D2kMusic) into the sound
// mixer, played the way OpenRA's MusicPlaylist trait and Sound.PlayMusic do.
//
// STREAMING. A track is never loaded: the pack's ADPCM bytes are read in 4 KB blocks from the disk (one dos
// Read each; about one block per 0.37 s, i.e. one every 18 frames at 50 Hz, none in the other frames),
// decoded by OpenRA's IMA ADPCM step (ImaAdpcmReader.DecodeImaAdpcmSample, integer only) into a 16 K frame
// mono ring (the allocation holds 64 KB for stereo) that the mixer's MixStream plays at 22050 Hz. Update() runs once per frame in the main
// loop: no thread, no OS call in the frames that do not read, at most 2048 frames decoded per call.
// Memory: ring 64 KB (32 KB used by mono tracks) + read block 4 KB + the track directory; nothing grows.
//
// PLAYLIST (MusicPlaylist.cs, Sound.cs): the playlist is the non-hidden tracks in music.yaml order. The
// shellmap's BackgroundMusic ("options", hidden, AllowMuteBackgroundMusic) plays over the menus and loops;
// a mission starts with a random track (the first of a shuffled copy), then the next in playlist order or,
// with Shuffle, in the shuffled order; with Repeat the track loops; when the game is decided the hidden
// "score" track plays (VictoryMusic / DefeatMusic) and loops. A missing music.pack, or a missing track,
// plays nothing, silently.
#ifndef OPENRA_NATIVE_AUDIO_MUSIC_H
#define OPENRA_NATIVE_AUDIO_MUSIC_H

#include <stdint.h>
#include <stdio.h>

#include <string>
#include <vector>

#include "mixer.h"

namespace openra_port {

#define PACK_TYPE_MUS1 0x4D555331u // 'MUS1' (a music track, PackBuilder D2kMusic "mus.<id>")
#define PACK_TYPE_MPL1 0x4D504C31u // 'MPL1' (the playlist, "playlist")

class Music
{
public:
    Music();
    ~Music();

    // Reads the playlist of a music pack and keeps it open for streaming. False (and nothing is logged
    // beyond one line): no music.
    bool LoadPack(const char* packPath); // not "Open": an AmigaDOS macro
    bool Available() const { return !tracks_.empty(); }
    // The mixer the tracks play in (Sounds' own) and its output rate. Call after Sounds::SetOutputRate:
    // that resets the mixer.
    void Attach(Mixer* mixer);

    // Settings (OpenRA SoundSettings): volume 0..100 percent (MusicVolume, linear gain), Mute, Shuffle, Repeat,
    // MuteBackgroundMusic (only the menu music).
    void SetVolume(int percent);
    void SetMute(bool mute);
    void SetShuffle(bool shuffle) { shuffle_ = shuffle; }
    void SetRepeat(bool repeat) { repeat_ = repeat; }
    void SetMuteBackground(bool mute);
    // Music on / off: off stops the stream and keeps the playlist state, on plays the current track again.
    void SetEnabled(bool enabled);

    // The shellmap: its background music over the menus.
    void EnterMenu();
    // A mission starts: a random track of the playlist. seed: cosmetic randomness (not the simulation's).
    void EnterMission(uint32_t seed);
    // MusicPlaylist.GameOver: the score track, looping. A game without one keeps its music.
    void GameOver();
    // The user's stop (Sound.StopMusic): silence until a track is picked.
    void Stop();
    // A track of the playlist by playlist index (the music player); then the playlist goes on from it.
    void PlayListed(int listIndex);
    // The music player's Play: the current track again, or the first of the playlist.
    void PlayCurrent();
    void Next();
    void Prev();

    // Once a frame from the main loop: refills the ring, starts the next track at the end of one.
    void Update();

    // The music player's view.
    bool Playing() const { return playing_; }
    const char* CurrentTitle() const;
    // Seconds played of the current track.
    int PlayedSeconds() const;
    int CurrentSeconds() const;

    // Host test access (tests/audio/music_test.cpp): the stream the mixer would play (ring, written, consumed) and
    // how many frames of the track the decoder has produced / the track holds.
    MixStream* StreamForTest() { return &stream_; }
    uint32_t DecodedForTest() const { return decoded_; }
    uint32_t FramesForTest() const { return frames_; }
    int ListCountForTest() const { return int(list_.size()); }

private:
    struct Track
    {
        std::string id, title;
        bool hidden;
        int entry;          // pack directory index
        uint32_t offset;    // payload start in the pack
        uint32_t size;
    };

    int Find(const char* id) const;
    uint32_t NextRandom();
    void Shuffle();
    int NextTrack(bool reverse) const;
    void Start(int track);   // opens and prefills the stream; logs; false-safe
    void StopStream();
    void Play();             // the current track unless muted background
    void Refill(int maxFrames, int maxReads);
    bool ReadBlock();
    void ApplyGain();
    int32_t Gain() const;
    void OnEnded();

    std::vector<Track> tracks_;
    std::vector<int> list_;       // the playlist: track indices, non-hidden, music.yaml order
    std::vector<int> shuffled_;   // the same, shuffled at the mission start
    FILE* file_;
    Mixer* mixer_;
    uint32_t outRate_;

    // The stream in play.
    MixStream stream_;
    int16_t* ring_;               // kRingFrames * channels samples (volume applied)
    uint8_t* block_;              // the last bytes read
    int blockLen_, blockPos_;
    int channels_, bits_, codec_;
    uint32_t rate_, frames_, decoded_, readPos_, readEnd_;
    int index_, sample_;          // IMA ADPCM decoder state
    bool streamOn_, playing_, inputDone_;
    int32_t ringGain_;            // the gain the ring's samples were scaled with (Q15)

    int current_;                 // track index, -1 none
    bool currentIsBackground_;
    int background_;              // the track played in the background (options / score), -1 none
    bool allowMuteBackground_;    // the shellmap allows muting its music
    int volume_;
    bool mute_, shuffle_, repeat_, muteBackground_, enabled_;
    uint32_t random_;

    // Counters (log only).
    uint32_t reads_, bytesRead_;
};

} // namespace openra_port

#endif
