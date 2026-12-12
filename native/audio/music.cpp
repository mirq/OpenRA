// audio/music.cpp -- see music.h.
#include "music.h"

#include <string.h>

#include "../engine/log.h"
#include "../engine/pack.h"

namespace openra_port {

namespace {

enum
{
    kRingFrames = 16384,    // 0.74 s at 22050 Hz; a power of two (MixStream)
    kBlockBytes = 4096,     // one disk read: 8192 ADPCM samples = 0.37 s
    kHeaderBytes = 12,      // MUS1: u32 rate, u8 channels, u8 bits, u8 codec, u8 0, u32 frames
    kPrefillFrames = 8192,
    kBlockFrames = 8192,    // frames in one ADPCM block
    kMinFree = 64
};

// OpenRA.Mods.Common/FileFormats/ImaAdpcmReader.cs
const int kIndexAdjust[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
const int16_t kStepTable[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16,
    17, 19, 21, 23, 25, 28, 31, 34, 37,
    41, 45, 50, 55, 60, 66, 73, 80, 88,
    97, 107, 118, 130, 143, 157, 173, 190, 209,
    230, 253, 279, 307, 337, 371, 408, 449, 494,
    544, 598, 658, 724, 796, 876, 963, 1060, 1166,
    1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
    3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
    16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

// DecodeImaAdpcmSample: the 4 bit code b (bit 3 = sign), the step index and the running sample.
inline int Decode(unsigned b, int* index, int* current)
{
    const bool negative = (b & 8) != 0;
    b &= 7;
    const int step = kStepTable[*index];
    int delta = step * int(b) / 4 + step / 8;
    if (negative)
        delta = -delta;
    int c = *current + delta;
    c = c > 32767 ? 32767 : (c < -32768 ? -32768 : c);
    *current = c;
    int i = *index + kIndexAdjust[b];
    *index = i < 0 ? 0 : (i > 88 ? 88 : i);
    return c;
}

} // namespace

Music::Music()
    : file_(NULL), mixer_(NULL), outRate_(0), ring_(NULL), block_(NULL), blockLen_(0), blockPos_(0), channels_(1),
      bits_(16), codec_(1), rate_(22050), frames_(0), decoded_(0), readPos_(0), readEnd_(0), index_(0), sample_(0),
      streamOn_(false), playing_(false), inputDone_(true), ringGain_(0), current_(-1), currentIsBackground_(false),
      background_(-1), allowMuteBackground_(false), volume_(50), mute_(false), shuffle_(false), repeat_(false),
      muteBackground_(false), enabled_(true), random_(1), reads_(0), bytesRead_(0)
{
    memset(&stream_, 0, sizeof(stream_));
}

Music::~Music()
{
    if (streamOn_ && mixer_)
        Mixer_StopStream(mixer_, &stream_);
    if (file_)
        fclose(file_);
    delete[] ring_;
    delete[] block_;
}

bool Music::LoadPack(const char* packPath)
{
    StopStream();
    if (file_)
        fclose(file_);
    file_ = NULL;
    tracks_.clear();
    list_.clear();
    shuffled_.clear();
    current_ = background_ = -1;
    PackFile pack;
    char err[96];
    if (!pack.Load(packPath, err, sizeof(err), 128))
    {
        LogLine("music: no music pack (%s); no music", err);
        return false;
    }
    const int pl = pack.FindEntry("playlist");
    std::vector<uint8_t> b(pl >= 0 && pack.EntryType(pl) == PACK_TYPE_MPL1 ? pack.EntrySize(pl) : 0);
    if (b.empty() || !pack.ReadEntryConst(pl, &b[0], b.size()))
    {
        LogLine("music: %s has no playlist; no music", packPath);
        return false;
    }
    size_t p = 1;
    for (int i = 0; i < b[0]; ++i)
    {
        Track t;
        // str id, str title, u8 flags
        if (p >= b.size() || p + 1 + b[p] > b.size())
            break;
        t.id.assign(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
        p += 1 + b[p];
        if (p >= b.size() || p + 1 + b[p] + 1 > b.size())
            break;
        t.title.assign(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
        p += 1 + b[p];
        t.hidden = (b[p++] & 1) != 0;
        t.entry = pack.FindEntry(("mus." + t.id).c_str());
        if (t.entry < 0 || pack.EntryType(t.entry) != PACK_TYPE_MUS1 || pack.EntrySize(t.entry) <= kHeaderBytes)
            continue; // listed but not in the pack: not installed
        // fseek takes a long (32 bit on WarpOS): a track that reaches past 2 GB cannot be streamed.
        if (pack.EntryOffset(t.entry) + pack.EntrySize(t.entry) > 0x7fffffffu)
        {
            LogLine("music: %s lies beyond 2 GB in the pack; skipped", t.id.c_str());
            continue;
        }
        t.offset = uint32_t(pack.EntryOffset(t.entry));
        t.size = pack.EntrySize(t.entry);
        tracks_.push_back(t);
    }
    pack.CloseFile();
    if (tracks_.empty())
    {
        LogLine("music: %s lists no usable track; no music", packPath);
        return false;
    }
    for (size_t i = 0; i < tracks_.size(); ++i)
        if (!tracks_[i].hidden)
            list_.push_back(int(i));
    file_ = fopen(packPath, "rb");
    if (!file_ || setvbuf(file_, NULL, _IOFBF, kBlockBytes) != 0)
    {
        LogLine("music: cannot open %s for streaming; no music", packPath);
        tracks_.clear();
        return false;
    }
    Shuffle();
    LogLine("music: %u tracks (%u in the playlist) from %s", (unsigned)tracks_.size(), (unsigned)list_.size(), packPath);
    return true;
}

void Music::Attach(Mixer* mixer)
{
    if (!Available())
        return;
    mixer_ = mixer;
    outRate_ = mixer->rate;
    if (!ring_)
    {
        ring_ = new int16_t[size_t(kRingFrames) * 2];
        block_ = new uint8_t[kBlockBytes];
    }
}

int Music::Find(const char* id) const
{
    for (size_t i = 0; i < tracks_.size(); ++i)
        if (tracks_[i].id == id)
            return int(i);
    return -1;
}

uint32_t Music::NextRandom()
{
    random_ = random_ * 1103515245u + 12345u; // cosmetic only, as Sounds
    return random_ >> 16;
}

// playlist.Shuffle(Game.CosmeticRandom): Fisher-Yates.
void Music::Shuffle()
{
    shuffled_ = list_;
    for (size_t i = shuffled_.size(); i > 1; --i)
    {
        const size_t j = NextRandom() % i;
        const int t = shuffled_[i - 1];
        shuffled_[i - 1] = shuffled_[j];
        shuffled_[j] = t;
    }
}

// MusicPlaylist.GetSong: the song after (before) the current one in the playlist (or shuffled) order, wrapping;
// the first (last) when the current one is not in it (a background track).
int Music::NextTrack(bool reverse) const
{
    const std::vector<int>& songs = shuffle_ ? shuffled_ : list_;
    if (songs.empty())
        return -1;
    int at = -1;
    for (size_t i = 0; i < songs.size(); ++i)
        if (songs[i] == current_)
            at = int(i);
    const int n = int(songs.size());
    if (reverse)
        return at > 0 ? songs[size_t(at - 1)] : songs[size_t(n - 1)];
    return at >= 0 ? songs[size_t((at + 1) % n)] : songs[0];
}

int32_t Music::Gain() const
{
    return mute_ ? 0 : volume_ * 32768 / 100;
}

void Music::SetVolume(int percent)
{
    volume_ = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    ApplyGain();
}

void Music::SetMute(bool mute)
{
    mute_ = mute;
    ApplyGain();
}

void Music::SetMuteBackground(bool mute)
{
    muteBackground_ = mute;
    if (currentIsBackground_ && allowMuteBackground_)
    {
        if (mute)
            StopStream();
        else if (!streamOn_)
            Play();
    }
}

// The ring holds samples already scaled by the gain: a change rescales what is queued (up to 0.74 s), so the
// slider is heard at once. Nothing audible is queued at gain 0: the queue is dropped and refilled instead.
void Music::ApplyGain()
{
    if (!streamOn_)
        return;
    const int32_t g = Gain();
    if (g == ringGain_)
        return;
    if (ringGain_ == 0)
        stream_.written = stream_.consumed; // silent anyway: skip it
    else
    {
        const int32_t queued = int32_t(stream_.written - stream_.consumed);
        for (int32_t i = 0; i < queued; ++i)
            for (int c = 0; c < channels_; ++c)
            {
                int16_t* s = ring_ + size_t((stream_.consumed + uint32_t(i)) & stream_.mask) * size_t(channels_) + size_t(c);
                int32_t v = int32_t(*s) * g / ringGain_;
                *s = int16_t(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
            }
    }
    ringGain_ = g;
    Refill(kRingFrames, 2);
}

void Music::StopStream()
{
    if (streamOn_ && mixer_)
        Mixer_StopStream(mixer_, &stream_);
    streamOn_ = false;
    playing_ = false;
}

// Reads the next block of the track's payload (one stdio read = one dos Read). False at the end of it.
bool Music::ReadBlock()
{
    const uint32_t left = readEnd_ - readPos_;
    if (left == 0 || !file_)
        return false;
    const size_t want = left < uint32_t(kBlockBytes) ? left : size_t(kBlockBytes);
    const size_t got = fread(block_, 1, want, file_);
    ++reads_;
    bytesRead_ += uint32_t(got);
    if (got != want)
    {
        LogLine("music: short read (%u of %u bytes)", (unsigned)got, (unsigned)want);
        readEnd_ = readPos_ + uint32_t(got); // treat as the end of the track
    }
    blockLen_ = int(got);
    blockPos_ = 0;
    readPos_ += uint32_t(got);
    return got > 0;
}

// Decodes up to maxFrames into the ring behind `written`, reading at most maxReads blocks.
void Music::Refill(int maxFrames, int maxReads)
{
    if (!streamOn_)
        return;
    uint32_t room = MixStream_Free(&stream_);
    int done = 0;
    uint32_t total = 0;
    const int32_t g = ringGain_;
    while (!inputDone_ && done < maxFrames && room >= uint32_t(kMinFree))
    {
        if (blockPos_ >= blockLen_)
        {
            if (maxReads <= 0)
                break;
            --maxReads;
            if (!ReadBlock())
            {
                inputDone_ = true;
                break;
            }
        }
        int16_t* dst = ring_ + size_t((stream_.written + total) & stream_.mask) * size_t(channels_);
        const uint32_t wrapLeft = (stream_.mask + 1) - ((stream_.written + total) & stream_.mask);
        // Frames before the ring wraps, the room, the budget: one run, then the loop goes on.
        uint32_t n = room < wrapLeft ? room : wrapLeft;
        if (n > uint32_t(maxFrames - done))
            n = uint32_t(maxFrames - done);
        if (n > frames_ - decoded_)
            n = frames_ - decoded_;
        // An ADPCM byte makes two frames: runs are even, except the one that ends the track.
        if (codec_ == 1 && n != frames_ - decoded_)
            n &= ~uint32_t(1);
        if (n == 0)
            break;
        uint32_t made = 0;
        if (codec_ == 1)
        {
            while (made < n && blockPos_ < blockLen_)
            {
                const unsigned b = block_[blockPos_++];
                dst[made++] = int16_t(Decode(b & 15, &index_, &sample_) * g >> 15);
                if (made < n)
                    dst[made++] = int16_t(Decode(b >> 4, &index_, &sample_) * g >> 15);
            }
        }
        else
        {
            const int frameBytes = channels_ * bits_ / 8;
            while (made < n && blockPos_ + frameBytes <= blockLen_)
            {
                for (int c = 0; c < channels_; ++c)
                {
                    int v;
                    if (bits_ == 16)
                        v = int16_t(uint16_t(block_[blockPos_] | (uint16_t(block_[blockPos_ + 1]) << 8)));
                    else
                        v = (int(block_[blockPos_]) - 128) * 256;
                    blockPos_ += bits_ / 8;
                    dst[size_t(made) * size_t(channels_) + size_t(c)] = int16_t(v * g >> 15);
                }
                ++made;
            }
            if (made < n && blockPos_ < blockLen_)
                blockPos_ = blockLen_; // a trailing partial frame
        }
        decoded_ += made;
        total += made;
        done += int(made);
        room -= made;
        if (decoded_ >= frames_)
            inputDone_ = true;
    }
    if (total)
        MixStream_Commit(&stream_, total);
}

void Music::Start(int track)
{
    StopStream();
    if (track < 0 || !file_ || !mixer_ || !ring_)
        return;
    const Track& t = tracks_[size_t(track)];
    uint8_t h[kHeaderBytes];
    if (fseek(file_, long(t.offset), SEEK_SET) != 0 || fread(h, 1, sizeof(h), file_) != sizeof(h))
    {
        LogLine("music: cannot read the header of %s", t.id.c_str());
        return;
    }
    rate_ = PackFile::ReadU32(h);
    channels_ = h[4];
    bits_ = h[5];
    codec_ = h[6];
    frames_ = PackFile::ReadU32(h + 8);
    const bool ok = rate_ >= 4000 && rate_ <= 48000 && (channels_ == 1 || channels_ == 2) &&
                    (codec_ == 1 ? (channels_ == 1 && bits_ == 16) : (codec_ == 0 && (bits_ == 8 || bits_ == 16))) && frames_ > 0;
    if (!ok)
    {
        LogLine("music: %s has an unsupported format (%u Hz, %d ch, %d bit, codec %d)", t.id.c_str(), (unsigned)rate_,
                channels_, bits_, codec_);
        return;
    }
    readPos_ = 0;
    readEnd_ = t.size - kHeaderBytes;
    blockLen_ = blockPos_ = 0;
    decoded_ = 0;
    index_ = sample_ = 0;
    inputDone_ = false;
    MixStream_Init(&stream_, ring_, kRingFrames, channels_, rate_);
    ringGain_ = Gain();
    streamOn_ = true; // Refill needs it
    Refill(kPrefillFrames, 1);
    Mixer_PlayStream(mixer_, &stream_);
    playing_ = true;
    reads_ = 0;
    bytesRead_ = 0;
    LogLine("music: play %s \"%s\" %u s (%s, %u Hz), ring %u frames, volume %d%%%s%s", t.id.c_str(), t.title.c_str(),
            (unsigned)(frames_ / rate_), codec_ == 1 ? "IMA ADPCM" : "PCM", (unsigned)rate_, (unsigned)kRingFrames,
            volume_, mute_ ? " (muted)" : "", currentIsBackground_ ? " (background)" : "");
}

void Music::SetEnabled(bool enabled)
{
    if (enabled == enabled_)
        return;
    enabled_ = enabled;
    if (!enabled)
        StopStream();
    else
        Play();
}

void Music::Play()
{
    if (current_ < 0 || !enabled_)
        return;
    if (currentIsBackground_ && allowMuteBackground_ && muteBackground_)
    {
        StopStream();
        return;
    }
    Start(current_);
}

void Music::EnterMenu()
{
    if (!Available())
        return;
    StopStream();
    allowMuteBackground_ = true; // the shellmap: AllowMuteBackgroundMusic
    background_ = Find("options");
    current_ = background_;
    currentIsBackground_ = background_ >= 0;
    Play();
}

void Music::EnterMission(uint32_t seed)
{
    if (!Available())
        return;
    StopStream();
    allowMuteBackground_ = false;
    background_ = -1;
    currentIsBackground_ = false;
    random_ = seed * 2654435761u + 12345u;
    Shuffle();
    current_ = shuffled_.empty() ? -1 : shuffled_[0]; // "a random song"
    Play();
}

void Music::GameOver()
{
    if (!Available())
        return;
    const int score = Find("score");
    if (score < 0)
        return; // SongExists(VictoryMusic) fails: nothing changes
    StopStream();
    background_ = score;
    current_ = score;
    currentIsBackground_ = true;
    Play();
}

void Music::Stop()
{
    if (streamOn_)
        LogLine("music: stopped");
    StopStream();
}

void Music::PlayListed(int listIndex)
{
    if (listIndex < 0 || listIndex >= int(list_.size()))
        return;
    current_ = list_[size_t(listIndex)];
    currentIsBackground_ = false;
    Play();
}

void Music::PlayCurrent()
{
    if (current_ < 0)
        current_ = NextTrack(false);
    currentIsBackground_ = current_ >= 0 && tracks_[size_t(current_)].hidden;
    Play();
}

void Music::Next()
{
    const int n = NextTrack(false);
    if (n < 0)
        return;
    current_ = n;
    currentIsBackground_ = false;
    Play();
}

void Music::Prev()
{
    const int n = NextTrack(true);
    if (n < 0)
        return;
    current_ = n;
    currentIsBackground_ = false;
    Play();
}

// Sound.Tick: the song finished -> onMusicComplete = MusicPlaylist.PlayNextSong: a background song plays again,
// otherwise the next one (Repeat loops the same song inside the sound engine).
void Music::OnEnded()
{
    uint32_t underruns = stream_.underruns;
    if (stream_.starved && underruns > 0)
        --underruns; // the one that is the end itself
    LogLine("music: %s ended (%u disk reads, %u KB, %u underruns)", tracks_[size_t(current_)].id.c_str(), (unsigned)reads_,
            (unsigned)(bytesRead_ / 1024), (unsigned)underruns);
    StopStream();
    if (!repeat_ && !currentIsBackground_)
        current_ = NextTrack(false);
    Play();
}

void Music::Update()
{
    if (!streamOn_)
        return;
    // The budget is the ring's free space: a normal frame needs ~441 frames (0.02 ms), a frame after a stall (a slow
    // stretch, 10 fps) the 2205 it missed, at most a whole ring (~1 ms on the 604e). The disk reads stay bounded:
    // one block per call, two when the ring is more than half empty.
    const uint32_t free = MixStream_Free(&stream_);
    Refill(int(free), free > uint32_t(kBlockFrames) ? 2 : 1);
    if (inputDone_ && int32_t(stream_.written - stream_.consumed) <= 0)
        OnEnded();
}

const char* Music::CurrentTitle() const
{
    return current_ >= 0 ? tracks_[size_t(current_)].title.c_str() : "";
}

int Music::PlayedSeconds() const
{
    return streamOn_ && rate_ ? int(stream_.consumed / rate_) : 0;
}

int Music::CurrentSeconds() const
{
    return streamOn_ && rate_ ? int(frames_ / rate_) : 0;
}

} // namespace openra_port
