// tests/audio/music_test.cpp -- the MUS1 / MPL1 formats and the engine's ADPCM stream decoder (audio/music.cpp).
//
//   music_test FIXTUREDIR SCRATCHDIR
//
// FIXTUREDIR/music.pack was built by PackBuilder (`d2kmusicfixture`) from synthetic AUD files, and
// FIXTUREDIR/expected.bin holds the PCM that OpenRA's own AUD loader decodes from them (written by the C# side;
// never regenerate it from this code). The decoder runs through Music's real path (pack directory, 4 KB blocks,
// ring, Refill) and every sample must match: the chunk-join (3 chunks, 301 bytes in the last: a block boundary
// inside a chunk), the odd final sample (fixa drops the last byte's high nibble), clamps of the step index and
// the sample, a PCM stereo track. Then packs written here with broken playlists / tracks must be rejected or
// skipped, never crash or hang.
#include "audio/music.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "engine/log.h"
#include "engine/pack.h"

using namespace openra_port;

namespace {

int failures;

void Check(bool ok, const char* what)
{
    if (!ok)
    {
        printf("FAIL: %s\n", what);
        ++failures;
    }
}

bool ReadAll(const std::string& path, std::vector<uint8_t>* out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return false;
    uint8_t buf[4096];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        out->insert(out->end(), buf, buf + n);
    fclose(f);
    return true;
}

struct Expected
{
    std::string id;
    int channels;
    uint32_t frames;
    std::vector<int16_t> pcm;
};

bool LoadExpected(const std::string& path, std::vector<Expected>* out)
{
    std::vector<uint8_t> b;
    if (!ReadAll(path, &b) || b.size() < 8 || memcmp(&b[0], "MEXP", 4) != 0)
        return false;
    size_t p = 8;
    const uint32_t n = PackFile::ReadU32(&b[4]);
    for (uint32_t i = 0; i < n; ++i)
    {
        Expected e;
        e.id.assign(reinterpret_cast<const char*>(&b[p + 1]), b[p]);
        p += 1 + b[p];
        e.channels = b[p++];
        e.frames = PackFile::ReadU32(&b[p]);
        p += 4;
        for (uint32_t k = 0; k < e.frames * uint32_t(e.channels); ++k, p += 2)
            e.pcm.push_back(int16_t(uint16_t(b[p] | (b[p + 1] << 8))));
        out->push_back(e);
    }
    return p == b.size();
}

Mixer g_mixer;

// Plays the track `start` selected and takes the samples the mixer would: what the decoder queues, drained as it goes.
// Returns when `want` samples were taken (or nothing more came for a while).
std::vector<int16_t> Drain(Music& mu, uint32_t wantSamples, int channels)
{
    std::vector<int16_t> out;
    MixStream* s = mu.StreamForTest();
    for (int guard = 0; guard < 100000 && out.size() < wantSamples; ++guard)
    {
        mu.Update();
        while (int32_t(s->written - s->consumed) > 0)
        {
            const int16_t* p = s->ring + size_t(s->consumed & s->mask) * size_t(channels);
            for (int c = 0; c < channels; ++c)
                out.push_back(p[c]);
            ++s->consumed;
        }
    }
    return out;
}

void CheckTrack(const std::vector<Expected>& all, Music& mu, const char* id, const char* what)
{
    const Expected* e = NULL;
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id)
            e = &all[i];
    if (!e)
    {
        Check(false, "expected track present");
        return;
    }
    std::vector<int16_t> got = Drain(mu, uint32_t(e->pcm.size()), e->channels);
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: %u samples, expected %u", what, (unsigned)got.size(), (unsigned)e->pcm.size());
    Check(got.size() == e->pcm.size(), msg);
    size_t bad = 0, first = 0;
    for (size_t i = 0; i < got.size() && i < e->pcm.size(); ++i)
        if (got[i] != e->pcm[i] && bad++ == 0)
            first = i;
    snprintf(msg, sizeof(msg), "%s: %u samples differ (first at %u: %d vs %d)", what, (unsigned)bad, (unsigned)first,
             bad ? got[first] : 0, bad ? e->pcm[first] : 0);
    Check(bad == 0, msg);
    Check(mu.DecodedForTest() == mu.FramesForTest(), "all frames of the track decoded");
}

// ---- packs written here (big-endian OPAK) ----
struct Ent
{
    std::string name;
    uint32_t type;
    std::vector<uint8_t> data;
};

void Be32(std::vector<uint8_t>& v, uint32_t x)
{
    v.push_back(uint8_t(x >> 24));
    v.push_back(uint8_t(x >> 16));
    v.push_back(uint8_t(x >> 8));
    v.push_back(uint8_t(x));
}

bool WritePack(const std::string& path, const std::vector<Ent>& es)
{
    std::vector<uint8_t> v;
    v.push_back('O'); v.push_back('P'); v.push_back('A'); v.push_back('K');
    Be32(v, 1);
    Be32(v, uint32_t(es.size()));
    uint64_t cursor = 12;
    for (size_t i = 0; i < es.size(); ++i)
        cursor += 4 + es[i].name.size() + 4 + 16;
    for (size_t i = 0; i < es.size(); ++i)
    {
        Be32(v, uint32_t(es[i].name.size()));
        v.insert(v.end(), es[i].name.begin(), es[i].name.end());
        Be32(v, es[i].type);
        Be32(v, uint32_t(cursor >> 32));
        Be32(v, uint32_t(cursor));
        Be32(v, 0);
        Be32(v, uint32_t(es[i].data.size()));
        cursor += es[i].data.size();
    }
    for (size_t i = 0; i < es.size(); ++i)
        v.insert(v.end(), es[i].data.begin(), es[i].data.end());
    FILE* f = fopen(path.c_str(), "wb");
    if (!f)
        return false;
    const bool ok = fwrite(&v[0], 1, v.size(), f) == v.size();
    return fclose(f) == 0 && ok;
}

void Str(std::vector<uint8_t>& v, const char* s)
{
    v.push_back(uint8_t(strlen(s)));
    v.insert(v.end(), s, s + strlen(s));
}

// MUS1 header + payload
std::vector<uint8_t> Mus(uint32_t rate, int channels, int bits, int codec, uint32_t frames, size_t payload)
{
    std::vector<uint8_t> v;
    Be32(v, rate);
    v.push_back(uint8_t(channels));
    v.push_back(uint8_t(bits));
    v.push_back(uint8_t(codec));
    v.push_back(0);
    Be32(v, frames);
    for (size_t i = 0; i < payload; ++i)
        v.push_back(uint8_t(i * 7 + 3));
    return v;
}

std::vector<uint8_t> Playlist(int count, const char* const* ids)
{
    std::vector<uint8_t> v;
    v.push_back(uint8_t(count));
    for (int i = 0; i < count; ++i)
    {
        Str(v, ids[i]);
        Str(v, "Title");
        v.push_back(0);
    }
    return v;
}

void Rejections(const std::string& dir)
{
    const std::string path = dir + "/bad.pack";
    const char* const one[] = { "a" };
    const char* const two[] = { "a", "b" };

    { // a playlist of the wrong type
        std::vector<Ent> es(1);
        es[0].name = "playlist"; es[0].type = PACK_TYPE_MUS1; es[0].data = Playlist(1, one);
        WritePack(path, es);
        Music mu;
        Check(!mu.LoadPack(path.c_str()), "playlist of the wrong entry type is rejected");
    }
    { // no playlist at all
        std::vector<Ent> es(1);
        es[0].name = "mus.a"; es[0].type = PACK_TYPE_MUS1; es[0].data = Mus(22050, 1, 16, 1, 10, 5);
        WritePack(path, es);
        Music mu;
        Check(!mu.LoadPack(path.c_str()), "a pack without playlist is rejected");
    }
    { // listed, but no entry
        std::vector<Ent> es(1);
        es[0].name = "playlist"; es[0].type = PACK_TYPE_MPL1; es[0].data = Playlist(1, one);
        WritePack(path, es);
        Music mu;
        Check(!mu.LoadPack(path.c_str()) && !mu.Available(), "a listed track without entry is skipped (nothing left: no music)");
    }
    { // an entry that holds only the header
        std::vector<Ent> es(2);
        es[0].name = "playlist"; es[0].type = PACK_TYPE_MPL1; es[0].data = Playlist(1, one);
        es[1].name = "mus.a"; es[1].type = PACK_TYPE_MUS1; es[1].data = Mus(22050, 1, 16, 1, 10, 0);
        WritePack(path, es);
        Music mu;
        Check(!mu.LoadPack(path.c_str()), "a track entry of header size only is skipped");
    }
    { // truncated playlist: 2 tracks announced, the second one's title cut off
        std::vector<Ent> es(3);
        es[0].name = "playlist"; es[0].type = PACK_TYPE_MPL1; es[0].data = Playlist(2, two);
        es[0].data.resize(es[0].data.size() - 4); // inside the second title
        es[1].name = "mus.a"; es[1].type = PACK_TYPE_MUS1; es[1].data = Mus(22050, 1, 16, 1, 10, 5);
        es[2].name = "mus.b"; es[2].type = PACK_TYPE_MUS1; es[2].data = Mus(22050, 1, 16, 1, 10, 5);
        WritePack(path, es);
        Music mu;
        Check(mu.LoadPack(path.c_str()) && mu.ListCountForTest() == 1, "a truncated playlist keeps only the complete tracks");
    }
    { // a count that promises more than the bytes hold (no string at all)
        std::vector<Ent> es(2);
        es[0].name = "playlist"; es[0].type = PACK_TYPE_MPL1; es[0].data.push_back(200);
        es[1].name = "mus.a"; es[1].type = PACK_TYPE_MUS1; es[1].data = Mus(22050, 1, 16, 1, 10, 5);
        WritePack(path, es);
        Music mu;
        Check(!mu.LoadPack(path.c_str()), "a playlist count beyond its bytes: no track, no crash");
    }
    { // header values the engine does not play; the pack still loads, the track does not start
        const struct { uint32_t rate; int ch, bits, codec; uint32_t frames; const char* what; } bad[] = {
            { 0, 1, 16, 1, 10, "rate 0" }, { 22050, 3, 16, 1, 10, "3 channels" }, { 22050, 1, 16, 2, 10, "codec 2" },
            { 22050, 2, 16, 1, 10, "stereo ADPCM" }, { 22050, 1, 12, 0, 10, "12 bit PCM" }, { 22050, 1, 16, 1, 0, "0 frames" },
            { 90000, 1, 16, 1, 10, "rate 90000" },
        };
        for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        {
            std::vector<Ent> es(2);
            es[0].name = "playlist"; es[0].type = PACK_TYPE_MPL1; es[0].data = Playlist(1, one);
            es[1].name = "mus.a"; es[1].type = PACK_TYPE_MUS1; es[1].data = Mus(bad[i].rate, bad[i].ch, bad[i].bits, bad[i].codec, bad[i].frames, 16);
            WritePack(path, es);
            Music mu;
            mu.Attach(&g_mixer);
            char msg[96];
            snprintf(msg, sizeof(msg), "header with %s is not played", bad[i].what);
            Check(mu.LoadPack(path.c_str()), "pack with a bad track header loads");
            mu.Attach(&g_mixer);
            mu.PlayListed(0);
            Check(!mu.Playing(), msg);
        }
    }
    { // frames claim far more than the data holds: the track ends where the data does
        std::vector<Ent> es(2);
        es[0].name = "playlist"; es[0].type = PACK_TYPE_MPL1; es[0].data = Playlist(1, one);
        es[1].name = "mus.a"; es[1].type = PACK_TYPE_MUS1; es[1].data = Mus(22050, 1, 16, 1, 1000000, 10);
        WritePack(path, es);
        Music mu;
        mu.LoadPack(path.c_str());
        mu.Attach(&g_mixer);
        mu.SetVolume(100);
        mu.PlayListed(0);
        std::vector<int16_t> got = Drain(mu, 20, 1);
        Check(got.size() == 20 && mu.DecodedForTest() == 20, "a track shorter than its frame count ends after its 20 samples");
    }
    { // LoadPack twice
        std::vector<Ent> es(2);
        es[0].name = "playlist"; es[0].type = PACK_TYPE_MPL1; es[0].data = Playlist(1, one);
        es[1].name = "mus.a"; es[1].type = PACK_TYPE_MUS1; es[1].data = Mus(22050, 1, 16, 1, 10, 5);
        WritePack(path, es);
        Music mu;
        Check(mu.LoadPack(path.c_str()) && mu.LoadPack(path.c_str()) && mu.ListCountForTest() == 1, "LoadPack twice replaces the playlist");
    }
    { // not a pack / not there
        Music mu;
        Check(!mu.LoadPack((dir + "/nothing.pack").c_str()), "a missing file is no music");
        FILE* f = fopen(path.c_str(), "wb");
        fputs("not a pack at all", f);
        fclose(f);
        Check(!mu.LoadPack(path.c_str()), "a file with a bad magic is no music");
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        printf("usage: music_test FIXTUREDIR SCRATCHDIR\n");
        return 2;
    }
    const std::string fix = argv[1], scratch = argv[2];
    Mixer_Init(&g_mixer, 22050);

    std::vector<Expected> expected;
    Check(LoadExpected(fix + "/expected.bin", &expected) && expected.size() == 3, "expected.bin reads");

    Music mu;
    Check(mu.LoadPack((fix + "/music.pack").c_str()), "fixture pack loads");
    Check(mu.ListCountForTest() == 2, "the playlist holds the two visible tracks (options is hidden)");
    mu.Attach(&g_mixer);
    mu.SetVolume(100); // unity: the ring holds the decoded samples as they are
    mu.PlayListed(0);
    Check(mu.Playing(), "fixa starts");
    CheckTrack(expected, mu, "fixa", "fixa (3 chunks, odd final sample)");
    mu.PlayListed(1);
    CheckTrack(expected, mu, "fixc", "fixc (PCM stereo)");
    mu.EnterMenu(); // the hidden background track "options"
    CheckTrack(expected, mu, "options", "options (2 chunks)");

    // The same through a small volume: the samples are the unity ones scaled (v * g >> 15).
    mu.SetVolume(50);
    mu.PlayListed(0);
    {
        const Expected* e = &expected[0];
        std::vector<int16_t> got = Drain(mu, uint32_t(e->pcm.size()), 1);
        size_t bad = 0;
        for (size_t i = 0; i < got.size() && i < e->pcm.size(); ++i)
            if (got[i] != int16_t((int32_t(e->pcm[i]) * 16384) >> 15))
                ++bad;
        Check(got.size() == e->pcm.size() && bad == 0, "volume 50 % scales every sample");
    }

    Rejections(scratch);
    if (failures == 0)
        printf("audio_music: ok\n");
    return failures ? 1 : 0;
}
