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
    // Skirmish packs (PackBuilder d2kskirmish): the voices of a playable player are keyed by its FACTION ("voice.<type>.<faction>")
    // and the speech by faction ("speech.<notification>#<faction>"). Before Load: the factions in the game (voices of the others are
    // not loaded) and the local player's (its speech is the one loaded). An empty list = a mission pack (nothing filtered).
    void SetSkirmish(const std::vector<std::string>& factions, const std::string& localFaction);
    // After Load: the owner (player name) whose voices are keyed by `key` (its faction) instead of its own name.
    void SetOwnerKeys(const std::vector<std::pair<std::string, std::string> >& keys) { ownerKeys_ = keys; }
    // A random clip of a voice definition ("Select", "Action", ...) for an actor type and owner.
    // Cosmetic: OpenRA picks voice clips with a random pool outside the simulation.
    void PlayVoice(const std::string& type, const std::string& owner, const char* definition);
    // volume: hundredths of a decibel, 0 = full (DirectSound law, the mixer's).
    void SetVolume(int32_t volume) { volume_ = volume; }
    int32_t Volume() const { return volume_; }
    // A speech notification of the local player's faction ("speech.<notification>").
    void PlaySpeech(const char* notification);

    // ---- world sounds (combat). Positions are world units (1024 per cell), as OpenRA's WPos.
    // The listener is the viewport centre (Game.cs: Sound.SetListenerPosition(Viewport.CenterPosition)).
    void SetListener(int x, int y) { listenerX_ = x; listenerY_ = y; }
    // The index of a weapon's sound set ("wsnd.<weapon>"), -1 if it has none.
    int FindWeaponSet(const char* weapon) const;
    // Armament.FireBarrel: one random Report clip at the shooter's position. tick: the sim tick (the
    // engine's instance limit works per 5 ticks).
    void PlayFire(int set, int x, int y, int z, uint32_t tick);
    // CreateEffectWarhead.DoImpact: per warhead with ImpactSounds, a random clip of its list, then the
    // ImpactSoundChance roll (LocalRandom order: clip first).
    void PlayImpact(int set, int x, int y, int z, uint32_t tick, uint32_t skipMask = 0); // skipMask bit i: impact set i is not valid here (gaps-sim)
    // DeathSounds ("dsnd.<type>") of an actor that died: the Die voice of its type and owner at its position,
    // if the killing blow's damage types (names) overlap DeathTypes (none listed: always).
    void PlayDeath(const std::string& type, const std::string& owner, const char* const* damageTypes, int damageTypeCount,
                   int x, int y, int z, uint32_t tick);
    // One log line of the counters (fired / impact / death played, dropped by the instance limit or too far).
    void LogWorldStats() const;

    // The mixer the output renders (the music stream plays in it; audio/music.h). music+settings
    Mixer* MixerPtr() { return &mixer_; }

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
    struct ImpactSet
    {
        int chance;             // ImpactSoundChance, percent
        std::vector<int> clips;
    };
    struct WeaponSet            // WSN1
    {
        std::string weapon;
        std::vector<int> report;
        std::vector<ImpactSet> impacts;
    };
    struct DeathSound           // DSN1
    {
        std::string type, voice;
        int volume;             // VolumeMultiplier, percent
        std::vector<std::string> deathTypes;
    };
    enum { kChannels = 16 };
    struct Channel              // what a mixer voice plays (the world sounds' instance limit and the steal order)
    {
        uint32_t order;         // start order (the oldest is stolen first)
        uint32_t tick;
        int sample, x, y, z;
        bool world;
    };

    int FindSample(const std::string& name) const;
    int LoadSample(const PackFile& pack, const std::string& file);
    int Play(int sample, int32_t volume, int32_t pan, bool world);
    // Positional play: distance attenuation (OpenAL inverse-distance clamp, the engine's reference / max
    // distance), the instance limit, pan. volumePercent: the sound's own volume multiplier.
    void PlayAt(int sample, int x, int y, int z, int volumePercent, uint32_t tick);
    uint32_t NextRandom();

    Mixer mixer_;
    MixVoice channels_[kChannels];
    Channel info_[kChannels];
    std::vector<Sample> samples_;
    std::vector<Voice> voices_;
    std::vector<WeaponSet> weaponSets_;
    std::vector<DeathSound> deathSounds_;
    std::vector<std::string> skFactions_;
    std::string skLocal_;
    std::vector<std::pair<std::string, std::string> > ownerKeys_;
    const std::string& OwnerKey(const std::string& owner) const;
    uint32_t rate_;
    uint32_t random_;
    uint32_t order_;
    int32_t volume_;
    int32_t peak_;   // largest |sample| output since the last voice (log only)
    int listenerX_, listenerY_;
    uint32_t fired_, impacts_, deaths_, limited_, far_; // counters (log only)
    bool ready_;
};

extern Sounds* g_sounds; // the one the render callback mixes

} // namespace openra_port

#endif
