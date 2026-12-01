// audio/sounds.cpp -- see sounds.h.
#include "sounds.h"

#include <string.h>

#include "../engine/log.h"

namespace openra_port {

Sounds* g_sounds = NULL;

Sounds::Sounds() : rate_(22050), random_(12345), volume_(0), peak_(0), ready_(false)
{
    memset(channels_, 0, sizeof(channels_));
    Mixer_Init(&mixer_, rate_);
}

void Sounds::SetOutputRate(uint32_t rate)
{
    rate_ = rate;
    Mixer_Init(&mixer_, rate_);
    memset(channels_, 0, sizeof(channels_));
}

int Sounds::FindSample(const std::string& name) const
{
    for (size_t i = 0; i < samples_.size(); ++i)
        if (samples_[i].name == name)
            return int(i);
    return -1;
}

bool Sounds::Load(const PackFile& pack)
{
    ready_ = false;
    for (int c = 0; c < kChannels; ++c)
        if (channels_[c].playing)
            Mixer_Stop(&mixer_, &channels_[c]);
    samples_.clear();
    voices_.clear();
    for (uint32_t e = 0; e < pack.EntryCount(); ++e)
    {
        if (pack.EntryType(int(e)) != PACK_TYPE_VOI1)
            continue;
        std::vector<uint8_t> b(pack.EntrySize(int(e)));
        if (b.empty() || !pack.ReadEntryConst(int(e), &b[0], b.size()))
            return false;
        // "voice.<type>.<owner>" -> "<type>.<owner>"; "speech.<notification>" -> "speech"
        const std::string name = pack.EntryName(int(e));
        const std::string key = name.compare(0, 7, "speech.") == 0 ? std::string("speech") : name.substr(6);
        size_t p = 0;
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
                const std::string file(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
                p += 1 + b[p];
                int s = FindSample(file);
                if (s < 0)
                {
                    const int idx = pack.FindEntry(("snd." + file).c_str());
                    if (idx < 0 || pack.EntryType(idx) != PACK_TYPE_SND1 || pack.EntrySize(idx) < 6)
                        return false;
                    Sample smp;
                    smp.name = file;
                    std::vector<uint8_t> raw(pack.EntrySize(idx));
                    if (!pack.ReadEntryConst(idx, &raw[0], raw.size()))
                        return false;
                    smp.rate = PackFile::ReadU32(&raw[0]);
                    const int channels = raw[4], bits = raw[5];
                    if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16) || smp.rate == 0)
                        return false;
                    smp.pcm.assign(raw.begin() + 6, raw.end());
                    smp.mix.bits = bits;
                    smp.mix.channels = channels;
                    smp.mix.frames = uint32_t(smp.pcm.size() / size_t(channels * bits / 8));
                    samples_.push_back(smp);
                    s = int(samples_.size()) - 1;
                }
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
    return true;
}

void Sounds::Play(int sample)
{
    // A free channel, else the first one.
    int c = 0;
    while (c < kChannels && channels_[c].playing)
        ++c;
    if (c == kChannels)
    {
        c = 0;
        Mixer_Stop(&mixer_, &channels_[c]);
    }
    MixVoice_Init(&channels_[c], &samples_[size_t(sample)].mix, samples_[size_t(sample)].rate);
    Mixer_SetVolumePan(&mixer_, &channels_[c], volume_, 0);
    Mixer_Play(&mixer_, &channels_[c], false);
}

void Sounds::PlayVoice(const std::string& type, const std::string& owner, const char* definition)
{
    if (!ready_)
        return;
    const std::string key = type + "." + owner;
    for (size_t i = 0; i < voices_.size(); ++i)
        if (voices_[i].key == key && voices_[i].definition == definition && !voices_[i].clips.empty())
        {
            random_ = random_ * 1103515245u + 12345u; // cosmetic only
            const int clip = voices_[i].clips[(random_ >> 16) % voices_[i].clips.size()];
            // The peak is what the output got since the last voice: proof the mixer reached it.
            LogLine("sound: %s %s -> %s (output peak since last voice %d)", key.c_str(), definition,
                    samples_[size_t(clip)].name.c_str(), int(peak_));
            peak_ = 0;
            Play(clip);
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
            Play(voices_[i].clips[0]);
            return;
        }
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
