// audio/sounds.cpp -- see sounds.h.
#include "sounds.h"

#include <algorithm>
#include <string.h>

#include "../engine/log.h"

namespace openra_port {

Sounds* g_sounds = NULL;

namespace {

// OpenAlSoundEngine.cs: the listener sits 2133 units above the viewport centre (sounds near the middle of the
// screen are not too positional); each source has AL_REFERENCE_DISTANCE 6826 and AL_MAX_DISTANCE 136533 with the
// default inverse-distance-clamped model: gain = ref / d for ref <= d <= max, 1 inside, ref / max beyond.
enum { kListenerZ = 2133, kRefDistance = 6826, kMaxDistance = 136533 };
// Play2D: at most MaxInstancesPerFrame (3) starts of one sound within GroupDistance (2730) in 5 ticks.
enum { kMaxInstances = 3, kGroupDistance = 2730, kGroupTicks = 5 };
// Beyond this gain (Q10) a world sound is not started at all (about 70 cells away): a mixing-budget shortcut, OpenAL
// plays it at -26 dB.
enum { kAudibleGain = 64 };

// 20 * log10(gain) in hundredths of a decibel for a gain in Q10 (1024 = 1.0): linear interpolation between points.
int32_t GainToDb(int32_t gain)
{
    static const int16_t kGain[] = { 1024, 922, 819, 717, 614, 512, 410, 307, 205, 154, 102, 72, 51, 31, 20, 10, 5, 2, 0 };
    static const int16_t kDb[] = { 0, -92, -194, -310, -444, -602, -796, -1046, -1398, -1648, -2000, -2310, -2602, -3046,
                                   -3398, -4000, -4602, -5398, -10000 };
    if (gain >= kGain[0])
        return 0;
    for (size_t i = 1; i < sizeof(kGain) / sizeof(kGain[0]); ++i)
        if (gain >= kGain[i])
            return kDb[i] + (kDb[i - 1] - kDb[i]) * (gain - kGain[i]) / (kGain[i - 1] - kGain[i]);
    return AUDIO_VOLUME_MIN;
}

uint32_t ISqrt(uint64_t v)
{
    uint64_t r = 0, bit = uint64_t(1) << 62;
    while (bit > v)
        bit >>= 2;
    while (bit)
    {
        if (v >= r + bit)
        {
            v -= r + bit;
            r = (r >> 1) + bit;
        }
        else
            r >>= 1;
        bit >>= 2;
    }
    return uint32_t(r);
}

} // namespace

Sounds::Sounds()
    : rate_(22050), random_(12345), order_(0), volume_(0), peak_(0), listenerX_(0), listenerY_(0), fired_(0),
      impacts_(0), deaths_(0), limited_(0), far_(0), ready_(false)
{
    memset(channels_, 0, sizeof(channels_));
    memset(info_, 0, sizeof(info_));
    Mixer_Init(&mixer_, rate_);
}

void Sounds::SetOutputRate(uint32_t rate)
{
    rate_ = rate;
    Mixer_Init(&mixer_, rate_);
    memset(channels_, 0, sizeof(channels_));
    memset(info_, 0, sizeof(info_));
}

uint32_t Sounds::NextRandom()
{
    random_ = random_ * 1103515245u + 12345u; // cosmetic only
    return random_ >> 16;
}

int Sounds::FindSample(const std::string& name) const
{
    for (size_t i = 0; i < samples_.size(); ++i)
        if (samples_[i].name == name)
            return int(i);
    return -1;
}

// The sample of a "snd.<file>" entry, loaded once; -1 if the pack lacks it or it is malformed.
int Sounds::LoadSample(const PackFile& pack, const std::string& file)
{
    int s = FindSample(file);
    if (s >= 0)
        return s;
    const int idx = pack.FindEntry(("snd." + file).c_str());
    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_SND1 || pack.EntrySize(idx) < 6)
        return -1;
    Sample smp;
    smp.name = file;
    std::vector<uint8_t> raw(pack.EntrySize(idx));
    if (!pack.ReadEntryConst(idx, &raw[0], raw.size()))
        return -1;
    smp.rate = PackFile::ReadU32(&raw[0]);
    const int channels = raw[4], bits = raw[5];
    if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16) || smp.rate == 0)
        return -1;
    smp.pcm.assign(raw.begin() + 6, raw.end());
    smp.mix.bits = bits;
    smp.mix.channels = channels;
    smp.mix.frames = uint32_t(smp.pcm.size() / size_t(channels * bits / 8));
    samples_.push_back(smp);
    return int(samples_.size()) - 1;
}

void Sounds::SetSkirmish(const std::vector<std::string>& factions, const std::string& localFaction)
{
    skFactions_ = factions;
    skLocal_ = localFaction;
    ownerKeys_.clear();
}

const std::string& Sounds::OwnerKey(const std::string& owner) const
{
    for (size_t i = 0; i < ownerKeys_.size(); ++i)
        if (ownerKeys_[i].first == owner)
            return ownerKeys_[i].second;
    return owner;
}

bool Sounds::Load(const PackFile& pack)
{
    ready_ = false;
    for (int c = 0; c < kChannels; ++c)
        if (channels_[c].playing)
            Mixer_Stop(&mixer_, &channels_[c]);
    memset(info_, 0, sizeof(info_));
    samples_.clear();
    voices_.clear();
    weaponSets_.clear();
    deathSounds_.clear();
    fired_ = impacts_ = deaths_ = limited_ = far_ = 0;
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        const uint32_t type = pack.EntryType(int(e));
        if (type != PACK_TYPE_VOI1 && type != PACK_TYPE_WSN1 && type != PACK_TYPE_DSN1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.empty() || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            return false;
        std::string name = pack.EntryName(int(e));
        size_t p = 0;
        if (type == PACK_TYPE_VOI1 && !skFactions_.empty())
        {
            // skirmish: "speech.<n>#<faction>" only of the local faction; "voice.<type>.<faction>" only of the factions in the game
            const size_t hash = name.find('#');
            if (hash != std::string::npos)
            {
                if (name.compare(hash + 1, std::string::npos, skLocal_) != 0)
                    continue;
                name.erase(hash);
            }
            else if (name.compare(0, 6, "voice.") == 0)
            {
                const size_t dot = name.rfind('.');
                const std::string owner = name.substr(dot + 1);
                if ((owner == "atreides" || owner == "harkonnen" || owner == "ordos") &&
                    std::find(skFactions_.begin(), skFactions_.end(), owner) == skFactions_.end())
                    continue;
            }
        }
        if (type == PACK_TYPE_WSN1)
        {
            // "wsnd.<weapon>": u8 n, n * str Report; u8 w, per: u8 chance, u8 n, n * str file
            WeaponSet ws;
            if (name.size() <= 5)
                return false; // -fno-exceptions: substr would abort
            ws.weapon = name.substr(5);
            for (int pass = 0; pass < 2; ++pass)
            {
                const int sets = pass == 0 ? 1 : (p < b.size() ? b[p++] : 0);
                for (int k = 0; k < sets; ++k)
                {
                    ImpactSet is;
                    is.chance = 100;
                    if (pass == 1)
                    {
                        if (p >= b.size())
                            return false;
                        is.chance = b[p++];
                    }
                    const int clips = p < b.size() ? b[p++] : 0;
                    for (int c = 0; c < clips; ++c)
                    {
                        if (p >= b.size() || p + 1 + b[p] > b.size())
                            return false;
                        const int s = LoadSample(pack, std::string(reinterpret_cast<const char*>(&b[p + 1]), b[p]));
                        p += 1 + b[p];
                        if (s < 0)
                            return false;
                        is.clips.push_back(s);
                    }
                    if (pass == 0)
                        ws.report = is.clips;
                    else
                        ws.impacts.push_back(is);
                }
            }
            if (p != b.size())
                return false;
            weaponSets_.push_back(ws);
            continue;
        }
        if (type == PACK_TYPE_DSN1)
        {
            // "dsnd.<type>": str voice, u8 volume percent, u8 n, n * str death type
            DeathSound ds;
            if (name.size() <= 5)
                return false;
            ds.type = name.substr(5);
            if (b.size() < 3 || 1u + b[0] + 2u > b.size())
                return false;
            ds.voice.assign(reinterpret_cast<const char*>(&b[1]), b[0]);
            p = 1u + b[0];
            ds.volume = b[p++];
            const int n = b[p++];
            for (int k = 0; k < n; ++k)
            {
                if (p >= b.size() || p + 1 + b[p] > b.size())
                    return false;
                ds.deathTypes.push_back(std::string(reinterpret_cast<const char*>(&b[p + 1]), b[p]));
                p += 1 + b[p];
            }
            if (p != b.size())
                return false;
            deathSounds_.push_back(ds);
            continue;
        }
        // "voice.<type>.<owner>" -> "<type>.<owner>"; "speech.<notification>" -> "speech"
        if (name.size() <= 6)
            return false;
        const std::string key = name.compare(0, 7, "speech.") == 0 ? std::string("speech") : name.substr(6);
        const int definitions = b[p++];
        for (int d = 0; d < definitions; ++d)
        {
            Voice v;
            v.key = key;
            if (p >= b.size() || p + 1 + b[p] > b.size())
                return false;
            v.definition.assign(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
            p += 1 + b[p];
            const int clips = p < b.size() ? b[p++] : 0;
            for (int c = 0; c < clips; ++c)
            {
                if (p >= b.size() || p + 1 + b[p] > b.size())
                    return false;
                const int s = LoadSample(pack, std::string(reinterpret_cast<const char*>(&b[p + 1]), b[p]));
                p += 1 + b[p];
                if (s < 0)
                    return false;
                v.clips.push_back(s);
            }
            voices_.push_back(v);
        }
        if (p != b.size())
            return false;
    }
    // The byte pointers only now: the vector above no longer moves.
    for (size_t i = 0; i < samples_.size(); ++i)
        samples_[i].mix.bytes = samples_[i].pcm.empty() ? NULL : &samples_[i].pcm[0];
    ready_ = true;
    size_t pcm = 0;
    for (size_t i = 0; i < samples_.size(); ++i)
        pcm += samples_[i].pcm.size();
    LogLine("sound: %u samples (%u KB PCM), %u voices, %u weapon sets", (unsigned)samples_.size(), (unsigned)(pcm / 1024),
            (unsigned)voices_.size(), (unsigned)weaponSets_.size());
    return true;
}

// A free channel; else the oldest world sound (the voices and speech matter more); else the oldest. Never blocks.
int Sounds::Play(int sample, int32_t volume, int32_t pan, bool world)
{
    int c = -1;
    for (int i = 0; i < kChannels && c < 0; ++i)
        if (!channels_[i].playing)
            c = i;
    if (c < 0)
    {
        for (int i = 0; i < kChannels; ++i)
            if (info_[i].world && (c < 0 || int32_t(info_[i].order - info_[c].order) < 0))
                c = i;
        if (c < 0)
            for (int i = 0; i < kChannels; ++i)
                if (c < 0 || int32_t(info_[i].order - info_[c].order) < 0)
                    c = i;
        Mixer_Stop(&mixer_, &channels_[c]);
    }
    info_[c].order = ++order_;
    info_[c].sample = sample;
    info_[c].world = world;
    MixVoice_Init(&channels_[c], &samples_[size_t(sample)].mix, samples_[size_t(sample)].rate);
    Mixer_SetVolumePan(&mixer_, &channels_[c], volume, pan);
    Mixer_Play(&mixer_, &channels_[c], false);
    return c;
}

void Sounds::PlayVoice(const std::string& type, const std::string& owner, const char* definition)
{
    if (!ready_)
        return;
    const std::string key = type + "." + OwnerKey(owner);
    for (size_t i = 0; i < voices_.size(); ++i)
        if (voices_[i].key == key && voices_[i].definition == definition && !voices_[i].clips.empty())
        {
            const int clip = voices_[i].clips[NextRandom() % voices_[i].clips.size()];
            // The peak is what the output got since the last voice: proof the mixer reached it.
            LogLine("sound: %s %s -> %s (output peak since last voice %d)", key.c_str(), definition,
                    samples_[size_t(clip)].name.c_str(), int(peak_));
            peak_ = 0;
            Play(clip, volume_, 0, false);
            return;
        }
}

void Sounds::PlaySpeech(const char* notification)
{
    if (!ready_)
        return;
    for (size_t i = 0; i < voices_.size(); ++i)
        if (voices_[i].key == "speech" && voices_[i].definition == notification && !voices_[i].clips.empty())
        {
            LogLine("sound: speech %s -> %s", notification, samples_[size_t(voices_[i].clips[0])].name.c_str());
            Play(voices_[i].clips[0], volume_, 0, false);
            return;
        }
}

// OpenAlSoundEngine.Play2D (world sounds: not head-relative, volume attenuated) + OpenAL's positional gain.
void Sounds::PlayAt(int sample, int x, int y, int z, int volumePercent, uint32_t tick)
{
    // Instance limit and the attenuation by the number of active world sounds (PoolSize 256, here the channels'
    // share of it: the count is scaled to the pool so a busy mix is not quieter than OpenRA's).
    int instances = 0, active = 0;
    for (int c = 0; c < kChannels; ++c)
    {
        if (!channels_[c].playing || !info_[c].world)
            continue;
        ++active;
        if (info_[c].sample != sample || int32_t(tick - info_[c].tick) >= kGroupTicks)
            continue;
        const int64_t dx = info_[c].x - x, dy = info_[c].y - y, dz = info_[c].z - z;
        if (dx * dx + dy * dy + dz * dz >= int64_t(kGroupDistance) * kGroupDistance)
            continue;
        if (++instances == kMaxInstances)
        {
            ++limited_;
            return;
        }
    }
    const int64_t dx = x - listenerX_, dy = y - listenerY_, dz = z - kListenerZ;
    const int32_t d = int32_t(ISqrt(uint64_t(dx * dx + dy * dy + dz * dz)));
    int32_t gain = d <= kRefDistance ? 1024 : int32_t(int64_t(kRefDistance) * 1024 / (d > kMaxDistance ? kMaxDistance : d));
    // atten = 0.66 * (PoolSize - active / 2) / PoolSize, PoolSize 256 (Q10: 676 = 0.66); the count is of this
    // mixer's world sounds (at most 16), so OpenRA's firefight dip (~0.6) is not reproduced: about 0.66.
    gain = gain * (676 * (512 - active) / 512) / 1024;
    gain = gain * volumePercent / 100;
    if (gain < kAudibleGain)
    {
        ++far_;
        return;
    }
    // Pan: the listener's right is +X (orientation at (0,0,1), up (0,-1,0)); a source dx/d to the right of it
    // leans right: up to -30 dB on the far channel (OpenAL's stereo panning, simplified).
    const int32_t pan = d > 0 ? int32_t(dx * 3000 / d) : 0;
    int32_t volume = volume_ + GainToDb(gain);
    volume = volume < AUDIO_VOLUME_MIN ? AUDIO_VOLUME_MIN : volume;
    const int c = Play(sample, volume, pan, true);
    info_[c].tick = tick;
    info_[c].x = x;
    info_[c].y = y;
    info_[c].z = z;
}

int Sounds::FindWeaponSet(const char* weapon) const
{
    for (size_t i = 0; i < weaponSets_.size(); ++i)
        if (weaponSets_[i].weapon == weapon)
            return int(i);
    return -1;
}

void Sounds::PlayFire(int set, int x, int y, int z, uint32_t tick)
{
    if (!ready_ || set < 0 || weaponSets_[size_t(set)].report.empty())
        return;
    const std::vector<int>& clips = weaponSets_[size_t(set)].report;
    ++fired_;
    PlayAt(clips[NextRandom() % clips.size()], x, y, z, 100, tick);
}

void Sounds::PlayImpact(int set, int x, int y, int z, uint32_t tick, uint32_t skipMask)
{
    if (!ready_ || set < 0)
        return;
    const std::vector<ImpactSet>& impacts = weaponSets_[size_t(set)].impacts;
    for (size_t i = 0; i < impacts.size(); ++i)
    {
        if (i < 32 && ((skipMask >> i) & 1) != 0)
            continue; // CreateEffectWarhead.DoImpact returned before the sound (invalid actor / terrain): no draw either
        // ImpactSounds.RandomOrDefault(LocalRandom), then LocalRandom.Next(0, 100) < ImpactSoundChance
        const int clip = impacts[i].clips[NextRandom() % impacts[i].clips.size()];
        if (int(NextRandom() % 100) >= impacts[i].chance)
            continue;
        ++impacts_;
        PlayAt(clip, x, y, z, 100, tick);
    }
}

void Sounds::PlayDeath(const std::string& type, const std::string& owner, const char* const* damageTypes,
                       int damageTypeCount, int x, int y, int z, uint32_t tick)
{
    if (!ready_)
        return;
    for (size_t i = 0; i < deathSounds_.size(); ++i)
    {
        const DeathSound& ds = deathSounds_[i];
        if (ds.type != type)
            continue;
        bool overlaps = ds.deathTypes.empty();
        for (size_t k = 0; k < ds.deathTypes.size() && !overlaps; ++k)
            for (int d = 0; d < damageTypeCount; ++d)
                overlaps = overlaps || ds.deathTypes[k] == damageTypes[d];
        if (!overlaps)
            return;
        const std::string key = type + "." + OwnerKey(owner);
        for (size_t v = 0; v < voices_.size(); ++v)
            if (voices_[v].key == key && voices_[v].definition == ds.voice && !voices_[v].clips.empty())
            {
                ++deaths_;
                PlayAt(voices_[v].clips[NextRandom() % voices_[v].clips.size()], x, y, z, ds.volume, tick);
                return;
            }
        return;
    }
}

void Sounds::LogWorldStats() const
{
    LogLine("sound: world sounds fired %u impact %u death %u (not started: instance limit %u, too far %u)",
            (unsigned)fired_, (unsigned)impacts_, (unsigned)deaths_, (unsigned)limited_, (unsigned)far_);
}

void Sounds::Render(int16_t* stereo, uint32_t frames)
{
    if (!g_sounds)
    {
        memset(stereo, 0, frames * 4);
        return;
    }
    while (frames > 0)
    {
        const uint32_t n = frames < uint32_t(MIXER_MAX_BLOCK_FRAMES) ? frames : uint32_t(MIXER_MAX_BLOCK_FRAMES);
        Mixer_Render(&g_sounds->mixer_, stereo, n);
        for (uint32_t i = 0; i < 2 * n; ++i)
        {
            const int32_t v = stereo[i] < 0 ? -int32_t(stereo[i]) : stereo[i];
            if (v > g_sounds->peak_)
                g_sounds->peak_ = v;
        }
        stereo += 2 * n;
        frames -= n;
    }
}

} // namespace openra_port
