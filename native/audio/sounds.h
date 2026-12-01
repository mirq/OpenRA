// audio/sounds.h -- the game's sound effects: a mission pack's decoded sounds (PackBuilder
// D2kSounds "snd.*") mixed by OpenCMR2's mixer into the platform's output, and the unit voices
// ("voice.<type>.<owner>").
#ifndef OPENRA_NATIVE_AUDIO_SOUNDS_H
#define OPENRA_NATIVE_AUDIO_SOUNDS_H

#include <stdint.h>
#include <string>
#include <vector>

#include "mixer.h"
#include "../engine/pack.h"

namespace openra_port {

class Sounds
{
public:
    Sounds();

    // The output rate the platform gave (Platform::OpenAudio); before Load.
    void SetOutputRate(uint32_t rate);
    // Replaces the loaded sounds by a mission pack's. Stops what plays.
    bool Load(const PackFile& pack);
    // A random clip of a voice definition ("Select", "Action", ...) for an actor type and owner.
    // Cosmetic: OpenRA picks voice clips with a random pool outside the simulation.
    void PlayVoice(const std::string& type, const std::string& owner, const char* definition);
    // volume: hundredths of a decibel, 0 = full (DirectSound law, the mixer's).
    void SetVolume(int32_t volume) { volume_ = volume; }
    // A speech notification of the local player's faction ("speech.<notification>").
    void PlaySpeech(const char* notification);

    // Platform::AudioRender
    static void Render(int16_t* stereo, uint32_t frames);

private:
    struct Sample
    {
        std::string name;
        std::vector<uint8_t> pcm;
        MixSample mix;
        uint32_t rate;
    };
    struct Voice
    {
        std::string key;        // "<type>.<owner>"
        std::string definition;
        std::vector<int> clips; // sample indices
    };
    enum { kChannels = 8 };

    int FindSample(const std::string& name) const;
    void Play(int sample);

    Mixer mixer_;
    MixVoice channels_[kChannels];
    std::vector<Sample> samples_;
    std::vector<Voice> voices_;
    uint32_t rate_;
    uint32_t random_;
    int32_t volume_;
    int32_t peak_;   // largest |sample| output since the last voice (log only)
    bool ready_;
};

extern Sounds* g_sounds; // the one the render callback mixes

} // namespace openra_port

#endif
