// Tests for the C++20 audio subsystem (src/audio/audio_decode.*, audio_player.*, act_audio.*).
//
// Coverage:
//   1. Magic-first container detection (OggS / RIFF / MP3 sync / ID3) + extension fallback
//   2. Decoding the extracted client samples (J:\Temp\opencode\dn_fixtures\audio_samples + refs):
//      container, rate, channels, PCM byte size / frame count compared with AudioPlayer
//   3. Real PAK assets from L:\DragonNest (Archer_Skill_Airwalk.wav MP3-in-WAV, Ambience_Seagulls.ogg,
//      Fireworks_Bomb_a.ogg) read through pak::PakFile, decoded and played
//   4. Malformed input handling (bad/truncated OGG, MP3, WAV, unknown data)
//   5. WAV parser variants (PCM 8/16/24/32, float 32, extensible, A-law, mu-law, JUNK/iXML chunks,
//      unknown sizes, error cases)
//   6. Offline deterministic mixer tests: default volume 10 %, master/event volume scaling,
//      clipping, mono/stereo, resampling 48k->44.1k, loops, overlap, fades, stop/flush, async
//      preload + pending voices, cache eviction (64 MiB), voice arbitration / signal-id dedup
//   7. ACT signal-11 extraction (synthetic fields + real OverLine & ThorHammer actions) and the
//      wall-clock scheduler: deterministic virtual clock (frames 1/2/4 -> 1/60, 2/60, 4/60 s),
//      real clock timing (OverLine), pause/seek/reverse/speed/loop-wrap/cancel re-arm rules,
//      action-change fade, _a/_b/_c variants, probability, nRandom==0, dedup by signalId
//   8. Auto output-mode smoke test (mixer thread + waveOut / headless null fallback)
//
// Build (from J:\dntool, clang++ MinGW):
//   clang++ -std=c++20 -O2 -I src -I lib/zlib-turbo -I build-release/lib/zlib-turbo test/audio_test.cpp \
//     src/audio/audio_decode.cpp src/audio/audio_player.cpp src/audio/act_audio.cpp \
//     src/viewers/act.cpp src/viewers/act_library.cpp \
//     src/pak/pak_io.cpp src/pak/aes256.cpp src/pak/ewaf256.cpp src/pak/zlib_codec.cpp \
//     src/ui/precise_sleep.cpp build-release/lib/zlib-turbo/libzs.a -lwinmm -o test/audio_test.exe
// (winmm is linked only for timeGetDevCaps/timeBeginPeriod in precise_sleep.cpp; waveOut itself
//  is still loaded dynamically by audio_player.cpp.)
//
// Environment overrides: DNT_AUDIO_SAMPLES, DNT_AUDIO_REFS, DNT_ACTS_DIR, DNT_PAK_DIR.

#include "audio/act_audio.hpp"
#include "audio/audio_decode.hpp"
#include "audio/audio_player.hpp"
#include "pak/pak_core.hpp"
#include "viewers/act.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace dnt::audio;
using dnt::viewers::ActAction;
using dnt::viewers::ActSignal;
using Bytes = std::vector<std::uint8_t>;

// ---------------------------------------------------------------------------------------------
// tiny test harness
// ---------------------------------------------------------------------------------------------
static int g_checks = 0;
static int g_failures = 0;

static void check(bool cond, const std::string& what)
{
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::printf("  [FAIL] %s\n", what.c_str());
    }
}

static void check_int(long long got, long long want, const std::string& what)
{
    ++g_checks;
    if (got != want) {
        ++g_failures;
        std::printf("  [FAIL] %s: got %lld, want %lld\n", what.c_str(), got, want);
    }
}

static void check_str(const std::string& got, const std::string& want, const std::string& what)
{
    ++g_checks;
    if (got != want) {
        ++g_failures;
        std::printf("  [FAIL] %s: got '%s', want '%s'\n", what.c_str(), got.c_str(), want.c_str());
    }
}

static void check_near(double got, double want, double tol, const std::string& what)
{
    ++g_checks;
    if (!(std::fabs(got - want) <= tol)) {
        ++g_failures;
        std::printf("  [FAIL] %s: got %.9f, want %.9f (tol %.9f)\n", what.c_str(), got, want, tol);
    }
}

static bool approx(double a, double b, double tol = 1e-5)
{
    return std::fabs(a - b) <= tol;
}

static void section(const char* name)
{
    std::printf("\n== %s ==\n", name);
}

static double now_ms()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

static void sleep_ms(int ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// ---------------------------------------------------------------------------------------------
// paths / file helpers
// ---------------------------------------------------------------------------------------------
static fs::path env_path(const char* var, const wchar_t* fallback)
{
    const char* v = std::getenv(var);
    if (v && *v) {
        const int n = std::strlen(v);
        const int wn = MultiByteToWideChar(CP_UTF8, 0, v, n, nullptr, 0);
        std::wstring w(static_cast<std::size_t>(wn), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, v, n, w.data(), wn);
        return fs::path(w);
    }
    return fs::path(fallback);
}

static bool read_file(const fs::path& p, Bytes& out)
{
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff size = f.tellg();
    if (size < 0) return false;
    f.seekg(0);
    out.resize(static_cast<std::size_t>(size));
    if (size > 0) f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    return static_cast<bool>(f) || f.gcount() == size;
}

static std::string lower_ascii(std::string_view s)
{
    std::string o(s);
    for (char& c : o) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return o;
}

static std::string base_name(std::string_view s)
{
    const std::size_t p = s.find_last_of("\\/");
    return std::string(p == std::string_view::npos ? s : s.substr(p + 1));
}

// ---------------------------------------------------------------------------------------------
// PAC: case-insensitive basename lookup over L:\DragonNest\ResourceNN.pak (pak::PakFile)
// ---------------------------------------------------------------------------------------------
class PakIndex {
public:
    bool open_dir(const fs::path& dir)
    {
        for (int i = 0; i <= 31; ++i) {
            wchar_t name[32];
            std::swprintf(name, 32, L"Resource%02d.pak", i);
            const fs::path p = dir / name;
            std::error_code ec;
            if (!fs::exists(p, ec)) continue;
            try {
                auto pak = std::make_unique<pak::PakFile>();
                pak->load(p);
                paks_.push_back(std::move(pak));
            } catch (const std::exception& e) {
                std::printf("  (warning: cannot open %ls: %s)\n", p.c_str(), e.what());
            }
        }
        return !paks_.empty();
    }

    std::size_t pak_count() const { return paks_.size(); }

    void build()
    {
        if (built_) return;
        for (std::size_t pi = 0; pi < paks_.size(); ++pi) {
            const auto& entries = paks_[pi]->entries();
            for (std::size_t ei = 0; ei < entries.size(); ++ei) {
                const pak::Entry& e = entries[ei];
                if (e.isTombstone()) continue;
                const std::string key = lower_ascii(e.fileName());
                if (key.empty()) continue;
                by_name_[key] = {pi, ei}; // later PAKs / later records win
            }
        }
        built_ = true;
    }

    bool find(const std::string& file, std::size_t& pi, std::size_t& ei)
    {
        build();
        const auto it = by_name_.find(lower_ascii(base_name(file)));
        if (it == by_name_.end()) return false;
        pi = it->second.first;
        ei = it->second.second;
        return true;
    }

    Bytes read(const std::string& file)
    {
        std::size_t pi = 0, ei = 0;
        if (!find(file, pi, ei)) return {};
        try {
            return paks_[pi]->readSubfile(ei);
        } catch (const std::exception&) {
            return {};
        }
    }

    std::string path_of(const std::string& file)
    {
        std::size_t pi = 0, ei = 0;
        if (!find(file, pi, ei)) return {};
        return paks_[pi]->entry(ei).fullPath;
    }

private:
    std::vector<std::unique_ptr<pak::PakFile>> paks_;
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> by_name_;
    bool built_ = false;
};

static AssetProvider pak_provider(PakIndex& paks)
{
    return [&paks](const std::string& file) { return paks.read(file); };
}

// ---------------------------------------------------------------------------------------------
// synthetic ACT helpers
// ---------------------------------------------------------------------------------------------
static void set_f32(ActSignal& s, int slot, float v)
{
    std::int32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    s.data[static_cast<std::size_t>(slot)] = bits;
}

static ActSignal make_sig11(int start, int end, const std::string& file, float vol = 1.0f, int prob = 100, int type = 0,
                            int random = 0, int high = 0, int loop = 0, float fade = 0.0f, int order = 0,
                            bool with_string = true, float max_dist = 1200.0f, float min_ratio = 0.5f)
{
    ActSignal s;
    s.signal_index = 11;
    s.start_frame = start;
    s.end_frame = end;
    s.order = order;
    const int n = std::max(16, dnt::viewers::act_signal_int_count(11));
    s.data.assign(static_cast<std::size_t>(n), 0);
    set_f32(s, 1, vol);
    set_f32(s, 2, max_dist);
    set_f32(s, 3, min_ratio);
    s.data[5] = prob;
    s.data[6] = type;
    s.data[7] = random;
    s.data[8] = high;
    s.data[9] = loop;
    set_f32(s, 10, fade);
    if (with_string) {
        s.data[0] = 0;
        s.string_index = {0};
        s.strings = {file};
    }
    return s;
}

static ActAction make_action(const std::string& name, std::vector<ActSignal> signals, std::uint32_t length = 0)
{
    ActAction a;
    a.name = name;
    a.length = length;
    a.signals = std::move(signals);
    return a;
}

// ---------------------------------------------------------------------------------------------
// synthetic WAV helpers
// ---------------------------------------------------------------------------------------------
static void put_u16(Bytes& b, std::uint16_t v)
{
    b.push_back(static_cast<std::uint8_t>(v & 0xFF));
    b.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}

static void put_u32(Bytes& b, std::uint32_t v)
{
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
}

static void put_fourcc(Bytes& b, const char* id)
{
    b.insert(b.end(), id, id + 4);
}

static Bytes make_chunk(const char* id, const Bytes& payload)
{
    Bytes c;
    put_fourcc(c, id);
    put_u32(c, static_cast<std::uint32_t>(payload.size()));
    c.insert(c.end(), payload.begin(), payload.end());
    if (payload.size() & 1u) c.push_back(0);
    return c;
}

static Bytes make_riff(const std::vector<Bytes>& chunks)
{
    Bytes body;
    put_fourcc(body, "WAVE");
    for (const Bytes& c : chunks) body.insert(body.end(), c.begin(), c.end());
    Bytes out;
    put_fourcc(out, "RIFF");
    put_u32(out, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

static Bytes make_fmt(std::uint16_t tag, std::uint16_t channels, std::uint32_t rate, std::uint16_t bits,
                      std::uint16_t block_align = 0, std::uint32_t byte_rate = 0, std::uint16_t extra_size = 0,
                      const Bytes& extra = {})
{
    if (block_align == 0) block_align = static_cast<std::uint16_t>(channels * ((bits + 7) / 8));
    if (byte_rate == 0) byte_rate = rate * block_align;
    Bytes f;
    put_u16(f, tag);
    put_u16(f, channels);
    put_u32(f, rate);
    put_u32(f, byte_rate);
    put_u16(f, block_align);
    put_u16(f, bits);
    if (extra_size > 0 || !extra.empty()) {
        const std::uint16_t cb = extra_size > 0 ? extra_size : static_cast<std::uint16_t>(extra.size());
        put_u16(f, cb);
        f.insert(f.end(), extra.begin(), extra.end());
    }
    return f;
}

static Bytes make_fmt_extensible(std::uint16_t sub_tag, std::uint16_t channels, std::uint32_t rate, std::uint16_t bits)
{
    Bytes extra;
    put_u16(extra, 22);            // cbSize
    put_u16(extra, bits);          // wValidBitsPerSample
    put_u32(extra, 0);             // dwChannelMask
    put_u32(extra, sub_tag);       // SubFormat GUID Data1 = format tag
    put_u16(extra, 0x0000);        // Data2
    put_u16(extra, 0x0010);        // Data3
    static const std::uint8_t tail[8] = {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
    extra.insert(extra.end(), tail, tail + 8);
    Bytes f;
    put_u16(f, 0xFFFE);
    put_u16(f, channels);
    put_u32(f, rate);
    put_u32(f, rate * channels * (bits / 8));
    put_u16(f, static_cast<std::uint16_t>(channels * (bits / 8)));
    put_u16(f, bits);
    f.insert(f.end(), extra.begin(), extra.end());
    return f;
}

static Bytes pcm16_bytes(const std::vector<std::int16_t>& samples)
{
    Bytes p;
    p.reserve(samples.size() * 2);
    for (std::int16_t s : samples) put_u16(p, static_cast<std::uint16_t>(s));
    return p;
}

static Bytes make_wav_pcm16(const std::vector<std::int16_t>& samples, int rate = 44100, int channels = 1)
{
    return make_riff({make_chunk("fmt ", make_fmt(1, static_cast<std::uint16_t>(channels), static_cast<std::uint32_t>(rate), 16)),
                      make_chunk("data", pcm16_bytes(samples))});
}

static Bytes make_tone_wav(std::int16_t value, std::size_t frames, int rate = 44100)
{
    return make_wav_pcm16(std::vector<std::int16_t>(frames, value), rate, 1);
}

// The mixer's exact arithmetic for a sample at integer position (step 1, frac 0):
//   (int)( (float)sample / 32768.0f * gain * 32767.0f )  (truncation toward zero, like the reference)
static int expected_mix(std::int16_t src, float gain)
{
    const float v = static_cast<float>(src) / 32768.0f;
    return static_cast<int>(v * gain * 32767.0f);
}

static bool all_zero(const std::vector<std::int16_t>& pcm)
{
    for (std::int16_t s : pcm) {
        if (s != 0) return false;
    }
    return true;
}

// =============================================================================================
// 1. Magic detection
// =============================================================================================
static void testMagicDetection()
{
    section("1. container magic detection");
    check(detect_by_magic(Bytes{'O', 'g', 'g', 'S', 0, 2}) == AudioContainer::OggVorbis, "OggS -> OggVorbis");
    check(detect_by_magic(Bytes{'R', 'I', 'F', 'F', 1, 2, 3, 4, 'W', 'A', 'V', 'E'}) == AudioContainer::RiffWav, "RIFF -> RiffWav");
    check(detect_by_magic(Bytes{0xFF, 0xFB, 0x90, 0x00}) == AudioContainer::Mp3, "FF FB -> Mp3");
    check(detect_by_magic(Bytes{0xFF, 0xE0, 0x00, 0x00}) == AudioContainer::Mp3, "FF E0 (sync only) -> Mp3");
    check(detect_by_magic(Bytes{0xFF, 0xE0}) == AudioContainer::Unknown, "2-byte FF E0 (below the reference's 4-byte magic window) -> Unknown");
    check(detect_by_magic(Bytes{0xFF, 0xDF, 0x00}) == AudioContainer::Unknown, "FF DF (not sync) -> Unknown");
    check(detect_by_magic(Bytes{'I', 'D', '3', 3, 0, 0}) == AudioContainer::Mp3, "ID3 -> Mp3");
    check(detect_by_magic(Bytes{'I', 'D', '3'}) == AudioContainer::Unknown, "3-byte ID3 below the 4-byte magic window -> Unknown");
    check(detect_container(Bytes{'I', 'D', '3'}, "tag.mp3") == AudioContainer::Mp3, "3-byte ID3 + .mp3 -> extension fallback Mp3");
    check(detect_by_magic(Bytes{0x00, 0x01, 0x02}) == AudioContainer::Unknown, "garbage -> Unknown");
    check(detect_by_magic(Bytes{}) == AudioContainer::Unknown, "empty -> Unknown");
    check(detect_by_magic(Bytes{'O', 'g', 'g'}) == AudioContainer::Unknown, "3-byte Ogg -> Unknown");

    // Extension fallback only when magic is unknown; magic always wins over the extension.
    check(detect_container(Bytes{1, 2, 3, 4}, "sound/test.ogg") == AudioContainer::OggVorbis, "unknown magic + .ogg -> Ogg");
    check(detect_container(Bytes{1, 2, 3, 4}, "sound/test.MP3") == AudioContainer::Mp3, "unknown magic + .MP3 -> Mp3");
    check(detect_container(Bytes{1, 2, 3, 4}, "sound/test.wav") == AudioContainer::Unknown, "unknown magic + .wav -> Unknown");
    check(detect_container(Bytes{'O', 'g', 'g', 'S'}, "mislabeled.wav") == AudioContainer::OggVorbis, "OggS overrides .wav");
    check(detect_container(Bytes{0xFF, 0xFB, 0x90, 0x00}, "mislabeled.ogg") == AudioContainer::Mp3, "FF FB overrides .ogg");
    check(detect_container(Bytes{'R', 'I', 'F', 'F'}, "mislabeled.mp3") == AudioContainer::RiffWav, "RIFF overrides .mp3");
    check(detect_container(Bytes{'I', 'D', '3', 3}, "noext") == AudioContainer::Mp3, "ID3 overrides unknown ext");
}

// =============================================================================================
// 2. Decode extracted samples (AudioPlayer reference values)
// =============================================================================================
struct SampleExpect {
    const char* name;
    AudioContainer container;
    int rate;
    int channels;
    std::size_t pcm_bytes;
    std::size_t frames;
};

static const SampleExpect kSampleExpect[] = {
    // name, container, rate, ch, pcm bytes, frames  -- all verified against AudioPlayer.decode
    {"ambience_seagulls.ogg", AudioContainer::OggVorbis, 44100, 2, 2375680, 593920},
    {"dn_bgm_202009_neo_sainthaven.ogg", AudioContainer::Mp3, 44100, 2, 66636288, 16659072}, // mislabeled MP3
    {"dn_bgm_sandhill_xmas_town.ogg", AudioContainer::OggVorbis, 44100, 2, 58300880, 14575220},
    {"harpy_attack01_hit_a.wav", AudioContainer::OggVorbis, 44100, 1, 38656, 19328}, // mislabeled OGG
    {"pet_fox_a_voc_01_a.ogg", AudioContainer::OggVorbis, 44100, 1, 24576, 12288},
    {"player_warrior3_bva_01_b_old.ogg", AudioContainer::RiffWav, 44100, 2, 524, 131}, // mislabeled RIFF WAV
    {"smallmine_explosion_a.wav", AudioContainer::OggVorbis, 44100, 1, 144944, 72472},
    {"swing_short_c.wav", AudioContainer::OggVorbis, 44100, 1, 37308, 18654},
    {"ui_cleargrade_popup.wav", AudioContainer::Mp3, 44100, 1, 179712, 89856}, // MP3-in-WAV (raw MPEG frames)
    {"ui_platecrash.ogg", AudioContainer::Mp3, 44100, 2, 188928, 47232},       // mislabeled MP3
    {"vehicle_tachikoma_engine_idle_01_loop_a.wav", AudioContainer::RiffWav, 44100, 1, 165376, 82688},
};

static const SampleExpect kRefExpect[] = {
    {"academic_newskill_gravitygrenade_03_explosion.ogg", AudioContainer::Mp3, 48000, 1, 230400, 115200},
    {"common_normal_rock_groundimpact02_a.ogg", AudioContainer::OggVorbis, 44100, 1, 176400, 88200},
    {"player_warrior_knight_skill_overline_voc01_a.ogg", AudioContainer::OggVorbis, 44100, 1, 26804, 13402},
    {"player_warrior_knight_skill_overline_voc02_a.ogg", AudioContainer::OggVorbis, 44100, 1, 83376, 41688},
    {"statefx_attackup.ogg", AudioContainer::OggVorbis, 44100, 1, 144128, 72064},
    {"warrior_skill_dashslash_swing_a.wav", AudioContainer::Mp3, 44100, 1, 119808, 59904},
    {"player_warrior_bva_03_b.wav", AudioContainer::Mp3, 44100, 1, 23040, 11520},
};

static bool decode_expect(const fs::path& dir, const SampleExpect& e)
{
    const fs::path p = dir / e.name;
    Bytes data;
    if (!read_file(p, data)) {
        std::printf("  [SKIP] %s (file missing: %ls)\n", e.name, p.c_str());
        return false;
    }
    check(detect_container(data, e.name) == e.container, std::string(e.name) + " detected container");
    const double t0 = now_ms();
    DecodeResult r = decode_audio(data, e.name);
    const double ms = now_ms() - t0;
    check(r.ok(), std::string(e.name) + " decode ok" + (r.error.empty() ? "" : ": " + r.error));
    if (!r.ok()) return false;
    const DecodedAudio& a = r.audio;
    check(a.container == e.container, std::string(e.name) + " decoded container");
    check_int(a.sample_rate, e.rate, std::string(e.name) + " sample rate");
    check_int(a.channels, e.channels, std::string(e.name) + " channels");
    check_int(static_cast<long long>(a.byte_size()), static_cast<long long>(e.pcm_bytes), std::string(e.name) + " PCM bytes (reference value)");
    check_int(static_cast<long long>(a.frame_count()), static_cast<long long>(e.frames), std::string(e.name) + " frame count (reference value)");
    check_int(static_cast<long long>(a.pcm.size() * 2), static_cast<long long>(e.pcm_bytes), std::string(e.name) + " pcm vector size");
    bool any = false;
    for (std::int16_t s : a.pcm) {
        if (s != 0) {
            any = true;
            break;
        }
    }
    // player_warrior3_bva_01_b_old.ogg is a 3 ms all-zero RIFF WAV (decodes 524 zero bytes too).
    if (std::string_view(e.name).find("player_warrior3_bva_01_b_old") != std::string_view::npos) {
        check(!any, std::string(e.name) + " is all-zero PCM like the reference");
    } else {
        check(any, std::string(e.name) + " has non-zero samples");
    }
    std::printf("  [ok] %-52s %-4s rate=%d ch=%d pcm=%zu frames=%zu (%.0f ms)\n", e.name, to_string(a.container), a.sample_rate,
                a.channels, a.byte_size(), a.frame_count(), ms);
    return true;
}

static void testDecodeSamples()
{
    section("2. decode extracted client samples (match AudioPlayer PCM sizes)");
    const fs::path samples = env_path("DNT_AUDIO_SAMPLES", L"J:\\Temp\\opencode\\dn_fixtures\\audio_samples");
    const fs::path refs = env_path("DNT_AUDIO_REFS", L"J:\\Temp\\opencode\\dn_fixtures\\ref_overline\\assets\\refs");
    int decoded = 0;
    if (fs::exists(samples)) {
        for (const SampleExpect& e : kSampleExpect) {
            if (decode_expect(samples, e)) ++decoded;
        }
    } else {
        std::printf("  [SKIP] samples dir missing: %ls\n", samples.c_str());
    }
    if (fs::exists(refs)) {
        for (const SampleExpect& e : kRefExpect) {
            if (decode_expect(refs, e)) ++decoded;
        }
    } else {
        std::printf("  [SKIP] refs dir missing: %ls\n", refs.c_str());
    }
    std::printf("  decoded %d reference files\n", decoded);

    // Stateless AudioPlayer::decode_buffer wrapper.
    Bytes test_bytes{'O', 'g', 'g', 'S', 0, 0, 0, 0};
    DecodeResult bad = AudioPlayer::decode_buffer(test_bytes, "x.ogg");
    check(!bad.ok() && !bad.error.empty(), "decode_buffer reports corrupt OGG error");

    // Real WAV payload check (vehicle_tachikoma...): decoded PCM must equal the file's data chunk.
    const fs::path wavp = samples / "vehicle_tachikoma_engine_idle_01_loop_a.wav";
    Bytes wav;
    if (read_file(wavp, wav)) {
        DecodeResult r = decode_audio(wav, wavp.filename().string());
        check(r.ok(), "vehicle WAV decodes");
        // find the 'data' chunk payload
        std::size_t data_off = 0, data_len = 0;
        for (std::size_t p = 12; p + 8 <= wav.size();) {
            const std::uint32_t sz = static_cast<std::uint32_t>(wav[p + 4]) | (static_cast<std::uint32_t>(wav[p + 5]) << 8) |
                                     (static_cast<std::uint32_t>(wav[p + 6]) << 16) | (static_cast<std::uint32_t>(wav[p + 7]) << 24);
            if (std::memcmp(wav.data() + p, "data", 4) == 0) {
                data_off = p + 8;
                data_len = sz;
                break;
            }
            p += 8 + sz + (sz & 1u);
        }
        check(data_len == 165376, "vehicle WAV data chunk size 165376");
        check(data_off + data_len <= wav.size(), "vehicle WAV data chunk inside file");
        if (r.ok() && data_off + data_len <= wav.size()) {
            check(r.audio.pcm.size() * 2 == data_len, "vehicle WAV decoded byte count equals data chunk");
            check(std::memcmp(r.audio.pcm.data(), wav.data() + data_off, data_len) == 0,
                  "vehicle WAV decoded PCM is byte-identical to the RIFF data chunk");
        }
        // The stereo mini WAV (524 PCM bytes) equals its data chunk as well.
        const fs::path minip = samples / "player_warrior3_bva_01_b_old.ogg";
        Bytes mini;
        if (read_file(minip, mini)) {
            DecodeResult rm = decode_audio(mini, "player_warrior3_bva_01_b_old.ogg");
            check(rm.ok() && rm.audio.channels == 2 && rm.audio.pcm.size() * 2 == 524, "mini RIFF WAV stereo decode 524 bytes");
            bool found = false;
            for (std::size_t p = 12; p + 8 <= mini.size();) {
                const std::uint32_t sz = static_cast<std::uint32_t>(mini[p + 4]) | (static_cast<std::uint32_t>(mini[p + 5]) << 8) |
                                         (static_cast<std::uint32_t>(mini[p + 6]) << 16) | (static_cast<std::uint32_t>(mini[p + 7]) << 24);
                if (std::memcmp(mini.data() + p, "data", 4) == 0 && p + 8 + 524 <= mini.size() && rm.ok()) {
                    check(std::memcmp(rm.audio.pcm.data(), mini.data() + p + 8, 524) == 0, "mini WAV PCM identical to data chunk");
                    found = true;
                    break;
                }
                p += 8 + sz + (sz & 1u);
            }
            check(found, "mini WAV data chunk found");
        }
    }
}

// =============================================================================================
// 3. Real PAK assets: decode + player cache/playback
// =============================================================================================
// =============================================================================================
// 3. Real PAK assets: decode + player cache/playback
// =============================================================================================
struct PakExpectItem {
    const char* name;
    std::size_t file_bytes;
    AudioContainer container;
    int rate;
    int channels;
    std::size_t pcm_bytes;
};

static const PakExpectItem kPakExpects[] = {
    {"Archer_Skill_Airwalk.wav", 21943, AudioContainer::Mp3, 44100, 1, 96768}, // MP3-in-WAV
    {"Ambience_Seagulls.ogg", 331207, AudioContainer::OggVorbis, 44100, 2, 2375680},
    {"Fireworks_Bomb_a.ogg", 55067, AudioContainer::OggVorbis, 44100, 1, 240640},
};

static void testPakRealAssets(PakIndex& paks, bool have_paks)
{
    section("3. real client PAK assets (L:\\DragonNest ResourceNN.pak)");
    if (!have_paks) {
        std::printf("  [SKIP] no PAK files available\n");
        return;
    }
    std::printf("  paks loaded: %zu\n", paks.pak_count());
    AudioPlayer player(AudioPlayer::OutputMode::Offline);
    player.init();
    for (const PakExpectItem& e : kPakExpects) {
        Bytes data;
        try {
            data = paks.read(e.name);
        } catch (const std::exception& ex) {
            std::printf("  [FAIL] read %s: %s\n", e.name, ex.what());
            ++g_failures;
        }
        check_int(static_cast<long long>(data.size()), static_cast<long long>(e.file_bytes), std::string(e.name) + " PAK size");
        check(!data.empty(), std::string(e.name) + " found in PAKs");
        if (data.empty()) continue;
        const std::string pak_path = paks.path_of(e.name);
        DecodeResult r = decode_audio(data, e.name);
        check(r.ok(), std::string(e.name) + " decodes" + (r.error.empty() ? "" : ": " + r.error));
        if (!r.ok()) continue;
        check(r.audio.container == e.container, std::string(e.name) + " container");
        check_int(r.audio.sample_rate, e.rate, std::string(e.name) + " rate");
        check_int(r.audio.channels, e.channels, std::string(e.name) + " channels");
        check_int(static_cast<long long>(r.audio.byte_size()), static_cast<long long>(e.pcm_bytes),
                  std::string(e.name) + " PCM bytes (reference test value)");
        std::printf("  [ok] %-26s %-8s rate=%d ch=%d pcm=%zu  <- %s\n", e.name, to_string(r.audio.container), r.audio.sample_rate,
                    r.audio.channels, r.audio.byte_size(), pak_path.c_str());

        // pending playEvent -> async decode -> voice -> offline mix.
        player.play_event(e.name, data, 900 + static_cast<int>(player.active_voice_count()), 1.0f, false, 0.0f, false, false);
        check(player.wait_decoded(e.name, 15000), std::string(e.name) + " async decode finished");
        check(player.is_decoded(e.name), std::string(e.name) + " is_decoded after decode");
        // cache key is the basename (lowercase, '\' separators, trimmed)
        std::string upper = e.name;
        for (char& c : upper) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        check(player.is_decoded("Some/Dir/" + upper), std::string(e.name) + " cache key ignores directory and case");
        int count = player.active_voice_count();
        check(count >= 1, std::string(e.name) + " voice active after decode");
        std::vector<std::int16_t> block(512 * 2);
        player.set_volume(0.1f);
        bool any = false;
        for (int b = 0; b < 40 && !any; ++b) { // up to ~0.46 s: some clips start with silence
            player.render_pcm(block.data(), 512);
            for (std::int16_t s : block) {
                if (s != 0) {
                    any = true;
                    break;
                }
            }
        }
        check(any, std::string(e.name) + " produces non-silent output at 10% master volume");
        player.stop_voices();
        check_int(player.active_voice_count(), 0, "stop_voices clears");
    }
    player.shutdown();
}

// =============================================================================================
// 4. Malformed input handling
// =============================================================================================
static void testMalformed()
{
    section("4. malformed input handling");
    const fs::path samples = env_path("DNT_AUDIO_SAMPLES", L"J:\\Temp\\opencode\\dn_fixtures\\audio_samples");
    auto fails = [](const Bytes& data, const std::string& name, const std::string& what) {
        const DecodeResult r = decode_audio(data, name);
        check(!r.ok() && !r.error.empty(), what + " fails cleanly (error: " + (r.error.empty() ? "<none>" : r.error) + ")");
    };
    fails({}, "", "empty input");
    fails({'O', 'g', 'g'}, "a.ogg", "3-byte OGG");
    Bytes ogg_garbage = {'O', 'g', 'g', 'S'};
    ogg_garbage.insert(ogg_garbage.end(), 200, 0x5A);
    fails(ogg_garbage, "bad.ogg", "OggS + garbage");
    Bytes riff_garbage = {'R', 'I', 'F', 'F', 0x10, 0, 0, 0, 'W', 'A', 'V', 'E'};
    riff_garbage.insert(riff_garbage.end(), 64, 0x11);
    fails(riff_garbage, "bad.wav", "RIFF/WAVE + garbage");
    fails({'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'}, "empty.wav", "RIFF/WAVE header only");
    Bytes mp3_garbage = {0xFF, 0xFB, 0x90, 0x00};
    mp3_garbage.insert(mp3_garbage.end(), 100, 0x00);
    fails(mp3_garbage, "bad.mp3", "MP3 sync + zeros");
    Bytes id3_garbage = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 0, 'x', 'y', 'z'};
    fails(id3_garbage, "bad_id3.mp3", "ID3 + garbage");
    Bytes text = {'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd'};
    fails(text, "notes.txt", "plain text");
    fails(text, "fake.ogg", "text named .ogg (extension fallback -> OGG)");
    fails(text, "fake.mp3", "text named .mp3 (extension fallback -> MP3)");
    fails(text, "fake.wav", "text named .wav");

    // Extension fallback actually decodes when the magic is unknown but the payload is valid MP3
    // with leading junk: minimp3 scans for the first frame sync.
    Bytes mp3;
    if (read_file(samples / "ui_cleargrade_popup.wav", mp3) && mp3.size() > 64) {
        check(decode_audio(mp3, "ok.mp3").ok(), "magic FF FB MP3 decodes");
        // Truncated streams fail (or at least never crash) and small prefixes yield errors.
        for (std::size_t cut : {std::size_t(1), std::size_t(3), std::size_t(40)}) {
            Bytes t(mp3.begin(), mp3.begin() + static_cast<std::ptrdiff_t>(cut));
            const DecodeResult r = decode_audio(t, "trunc.mp3");
            check(!r.ok(), "truncated MP3 (" + std::to_string(cut) + " bytes) rejected: " + r.error);
        }
    }
    Bytes ogg;
    if (read_file(samples / "ambience_seagulls.ogg", ogg) && ogg.size() > 64) {
        for (std::size_t cut : {std::size_t(4), std::size_t(40), std::size_t(200)}) {
            Bytes t(ogg.begin(), ogg.begin() + static_cast<std::ptrdiff_t>(cut));
            const DecodeResult r = decode_audio(t, "trunc.ogg");
            check(!r.ok(), "truncated OGG (" + std::to_string(cut) + " bytes) rejected: " + r.error);
        }
        // MP3 magic inside data named .ogg is detected by magic, not extension (already covered).
        check(decode_ogg_vorbis(mp3).ok() == false, "decode_ogg_vorbis rejects MP3 data");
    }
    Bytes wav;
    if (read_file(samples / "vehicle_tachikoma_engine_idle_01_loop_a.wav", wav) && wav.size() > 64) {
        for (std::size_t cut : {std::size_t(8), std::size_t(20), std::size_t(44)}) {
            Bytes t(wav.begin(), wav.begin() + static_cast<std::ptrdiff_t>(cut));
            const DecodeResult r = decode_audio(t, "trunc.wav");
            check(!r.ok(), "truncated WAV (" + std::to_string(cut) + " bytes) rejected: " + r.error);
        }
        // A RIFF WAV cut short inside its (last) data chunk is clamped to the bytes present and decodes.
        Bytes synth = make_tone_wav(1000, 500); // 1000 PCM bytes in the trailing data chunk
        Bytes t(synth.begin(), synth.begin() + static_cast<std::ptrdiff_t>(synth.size() - 100));
        const DecodeResult r = decode_audio(t, "clamped.wav");
        check(r.ok() && r.audio.channels == 1 && r.audio.sample_rate == 44100, "truncated WAV data chunk is clamped and decodes");
        if (r.ok()) {
            check_int(static_cast<long long>(r.audio.pcm.size() * 2), 900, "clamped WAV PCM byte count (900 of 1000 bytes)");
        }
    }
}

// =============================================================================================
// 5. WAV parser variants
// =============================================================================================
static void testWavVariants()
{
    section("5. WAV parser variants");
    {
        // PCM16 mono / stereo
        DecodeResult r = decode_wav(make_wav_pcm16({100, -100, 32767, -32768}, 44100, 1));
        check(r.ok() && r.audio.channels == 1 && r.audio.frame_count() == 4, "PCM16 mono basic");
        check(r.ok() && r.audio.pcm == std::vector<std::int16_t>({100, -100, 32767, -32768}), "PCM16 mono samples");
        r = decode_wav(make_wav_pcm16({1, 2, 3, 4}, 48000, 2));
        check(r.ok() && r.audio.channels == 2 && r.audio.sample_rate == 48000 && r.audio.frame_count() == 2, "PCM16 stereo basic");
        check(r.ok() && r.audio.pcm == std::vector<std::int16_t>({1, 2, 3, 4}), "PCM16 stereo interleaved samples");
    }
    {
        // PCM8 unsigned -> signed 16
        Bytes data = {0, 128, 255};
        DecodeResult r = decode_wav(make_riff({make_chunk("fmt ", make_fmt(1, 1, 22050, 8)), make_chunk("data", data)}));
        check(r.ok(), "PCM8 decodes");
        check(r.ok() && r.audio.sample_rate == 22050 && r.audio.pcm == std::vector<std::int16_t>({-32768, 0, 32512}),
              "PCM8 unsigned mapping {-32768, 0, 32512}");
    }
    {
        // PCM24 -> top 16 bits
        Bytes data;
        auto put24 = [&data](std::uint32_t v) {
            data.push_back(static_cast<std::uint8_t>(v & 0xFF));
            data.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
            data.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
        };
        put24(0x123456); // -> 0x1234
        put24(0xFFFFFF); // -1 -> -1
        put24(0x800000); // -8388608 -> -32768
        put24(0x7FFFFF); // 8388607 -> 32767
        DecodeResult r = decode_wav(make_riff({make_chunk("fmt ", make_fmt(1, 1, 44100, 24)), make_chunk("data", data)}));
        check(r.ok() && r.audio.pcm == std::vector<std::int16_t>({0x1234, -1, -32768, 32767}), "PCM24 top-16-bit mapping");
    }
    {
        // PCM32 -> top 16 bits
        Bytes data;
        put_u32(data, 0x12345678u); // >> 16 = 0x1234
        put_u32(data, 0x80000000u); // -2^31 >> 16 = -32768
        put_u32(data, 0x7FFF0000u); // +32767
        put_u32(data, 0xFFFF0000u); // -1
        DecodeResult r = decode_wav(make_riff({make_chunk("fmt ", make_fmt(1, 2, 44100, 32)), make_chunk("data", data)}));
        check(r.ok() && r.audio.channels == 2 && r.audio.frame_count() == 2, "PCM32 stereo frames");
        check(r.ok() && r.audio.pcm == std::vector<std::int16_t>({0x1234, -32768, 32767, -1}), "PCM32 >> 16 mapping");
    }
    {
        // IEEE float32
        Bytes data;
        auto putf = [&data](float f) {
            std::uint32_t u = 0;
            std::memcpy(&u, &f, 4);
            put_u32(data, u);
        };
        putf(0.0f);
        putf(0.5f);
        putf(-0.5f);
        putf(1.0f);
        putf(-1.0f);
        putf(2.0f); // clipped
        putf(-2.0f); // clipped
        putf(std::numeric_limits<float>::quiet_NaN());
        DecodeResult r = decode_wav(make_riff({make_chunk("fmt ", make_fmt(3, 1, 48000, 32)), make_chunk("data", data)}));
        check(r.ok() && r.audio.sample_rate == 48000, "float32 WAV decodes");
        check(r.ok() && r.audio.pcm == std::vector<std::int16_t>({0, 16384, -16384, 32767, -32767, 32767, -32767, 0}),
              "float32 -> s16 mapping (clip + NaN)");
        // 64-bit float
        Bytes d64;
        auto putd = [&d64](double v) {
            std::uint64_t u = 0;
            std::memcpy(&u, &v, 8);
            put_u32(d64, static_cast<std::uint32_t>(u & 0xFFFFFFFFull));
            put_u32(d64, static_cast<std::uint32_t>(u >> 32));
        };
        putd(0.25);
        putd(-0.25);
        DecodeResult r64 = decode_wav(make_riff({make_chunk("fmt ", make_fmt(3, 1, 44100, 64)), make_chunk("data", d64)}));
        check(r64.ok() && r64.audio.pcm == std::vector<std::int16_t>({8192, -8192}), "float64 -> s16 mapping");
    }
    {
        // WAVE_FORMAT_EXTENSIBLE with PCM subformat
        Bytes data = pcm16_bytes({1000, -1000});
        DecodeResult r = decode_wav(
            make_riff({make_chunk("fmt ", make_fmt_extensible(1, 1, 44100, 16)), make_chunk("data", data)}));
        check(r.ok() && r.audio.channels == 1 && r.audio.pcm == std::vector<std::int16_t>({1000, -1000}),
              "WAVE_FORMAT_EXTENSIBLE (PCM subformat)");
        // Extensible with unsupported subformat (ADPCM) fails cleanly.
        DecodeResult bad = decode_wav(
            make_riff({make_chunk("fmt ", make_fmt_extensible(2, 1, 44100, 4)), make_chunk("data", data)}));
        check(!bad.ok(), "WAVE_FORMAT_EXTENSIBLE with ADPCM subformat rejected");
    }
    {
        // A-law / mu-law
        DecodeResult ra = decode_wav(make_riff({make_chunk("fmt ", make_fmt(6, 1, 8000, 8)), make_chunk("data", Bytes{0xD5, 0x55})}));
        check(ra.ok() && ra.audio.pcm == std::vector<std::int16_t>({8, -8}), "A-law silence bytes -> {8, -8}");
        DecodeResult ru = decode_wav(make_riff({make_chunk("fmt ", make_fmt(7, 1, 8000, 8)), make_chunk("data", Bytes{0xFF, 0x7F})}));
        check(ru.ok() && ru.audio.pcm == std::vector<std::int16_t>({0, 0}), "mu-law silence bytes -> {0, 0}");
    }
    {
        // Chunk ordering: JUNK (odd size -> padded) + bext before fmt, iXML after data; data before fmt.
        Bytes data = pcm16_bytes({7, 8, 9, 10});
        Bytes wav = make_riff({make_chunk("JUNK", Bytes{1, 2, 3, 4, 5}), make_chunk("bext", Bytes(20, 0)),
                               make_chunk("fmt ", make_fmt(1, 2, 44100, 16)), make_chunk("data", data),
                               make_chunk("iXML", Bytes{'<', 'x', '/', '>'})});
        DecodeResult r = decode_wav(wav);
        check(r.ok() && r.audio.channels == 2 && r.audio.frame_count() == 2 &&
                  r.audio.pcm == std::vector<std::int16_t>({7, 8, 9, 10}),
              "JUNK/bext before fmt + iXML after data, odd chunk padding");
        // data chunk before fmt chunk
        Bytes wav2 = make_riff({make_chunk("data", data), make_chunk("fmt ", make_fmt(1, 2, 44100, 16))});
        DecodeResult r2 = decode_wav(wav2);
        check(r2.ok() && r2.audio.pcm == std::vector<std::int16_t>({7, 8, 9, 10}), "data chunk before fmt chunk accepted");
    }
    {
        // Streaming/unknown data size (0xFFFFFFFF) and size > remaining bytes -> clamp.
        Bytes wav = make_riff({make_chunk("fmt ", make_fmt(1, 1, 44100, 16)), make_chunk("data", pcm16_bytes({5, 6, 7}))});
        // patch data chunk size to 0xFFFFFFFF
        for (std::size_t p = 12; p + 8 <= wav.size();) {
            std::uint32_t sz = static_cast<std::uint32_t>(wav[p + 4]) | (static_cast<std::uint32_t>(wav[p + 5]) << 8) |
                               (static_cast<std::uint32_t>(wav[p + 6]) << 16) | (static_cast<std::uint32_t>(wav[p + 7]) << 24);
            if (std::memcmp(wav.data() + p, "data", 4) == 0) {
                for (int i = 0; i < 4; ++i) wav[p + 4 + static_cast<std::size_t>(i)] = 0xFF;
                break;
            }
            p += 8 + sz + (sz & 1u);
        }
        DecodeResult r = decode_wav(wav);
        check(r.ok() && r.audio.pcm == std::vector<std::int16_t>({5, 6, 7}), "data size 0xFFFFFFFF clamped to remaining bytes");
        // odd data byte length: 3 bytes of 16-bit mono -> 1 complete frame
        Bytes wav3 = make_riff({make_chunk("fmt ", make_fmt(1, 1, 44100, 16)), make_chunk("data", Bytes{0x34, 0x12, 0x99})});
        DecodeResult r3 = decode_wav(wav3);
        check(r3.ok() && r3.audio.pcm == std::vector<std::int16_t>({0x1234}), "trailing partial frame dropped");
    }
    {
        // Error cases
        auto bad = [](const Bytes& w, const std::string& what) {
            const DecodeResult r = decode_wav(w);
            check(!r.ok() && !r.error.empty(), what + " rejected: " + r.error);
        };
        bad(Bytes{}, "empty");
        bad(Bytes{'R', 'I', 'F', 'F'}, "4 bytes");
        bad(make_riff({make_chunk("fmt ", make_fmt(1, 1, 44100, 16))}), "missing data chunk");
        bad(make_riff({make_chunk("data", pcm16_bytes({1, 2}))}), "missing fmt chunk");
        bad(make_riff({make_chunk("fmt ", make_fmt(1, 1, 44100, 16)), make_chunk("data", {})}), "empty data chunk");
        bad(make_riff({make_chunk("fmt ", make_fmt(2, 1, 44100, 4)), make_chunk("data", Bytes{1, 2, 3, 4})}), "MS ADPCM tag");
        bad(make_riff({make_chunk("fmt ", make_fmt(0x11, 1, 44100, 4)), make_chunk("data", Bytes{1, 2, 3, 4})}), "IMA ADPCM tag");
        bad(make_riff({make_chunk("fmt ", make_fmt(0x55, 1, 44100, 0)), make_chunk("data", Bytes{1, 2, 3, 4})}), "MP3 WAV tag");
        bad(make_riff({make_chunk("fmt ", make_fmt(1, 0, 44100, 16)), make_chunk("data", Bytes{1, 2})}), "zero channels");
        bad(make_riff({make_chunk("fmt ", make_fmt(1, 1, 0, 16)), make_chunk("data", Bytes{1, 2})}), "zero sample rate");
        bad(make_riff({make_chunk("fmt ", make_fmt(1, 1, 44100, 12)), make_chunk("data", Bytes{1, 2})}), "PCM 12-bit");
        Bytes trunc_fmt = make_fmt(1, 1, 44100, 16);
        trunc_fmt.resize(10);
        bad(make_riff({make_chunk("fmt ", trunc_fmt), make_chunk("data", Bytes{1, 2})}), "fmt chunk shorter than 16 bytes");
        // Non-RIFF
        bad(Bytes{'O', 'g', 'g', 'S', 1, 2, 3, 4, 5, 6, 7, 8}, "non-RIFF bytes");
    }
    {
        // MP3-in-WAV variant: raw MP3 frames named .wav (magic FF FB, no RIFF) -> decoded via magic.
        const fs::path samples = env_path("DNT_AUDIO_SAMPLES", L"J:\\Temp\\opencode\\dn_fixtures\\audio_samples");
        Bytes mp3;
        if (read_file(samples / "ui_cleargrade_popup.wav", mp3)) {
            check(detect_by_magic(mp3) == AudioContainer::Mp3, "MP3-in-WAV (.wav raw MPEG frames) detected by FF FB magic");
            DecodeResult r = decode_audio(mp3, "ui_cleargrade_popup.wav");
            check(r.ok() && r.audio.container == AudioContainer::Mp3 && r.audio.byte_size() == 179712, "MP3-in-WAV decodes to 179712 bytes");
        }
    }
}

// =============================================================================================
// 6. Offline mixer / voice tests
// =============================================================================================
static void testMixerOffline()
{
    section("6. offline mixer / voice engine");
    const Bytes tone = make_tone_wav(16384, 1000);            // mono 44.1k, 1000 frames, +0.5 FS
    const Bytes toneNeg = make_tone_wav(-16384, 1000);        // mono, -0.5 FS
    const Bytes toneQ = make_tone_wav(8192, 1000);            // mono, +0.25 FS
    const Bytes pattern = make_wav_pcm16({1000, 2000, -1000, -2000}, 44100, 1);
    const Bytes stereo = make_wav_pcm16({16384, -16384, 16384, -16384}, 44100, 2);
    std::vector<std::int16_t> block(512 * 2);

    AudioPlayer player(AudioPlayer::OutputMode::Offline);
    check(player.output_mode() == AudioPlayer::OutputMode::Offline, "output_mode Offline");
    check_near(player.volume(), 0.10, 1e-7, "default master volume is 0.10 (10%)");
    player.init();
    check(!player.device_active(), "offline player has no device");
    check(player.output_status() != "waveOut 44100 Hz stereo s16", "offline status is not waveOut");

    // volume clamping
    player.set_volume(2.0f);
    check_near(player.volume(), 1.0, 1e-7, "set_volume clamps high to 1.0");
    player.set_volume(-0.5f);
    check_near(player.volume(), 0.0, 1e-7, "set_volume clamps low to 0.0");
    player.set_volume(std::numeric_limits<float>::quiet_NaN());
    check_near(player.volume(), 0.0, 1e-7, "set_volume(NaN) -> 0.0");
    player.set_volume(AudioPlayer::kDefaultVolume);

    // play() legacy helper: default 10 % master, event volume 1.0, loop.
    check(player.play("tone.wav", tone, 1.0f, true, 0.0f), "play(tone.wav) succeeds");
    check(player.is_decoded("tone.wav"), "play() caches decoded PCM");
    check_int(player.active_voice_count(), 1, "1 voice active after play");
    check_str(player.current_name(), "tone.wav", "current_name after play");
    check_int(static_cast<long long>(player.render_pcm(block.data(), 512)), 512, "render_pcm returns frames");
    const int expect10 = expected_mix(16384, 0.10f * 1.0f);
    check_int(block[0], expect10, "L sample at default 10% volume = 1638");
    check_int(block[1], expect10, "R sample mono duplicated at default 10% volume");
    check_int(block[2 * 511], expect10, "last sample of block at 10% volume");
    check_int(expect10, 1638, "expected value literal 1638");

    // master volume 0.5, event volume 1.0 -> 8191
    player.set_volume(0.5f);
    player.render_pcm(block.data(), 512);
    check_int(block[0], expected_mix(16384, 0.5f), "master 0.5 -> 8191");
    check_int(block[0], 8191, "8191 literal");
    // event volume 0.5 -> gain 0.25 -> 4095
    check(player.play("tone.wav", tone, 0.5f, true, 0.0f), "play with event volume 0.5");
    player.render_pcm(block.data(), 512);
    check_int(block[0], expected_mix(16384, 0.25f), "event volume 0.5 -> 4095");
    check_int(block[0], 4095, "4095 literal");
    // event volume clamped to 4.0: master 0.25 * 4.0 = 1.0 -> 16383 (0.5 * 32767 truncated)
    player.set_volume(0.25f);
    check(player.play("tone.wav", tone, 10.0f, true, 0.0f), "play with event volume 10 (clamped to 4)");
    player.render_pcm(block.data(), 512);
    check_int(block[0], expected_mix(16384, 1.0f), "event volume clamped to 4.0");
    check_int(block[0], 16383, "16383 literal");
    // negative event volume clamped to 0 -> silence while voice still active
    check(player.play("tone.wav", tone, -3.0f, true, 0.0f), "play with negative event volume");
    player.render_pcm(block.data(), 512);
    check(all_zero(block), "negative event volume clamps to silence");
    check_int(player.active_voice_count(), 1, "zero-gain loop voice still active");

    // hard clipping: full-scale source * gain 4 with master 1.0 -> +/-32767/-32768
    player.set_volume(1.0f);
    const Bytes full = make_wav_pcm16({32767, -32768}, 44100, 1);
    check(player.play("full.wav", full, 4.0f, true, 0.0f), "play full-scale clip test");
    std::vector<std::int16_t> two(4);
    player.render_pcm(two.data(), 2);
    check_int(two[0], 32767, "clip positive L");
    check_int(two[1], 32767, "clip positive R");
    check_int(two[2], -32768, "clip negative L");
    check_int(two[3], -32768, "clip negative R");

    // stereo: channels independent
    player.set_volume(0.5f);
    check(player.play("stereo.wav", stereo, 1.0f, false, 0.0f), "play stereo WAV");
    player.render_pcm(two.data(), 2);
    check_int(two[0], expected_mix(16384, 0.5f), "stereo L");
    check_int(two[1], expected_mix(-16384, 0.5f), "stereo R");
    check_int(two[2], expected_mix(16384, 0.5f), "stereo L frame 2");
    check_int(two[3], expected_mix(-16384, 0.5f), "stereo R frame 2");
    player.render_pcm(two.data(), 2); // next frame attempt sees pos == nFrames -> voice done
    check_int(player.active_voice_count(), 0, "2-frame one-shot finished on the following frame (done semantics)");

    // loops wrap the pattern (4-frame loop over 512 output frames)
    player.set_volume(0.5f);
    check(player.play("pattern.wav", pattern, 1.0f, true, 0.0f), "play 4-frame loop pattern");
    player.render_pcm(block.data(), 512);
    const std::int16_t src_pat[4] = {1000, 2000, -1000, -2000};
    bool loop_ok = true;
    for (int f = 0; f < 512; ++f) {
        const int want = expected_mix(src_pat[f & 3], 0.5f);
        if (block[2 * f] != want || block[2 * f + 1] != want) {
            loop_ok = false;
            std::printf("  [loop mismatch] f=%d got %d/%d want %d\n", f, block[2 * f], block[2 * f + 1], want);
            break;
        }
    }
    check(loop_ok, "loop wraps 4-frame pattern across the whole 512-frame block");
    check_int(player.active_voice_count(), 1, "loop voice stays active");
    player.stop_voices();

    // one-shot finishes mid-block; subsequent output is silence
    player.set_volume(0.5f);
    check(player.play("oneshot.wav", make_tone_wav(16384, 700), 1.0f, false, 0.0f), "play 700-frame one-shot");
    player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 1, "one-shot still active after 512 of 700 frames");
    std::vector<std::int16_t> second(512 * 2);
    player.render_pcm(second.data(), 512);
    check_int(player.active_voice_count(), 0, "one-shot done during second block (700 < 1024)");
    check(second[2 * 187] != 0, "last one-shot frame (index 699-512=187) still audible");
    check_int(second[2 * 188], 0, "frame 188 of second block is silence (one-shot ended)");
    player.render_pcm(block.data(), 512);
    check(all_zero(block), "silence after voices finished");

    // resampling 48000 -> 44100
    player.set_volume(1.0f);
    const Bytes tone48 = make_tone_wav(16384, 48000, 48000);
    check(player.play("resample48.wav", tone48, 1.0f, false, 0.0f), "play 48k one-shot");
    for (int b = 0; b < 86; ++b) {
        player.render_pcm(block.data(), 512);
    }
    check_int(player.active_voice_count(), 1, "48k voice still active after 86 blocks (44032 output frames)");
    check_int(block[0], expected_mix(16384, 1.0f), "resampled constant tone stays at full amplitude");
    player.render_pcm(block.data(), 512); // block 87: frame 44100 >= 48000/step -> done
    check_int(player.active_voice_count(), 0, "48k voice done in block 87 (44100 output frames = 48000/1.0884)");

    // fade on action change: loop voice with fadeSec 0.1 -> 9 blocks (first at full gain)
    player.set_volume(0.5f);
    const Bytes longTone = make_tone_wav(16384, 60000);
    check(player.play("fade.wav", longTone, 1.0f, true, 0.1f), "play loop with fade-on-change 0.1 s");
    player.action_changed(); // triggers fading
    check_int(player.active_voice_count(), 1, "voice active (fading) immediately after action_changed");
    int prev = 1 << 30;
    bool monotonic = true;
    for (int b = 1; b <= 8; ++b) {
        player.render_pcm(block.data(), 512);
        const float fadeElapsed = static_cast<float>(b - 1) * (512.0f / 44100.0f);
        const float fadeGain = std::max(0.0f, 1.0f - fadeElapsed / 0.1f);
        const int want = expected_mix(16384, 0.5f * 1.0f * fadeGain);
        if (std::abs(block[0] - want) > 1) {
            std::printf("  [fade mismatch] block %d got %d want %d (gain %.4f)\n", b, block[0], want, fadeGain);
            monotonic = false;
        }
        if (block[0] > prev) monotonic = false;
        prev = block[0];
        check_int(player.active_voice_count(), 1, "fade voice active after block " + std::to_string(b));
    }
    check(monotonic, "fade amplitudes match block-wise linear fade and are non-increasing");
    player.render_pcm(block.data(), 512); // block 9 -> fadeElapsed 0.1045 >= 0.1 -> done
    check_int(player.active_voice_count(), 0, "fade voice done after 9 blocks (0.1 s)");

    // fadeOnChangeSec clamp to minimum 0.05 s: 0.01 -> done after 5 blocks
    check(player.play("fade_min.wav", longTone, 1.0f, true, 0.01f), "play loop with fade 0.01 s");
    player.action_changed();
    for (int b = 0; b < 4; ++b) player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 1, "fade clamped to 0.05 s: still active after 4 blocks");
    player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 0, "fade clamped to 0.05 s: done after 5 blocks");

    // one-shot 3D (loop=false, fadeSec=0) is NOT faded by action_changed
    check(player.play("oneshot_keep.wav", longTone, 1.0f, false, 0.0f), "play non-loop voice without fade");
    player.action_changed();
    for (int b = 0; b < 3; ++b) player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 1, "non-loop fade=0 voice not stopped by action_changed");
    check(std::abs(block[0] - expected_mix(16384, 0.5f)) <= 1, "non-loop fade=0 voice keeps full amplitude");
    // non-loop voice WITH fadeOnChangeSec > 0 fades (even if not looping)
    check(player.play("oneshot_fade.wav", longTone, 1.0f, false, 0.1f), "play non-loop voice with fade 0.1 s");
    player.action_changed();
    for (int b = 0; b < 8; ++b) player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 1, "non-loop fade-on-change voice still active after 8 blocks");
    player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 0, "non-loop fade-on-change voice done after 9 blocks");

    // overlapping voices: two different files mixed additively
    player.set_volume(0.5f);
    const Bytes longA = make_tone_wav(16384, 1000);
    const Bytes longB = make_tone_wav(8192, 1000);
    player.preload_sync("ov_a.wav", longA);
    player.preload_sync("ov_b.wav", longB);
    player.play_event("ov_a.wav", longA, 11, 1.0f, false, 0.0f, false, false);
    player.play_event("ov_b.wav", longB, 12, 1.0f, false, 0.0f, false, false);
    check_int(player.active_voice_count(), 2, "two overlapping voices active");
    player.render_pcm(block.data(), 512);
    {
        const float mix = (16384.0f / 32768.0f + 8192.0f / 32768.0f) * 0.5f;
        const int want = static_cast<int>(mix * 32767.0f);
        check_int(block[0], want, "overlapping voices sum (0.75 * 0.5 * 32767 = 12287)");
        check_int(block[0], 12287, "12287 literal");
    }
    check_int(player.active_voice_count(), 2, "both voices active after first block");
    player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 0, "both 1000-frame voices done in second block");
    player.render_pcm(block.data(), 512);
    check(all_zero(block), "silence after overlapping one-shots");

    // stop_voices clears immediately; next render silent; cache kept
    player.set_volume(1.0f);
    check(player.play("keep.wav", tone, 1.0f, true, 0.0f), "play loop before stop_voices");
    player.stop_voices();
    check_int(player.active_voice_count(), 0, "stop_voices clears active voices");
    check(player.current_name().empty(), "stop_voices clears current_name");
    player.render_pcm(block.data(), 512);
    check(all_zero(block), "output silent after stop_voices");
    check(player.is_decoded("keep.wav"), "stop_voices keeps decode cache");
    check(player.play("keep.wav", Bytes{}, 1.0f, true, 0.0f) == false, "play with empty data returns false");
    check_int(player.active_voice_count(), 0, "empty data does not create a voice");

    // stop(): clears voices, can play again afterwards
    check(player.play("keep.wav", tone, 1.0f, true, 0.0f), "play from cache after stop_voices");
    player.stop();
    check_int(player.active_voice_count(), 0, "stop() clears voices");
    player.render_pcm(block.data(), 512);
    check(all_zero(block), "silence after stop()");
    check(player.is_decoded("keep.wav"), "stop() keeps decode cache");
    check(player.play("keep.wav", tone, 1.0f, true, 0.0f), "play after stop() works again");
    check_int(player.active_voice_count(), 1, "voice active after re-play");
    player.stop_voices();

    // preload async / sync / failure
    player.preload("async.wav", tone);
    check(player.wait_decoded("async.wav", 5000), "async preload decodes");
    check(player.is_decoded("async.wav"), "is_decoded after async preload");
    check(player.wait_decoded("never_requested.wav", 0) == false, "wait_decoded on unknown key returns false immediately");
    std::string err;
    check(player.preload_sync("sync.wav", tone, &err), "preload_sync succeeds");
    check(player.is_decoded("sync.wav"), "is_decoded after preload_sync");
    check(!player.preload_sync("broken.ogg", Bytes{'O', 'g', 'g', 'S', 1, 2, 3, 4}, &err) && !err.empty(),
          "preload_sync failure reports error");
    check(!player.is_decoded("broken.ogg"), "failed preload not cached");
    check(player.wait_decoded("broken.ogg", 10) == false, "wait_decoded false after failed preload");

    // play_event cache miss: voice appears when the async decode completes
    player.play_event("pending.wav", tone, 1, 1.0f, true, 0.0f, false, false);
    check(player.wait_decoded("pending.wav", 5000), "pending play_event decodes");
    check_int(player.active_voice_count(), 1, "pending play_event voice added when decode completes");
    player.stop_voices();
    player.play_event("broken2.ogg", Bytes{'O', 'g', 'g', 'S', 9, 9, 9, 9, 9}, 1, 1.0f, true, 0.0f, false, false);
    check(player.wait_decoded("broken2.ogg", 2000) == false, "failed play_event decode");
    check_int(player.active_voice_count(), 0, "failed play_event adds no voice");

    // ---- voice / dedup rules ----
    const Bytes vlong = make_tone_wav(16384, 1000);
    player.preload_sync("v1.wav", vlong);
    player.preload_sync("v2.wav", vlong);
    player.preload_sync("v3.wav", vlong);
    player.preload_sync("v4.wav", vlong);
    player.play_event("v1.wav", vlong, 101, 1.0f, false, 0.0f, true, false); // low-priority voice
    check_int(player.active_voice_count(), 1, "voice low-priority starts when no voice active");
    check_str(player.current_name(), "v1.wav", "current_name v1");
    player.play_event("v2.wav", vlong, 102, 1.0f, false, 0.0f, true, false); // low priority while active -> skipped
    check_int(player.active_voice_count(), 1, "low-priority voice skipped while another voice is active");
    check_str(player.current_name(), "v1.wav", "current_name still v1 after skipped voice");
    player.play_event("v3.wav", vlong, 103, 1.0f, false, 0.0f, true, true); // high priority -> cuts v1
    check_int(player.active_voice_count(), 1, "high-priority voice cuts active voice");
    check_str(player.current_name(), "v3.wav", "current_name v3 after high-priority cut");
    player.play_event("v4.wav", vlong, 104, 1.0f, false, 0.0f, false, false); // 3D voice allowed alongside
    check_int(player.active_voice_count(), 2, "3D SFX plays alongside a VOICE slot");
    player.render_pcm(block.data(), 512);
    player.render_pcm(block.data(), 512);
    check_int(player.active_voice_count(), 0, "voice + 3D one-shots finish after 2 blocks");
    player.play_event("v2.wav", vlong, 102, 1.0f, false, 0.0f, true, false);
    check_int(player.active_voice_count(), 1, "low-priority voice plays again after previous finished");
    player.stop_voices();

    // loop dedup by signal id; two different signal ids of the same file both run
    const Bytes vloop = make_tone_wav(8192, 4000);
    player.preload_sync("l1.wav", vloop);
    player.play_event("l1.wav", vloop, 201, 1.0f, true, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "loop voice starts");
    player.play_event("l1.wav", vloop, 201, 1.0f, true, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "loop retrigger with same signal id suppressed");
    player.play_event("l1.wav", vloop, 202, 1.0f, true, 0.0f, false, false);
    check_int(player.active_voice_count(), 2, "same loop file with a different signal id plays (dedup by signalId)");
    player.stop_voices();

    // signal_id == 0 -> filename-keyed loop dedup
    player.play_event("l1.wav", vloop, 1.0f, true, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "loop with signalId 0 starts");
    player.play_event("l1.wav", vloop, 1.0f, true, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "loop with signalId 0 deduped by filename");
    player.preload_sync("l2.wav", vloop);
    player.play_event("l2.wav", vloop, 1.0f, true, 0.0f, false, false);
    check_int(player.active_voice_count(), 2, "loop with different filename and signalId 0 also plays");
    player.stop_voices();

    // non-loop 3D retrigger cuts same signal id; different signal id coexists
    const Bytes vcut = make_tone_wav(16384, 4000);
    player.preload_sync("cut.wav", vcut);
    player.play_event("cut.wav", vcut, 301, 1.0f, false, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "non-loop 3D starts");
    player.play_event("cut.wav", vcut, 301, 1.0f, false, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "non-loop 3D retrigger with same signal id cuts the old instance");
    player.play_event("cut.wav", vcut, 302, 1.0f, false, 0.0f, false, false);
    check_int(player.active_voice_count(), 2, "non-loop 3D from a different signal id does not cut (same filename)");
    player.stop_voices();
    player.play_event("cut.wav", vcut, 1.0f, false, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "non-loop 3D signalId 0 starts");
    player.play_event("cut.wav", vcut, 1.0f, false, 0.0f, false, false);
    check_int(player.active_voice_count(), 1, "non-loop 3D signalId 0 retrigger cuts by filename");
    // different filename, signalId 0 -> both play
    player.preload_sync("cut2.wav", vcut);
    player.play_event("cut2.wav", vcut, 1.0f, false, 0.0f, false, false);
    check_int(player.active_voice_count(), 2, "non-loop 3D signalId 0 different filename coexists");
    player.stop_voices();

    // norm_audio_key
    check_str(norm_audio_key("  Dir/Sub\\File.WAV  "), "file.wav", "norm_audio_key trims, converts separators, lowercases, basename");
    check_str(norm_audio_key("a\\b/c.ogg"), "c.ogg", "norm_audio_key mixed separators");
    check_str(norm_audio_key(""), "", "norm_audio_key empty");

    player.shutdown();
    check_int(player.active_voice_count(), 0, "shutdown clears voices");

    // 64 MiB decode cache cap (MAX_CACHE_BYTES): big MP3 fits, adding big OGG clears cache.
    const fs::path samples = env_path("DNT_AUDIO_SAMPLES", L"J:\\Temp\\opencode\\dn_fixtures\\audio_samples");
    Bytes big_mp3, big_ogg;
    if (read_file(samples / "dn_bgm_202009_neo_sainthaven.ogg", big_mp3) &&
        read_file(samples / "dn_bgm_sandhill_xmas_town.ogg", big_ogg)) {
        AudioPlayer cp(AudioPlayer::OutputMode::Offline);
        check(cp.preload_sync("big_mp3.ogg", big_mp3), "cache cap: preload 66.6 MB MP3");
        check(cp.is_decoded("big_mp3.ogg"), "cache cap: MP3 under 64 MiB is cached");
        check(cp.preload_sync("big_ogg.ogg", big_ogg), "cache cap: preload 58.3 MB OGG");
        check(cp.is_decoded("big_ogg.ogg"), "cache cap: new entry cached");
        check(!cp.is_decoded("big_mp3.ogg"), "cache cap: exceeding 64 MiB cleared the older cache entry");
        cp.shutdown();
    }
}

// =============================================================================================
// 7. ACT signal-11 extraction + scheduler
// =============================================================================================
static void testExtractionSynthetic()
{
    section("7a. ACT signal-11 extraction (synthetic)");
    {
        ActSignal s0 = make_sig11(4, 5, "v.ogg", 1.0f, 100, 1, 1, 1, 0, 0.0f, 5);
        ActSignal non_sound;
        non_sound.signal_index = 4;
        non_sound.start_frame = 0;
        non_sound.end_frame = 1;
        ActSignal s1 = make_sig11(4, 5, "ignored_damage.ogg"); // index 1 is not signal 11 -> not extracted
        s1.signal_index = 4;
        ActSignal s2 = make_sig11(1, 2, "impact.ogg", 0.5f, 100, 0, 1, 0, 0, 0.0f, 7);
        ActSignal s3 = make_sig11(5, 5, "zero.ogg");             // end <= start -> dropped
        ActSignal s4 = make_sig11(6, 7, "never.ogg", 1, 0);      // nRandom 0 -> dropped
        ActSignal s5 = make_sig11(7, 8, "neg.ogg", 1, -5);       // nRandom < 0 -> dropped
        ActSignal s6 = make_sig11(8, 9, "   ");                  // blank name -> dropped
        ActSignal s7 = make_sig11(9, 10, "", 1, 100, 0, 0, 0, 0, 0, 0, false); // no string table -> dropped
        ActSignal s8 = make_sig11(2, 3, "nan.ogg", std::numeric_limits<float>::quiet_NaN(), 250);
        ActSignal s9 = make_sig11(3, 4, std::string("loud.wav\0junk", 13), 9.0f, 100, 0, 0, 0, 0,
                                  std::numeric_limits<float>::quiet_NaN());
        ActSignal s10 = make_sig11(3, 4, "fade.ogg", -1.0f, 50, 0, 0, 0, 1, 0.75f, 9);
        ActAction action = make_action("Synth", {s0, non_sound, s1, s2, s3, s4, s5, s6, s7, s8, s9, s10}, 100);

        std::vector<ActSoundEvent> ev = extract_sound_events(action, 10);
        check_int(static_cast<long long>(ev.size()), 5, "kept 5 of 12 signals (drops non-11, end<=start, prob<=0, blank, no-string)");
        if (ev.size() == 5) {
            check_int(ev[0].start_frame, 4, "ev0 start");
            check_int(ev[0].end_frame, 5, "ev0 end");
            check_int(ev[0].order, 5, "ev0 order");
            check_int(ev[0].signal_id, 10, "ev0 signal id starts at first_signal_id");
            check_int(ev[0].signal_index, 0, "ev0 signal_index within action");
            check_str(ev[0].file, "v.ogg", "ev0 file");
            check(ev[0].is_voice && ev[0].use_random && ev[0].high_priority && !ev[0].loop, "ev0 flags (voice/random/high)");
            check_near(ev[0].volume, 1.0, 1e-6, "ev0 volume");
            check_near(ev[0].max_distance, 1200.0, 1e-3, "ev0 max_distance f2");
            check_near(ev[0].min_ratio, 0.5, 1e-6, "ev0 min_ratio f3");

            check_str(ev[1].file, "impact.ogg", "ev1 file");
            check_int(ev[1].start_frame, 1, "ev1 start");
            check_int(ev[1].signal_index, 3, "ev1 signal_index (raw signals[] index 3)");
            check_near(ev[1].volume, 0.5, 1e-6, "ev1 volume 0.5");
            check(ev[1].use_random && !ev[1].is_voice && !ev[1].high_priority, "ev1 flags");
            check_int(ev[1].probability, 100, "ev1 probability 100");

            check_str(ev[2].file, "nan.ogg", "ev2 file");
            check_near(ev[2].volume, 1.0, 1e-6, "NaN volume -> 1.0");
            check_int(ev[2].probability, 100, "probability 250 clamped to 100");
            check_int(ev[2].start_frame, 2, "ev2 start");

            // reference: file.replace("\0", "").trim() removes embedded NULs by concatenation ("loud.wav" + "junk").
            check_str(ev[3].file, "loud.wavjunk", "NULs removed (concatenated) like replace(\"\\0\", \"\")");
            check_near(ev[3].volume, 4.0, 1e-6, "volume 9.0 capped at 4.0");
            check_near(ev[3].fade_sec, 0.0, 1e-7, "NaN fade -> 0");
            check_int(ev[3].signal_id, 10 + 3, "ev3 signal id");

            check_str(ev[4].file, "fade.ogg", "ev4 file");
            check_near(ev[4].volume, 1.0, 1e-6, "negative volume -> 1.0");
            check_near(ev[4].fade_sec, 0.75, 1e-6, "fade_sec 0.75");
            check_int(ev[4].probability, 50, "probability 50");
            check(ev[4].loop && !ev[4].is_voice && !ev[4].high_priority, "ev4 loop flag");
            check_int(ev[4].order, 9, "ev4 order");
            check_int(ev[4].signal_id, 10 + 4, "ev4 signal id increments in raw order");
        }

        // Multi-action extraction: stable sort by start_frame, unique ids in raw order (action order).
        ActAction A = make_action("A", {make_sig11(3, 4, "a3.ogg"), make_sig11(1, 2, "a1.ogg")}, 10);
        ActAction B = make_action("B", {make_sig11(2, 3, "b2.ogg"), make_sig11(1, 2, "b1.ogg"), make_sig11(3, 4, "b3.ogg")}, 10);
        std::vector<ActSoundEvent> multi = extract_sound_events({&A, nullptr, &B});
        check_int(static_cast<long long>(multi.size()), 5, "multi-action event count (null action skipped)");
        if (multi.size() == 5) {
            const char* want_order[5] = {"a1.ogg", "b1.ogg", "b2.ogg", "a3.ogg", "b3.ogg"};
            const int want_id[5] = {2, 4, 3, 1, 5};
            for (int i = 0; i < 5; ++i) {
                check_str(multi[static_cast<std::size_t>(i)].file, want_order[i], "stable sort order " + std::to_string(i));
                check_int(multi[static_cast<std::size_t>(i)].signal_id, want_id[i], "signal id " + std::to_string(i));
            }
            std::set<int> ids;
            for (const ActSoundEvent& e : multi) ids.insert(e.signal_id);
            check_int(static_cast<long long>(ids.size()), 5, "all signal ids unique");
        }
    }
    {
        // resolve_sound_variants (free function): _a/_b/_c probing, only existing variants kept.
        auto provider = [](const std::string& f) -> Bytes {
            if (f == "snd_a.ogg" || f == "snd_c.ogg" || f == "base_b.wav" || f == "plain.ogg") return Bytes{1, 2, 3};
            return {};
        };
        std::vector<std::string> v = resolve_sound_variants("snd_a.ogg", provider);
        check(v == std::vector<std::string>({"snd_a.ogg", "snd_c.ogg"}), "variants: existing _a/_c found, missing _b skipped (_b before _c order)");
        std::vector<std::string> v2 = resolve_sound_variants("base_b.wav", provider);
        check(v2 == std::vector<std::string>({"base_b.wav"}), "variants: base_b.wav resolves {base_b.wav}");
        std::vector<std::string> v3 = resolve_sound_variants("plain.ogg", provider);
        check(v3.empty(), "variants: stem without _a/_b/_c -> empty");
        std::vector<std::string> v4 = resolve_sound_variants("none_a.ogg", provider);
        check(v4.empty(), "variants: none exist -> empty");
    }
}

static Bytes make_provider_tone(std::int16_t value, std::size_t frames = 2000)
{
    return make_tone_wav(value, frames);
}

static void testSchedulerVirtualTimings()
{
    section("7b. scheduler virtual clock: OverLine-style timings (frames 1/2/4 at 60 fps)");
    std::map<std::string, Bytes> assets;
    assets["impact.ogg"] = make_provider_tone(16384, 2000);
    assets["grenade.ogg"] = make_provider_tone(8192, 2000);
    assets["voc.ogg"] = make_provider_tone(4096, 2000);
    int provider_calls = 0;
    AssetProvider provider = [&](const std::string& f) {
        ++provider_calls;
        const auto it = assets.find(f);
        return it == assets.end() ? Bytes{} : it->second;
    };
    ActAction landing = make_action("TestLanding",
                                    {make_sig11(4, 5, "voc.ogg", 1.0f, 100, 1, 0, 1, 0, 0.0f, 5),
                                     make_sig11(1, 2, "impact.ogg", 1.0f, 100, 0, 0, 0, 0, 0.0f, 7),
                                     make_sig11(2, 3, "grenade.ogg", 0.804f, 100, 0, 0, 0, 0, 0.0f, 8)},
                                    95);

    AudioPlayer player(AudioPlayer::OutputMode::Offline);
    ActAudioScheduler sched(player);
    sched.set_virtual_clock(true);
    sched.set_rng_seed(12345);
    sched.configure(landing, provider);
    check_int(provider_calls, 3, "provider called once per asset during configure");
    std::vector<ActSoundEvent> ev = sched.events();
    check_int(static_cast<long long>(ev.size()), 3, "3 events configured");
    if (ev.size() == 3) {
        check_int(ev[0].start_frame, 1, "sorted ev0 start 1");
        check_int(ev[1].start_frame, 2, "sorted ev1 start 2");
        check_int(ev[2].start_frame, 4, "sorted ev2 start 4");
        check_str(ev[0].file, "impact.ogg", "ev0 impact.ogg");
        check_str(ev[1].file, "grenade.ogg", "ev1 grenade.ogg");
        check_str(ev[2].file, "voc.ogg", "ev2 voc.ogg");
        check_near(ev[0].volume, 1.0, 1e-6, "ev0 volume 1.0");
        check_near(ev[1].volume, 0.804, 1e-6, "ev1 volume 0.804");
        check(ev[2].is_voice && ev[2].high_priority && !ev[0].is_voice && !ev[1].is_voice, "voice flags");
    }
    check(sched.has_asset("impact.ogg") && sched.has_asset("grenade.ogg") && sched.has_asset("voc.ogg"), "has_asset true");
    check(!sched.has_asset("missing.ogg"), "has_asset false for missing");

    sched.start(0.0f, 95, 1.0f);
    check(sched.playing() && !sched.reverse(), "playing forward");
    check_int(sched.pending_count(), 3, "3 triggers pending");

    sched.advance(0.016);
    check_int(static_cast<long long>(sched.triggers().size()), 0, "t=0.016: frame 1 (0.016667) not yet due");
    sched.advance(0.001); // t = 0.017
    std::vector<SoundTrigger> tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 1, "t=0.017: frame 1 fired");
    if (!tr.empty()) {
        check_int(tr[0].start_frame, 1, "trigger 0 start frame 1");
        check_str(tr[0].file, "impact.ogg", "trigger 0 file");
        check_near(tr[0].actual_sec, 1.0 / 60.0, 1e-9, "frame 1 actual = 0.016667 s");
        check_near(tr[0].expected_sec, 1.0 / 60.0, 1e-12, "frame 1 expected = 0.016667 s");
    }
    sched.advance(0.016); // t = 0.033
    check_int(static_cast<long long>(sched.triggers().size()), 1, "t=0.033: frame 2 (0.033333) not yet due");
    sched.advance(0.001); // t = 0.034
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 2, "t=0.034: frame 2 fired");
    sched.advance(0.03); // t = 0.064
    check_int(static_cast<long long>(sched.triggers().size()), 2, "t=0.064: frame 4 (0.066667) not yet due");
    sched.advance(0.004); // t = 0.068
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 3, "t=0.068: frame 4 fired");
    if (tr.size() == 3) {
        check_near(tr[1].actual_sec, 2.0 / 60.0, 1e-9, "frame 2 actual = 0.033333 s");
        check_near(tr[2].actual_sec, 4.0 / 60.0, 1e-9, "frame 4 actual = 0.066667 s");
        check_near(tr[2].expected_sec, 4.0 / 60.0, 1e-12, "frame 4 expected = 0.066667 s");
        check_str(tr[1].file, "grenade.ogg", "trigger 1 file");
        check_str(tr[2].file, "voc.ogg", "trigger 2 file");
        check(tr[2].is_voice && !tr[1].is_voice, "trigger voice flags");
        check_near(tr[1].volume, 0.804, 1e-6, "trigger 1 volume");
    }
    check_int(sched.pending_count(), 0, "no pending triggers after all fired");
    check_near(sched.virtual_time(), 0.068, 1e-12, "virtual_time 0.068");

    // voices decoded asynchronously; all three become active.
    check(player.wait_decoded("impact.ogg", 3000), "impact decoded");
    check(player.wait_decoded("grenade.ogg", 3000), "grenade decoded");
    check(player.wait_decoded("voc.ogg", 3000), "voc decoded");
    check(sched.is_asset_decoded("impact.ogg"), "is_asset_decoded true");
    check(!sched.is_asset_decoded("missing.ogg"), "is_asset_decoded false for missing");
    check_int(player.active_voice_count(), 3, "3 overlapping voices active (2 SFX + 1 VOICE)");
    std::vector<std::int16_t> block(512 * 2);
    player.render_pcm(block.data(), 512);
    bool any = false;
    for (std::int16_t s : block) {
        if (s != 0) any = true;
    }
    check(any, "mixed output non-silent");
    check(block[0] == block[1], "mono sources -> L == R");
    sched.shutdown();
    player.shutdown();
}

static void testSchedulerTransport()
{
    section("7c. scheduler transport: pause/seek/reverse/speed/loop wrap/cancel re-arm rules");
    std::map<std::string, Bytes> assets;
    assets["start.ogg"] = make_provider_tone(16384, 4000);
    assets["bed.ogg"] = make_provider_tone(8192, 60000);
    assets["hit.ogg"] = make_provider_tone(4096, 4000);
    AssetProvider provider = [&](const std::string& f) {
        const auto it = assets.find(f);
        return it == assets.end() ? Bytes{} : it->second;
    };
    // Raw signal order deliberately unsorted (frame 5, 0, 3).
    ActAction action = make_action("Transport",
                                   {make_sig11(5, 6, "hit.ogg", 1.0f, 100, 0, 0, 0, 0, 0.0f, 1),
                                    make_sig11(0, 1, "start.ogg", 1.0f, 100, 0, 0, 0, 0, 0.0f, 2),
                                    make_sig11(3, 4, "bed.ogg", 1.0f, 100, 0, 0, 0, 1, 0.0f, 3)},
                                   60);
    AudioPlayer player(AudioPlayer::OutputMode::Offline);
    ActAudioScheduler sched(player);
    sched.set_virtual_clock(true);
    sched.set_rng_seed(7);
    sched.configure(action, provider);
    std::vector<ActSoundEvent> ev = sched.events();
    check_int(static_cast<long long>(ev.size()), 3, "3 events");
    if (ev.size() == 3) {
        check_str(ev[0].file, "start.ogg", "sorted first start.ogg (frame 0)");
        check_str(ev[1].file, "bed.ogg", "sorted second bed.ogg (frame 3, loop)");
        check_str(ev[2].file, "hit.ogg", "sorted third hit.ogg (frame 5)");
        check(ev[1].loop && !ev[2].loop, "loop flags");
    }

    // start at frame 0: frame-0 event fires at delay 0, loop at 0.05, hit at 0.08333
    sched.start(0.0f, 60, 1.0f);
    check_int(sched.pending_count(), 3, "start(0): 3 pending");
    sched.advance(0.0);
    std::vector<SoundTrigger> tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 1, "advance(0): frame 0 event fired at delay 0");
    if (!tr.empty()) {
        check_str(tr[0].file, "start.ogg", "frame 0 event is start.ogg");
        check_near(tr[0].actual_sec, 0.0, 1e-12, "frame 0 actual 0.0");
    }
    sched.advance(0.06);
    check_int(static_cast<long long>(sched.triggers().size()), 2, "t=0.06: loop bed fired at 0.05, hit not yet");
    check(player.wait_decoded("start.ogg", 3000) && player.wait_decoded("bed.ogg", 3000), "start/bed decoded");
    check_int(player.active_voice_count(), 2, "2 voices active before pause");

    // pause: cancel + stopVoices
    sched.pause();
    check(!sched.playing() && !sched.reverse(), "pause: not playing");
    check_int(sched.pending_count(), 0, "pause: pending cleared");
    check_int(player.active_voice_count(), 0, "pause: voices stopped");

    // resume mid-action at frame 10: passed one-shots skipped, loop re-armed at delay 0
    sched.start(10.0f, 60, 1.0f);
    check_int(sched.pending_count(), 1, "resume at frame 10: only the loop event re-armed");
    sched.advance(0.0);
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 3, "resume: loop fired at delay 0");
    if (tr.size() >= 3) {
        check_str(tr[2].file, "bed.ogg", "resumed loop is bed.ogg");
        check_near(tr[2].actual_sec, 0.0, 1e-12, "resumed loop actual 0.0");
    }
    sched.advance(0.5);
    check_int(static_cast<long long>(sched.triggers().size()), 3, "resume at frame 10: passed one-shots never replay");
    check_int(player.active_voice_count(), 1, "only the loop voice active after resume");

    // seek(0) while playing: stopVoices + reschedule(false) from frame 0 -> all three events
    sched.seek(0.0f);
    check_int(player.active_voice_count(), 0, "seek stops voices");
    check_int(sched.pending_count(), 3, "seek(0): 3 events scheduled");
    sched.advance(0.1);
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 6, "seek(0): start, bed, hit fired");
    if (tr.size() == 6) {
        check_str(tr[3].file, "start.ogg", "seek(0) trigger 0 start.ogg");
        check_near(tr[3].actual_sec, 0.0, 1e-12, "seek(0) start actual 0");
        check_str(tr[4].file, "bed.ogg", "seek(0) trigger 1 bed.ogg");
        check_near(tr[4].actual_sec, 0.05, 1e-12, "seek(0) bed actual 0.05");
        check_str(tr[5].file, "hit.ogg", "seek(0) trigger 2 hit.ogg");
        check_near(tr[5].actual_sec, 5.0 / 60.0, 1e-12, "seek(0) hit actual 0.083333");
    }
    check(player.wait_decoded("hit.ogg", 3000), "hit decoded");
    check_int(player.active_voice_count(), 3, "seek(0): 3 voices active");

    // seek(4) while playing: start skipped, loop bed re-armed at 0, hit at (5-4)/60
    sched.seek(4.0f);
    check_int(sched.pending_count(), 2, "seek(4): loop + hit scheduled");
    check_int(player.active_voice_count(), 0, "seek(4): voices stopped");
    sched.advance(0.0);
    sched.advance(0.02);
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 8, "seek(4): bed + hit fired");
    if (tr.size() == 8) {
        check_str(tr[6].file, "bed.ogg", "seek(4) bed first");
        check_near(tr[6].actual_sec, 0.0, 1e-12, "seek(4) bed at delay 0");
        check_str(tr[7].file, "hit.ogg", "seek(4) hit second");
        check_near(tr[7].actual_sec, 1.0 / 60.0, 1e-12, "seek(4) hit at 1/60 s");
    }

    // cancel: pending dropped, nothing fires afterwards
    sched.seek(0.0f);
    check(sched.pending_count() > 0, "pending before cancel");
    sched.cancel();
    check_int(sched.pending_count(), 0, "cancel clears pending");
    sched.advance(1.0);
    check_int(static_cast<long long>(sched.triggers().size()), 8, "cancelled triggers never fire");

    // reverse: silent, voices stopped, no pending
    sched.set_reverse(true, 0.0f, 60, 1.0f);
    check(sched.playing() && sched.reverse(), "reverse state set");
    check_int(sched.pending_count(), 0, "reverse: nothing scheduled");
    check_int(player.active_voice_count(), 0, "reverse: voices stopped");
    sched.advance(1.0);
    check_int(static_cast<long long>(sched.triggers().size()), 8, "reverse playback is silent");

    // reverse -> forward from frame 2: start(0) skipped; bed(3) is still ahead -> (3-2)/60;
    // hit(5) -> (5-2)/60 (reference: upcoming events use startFrame - currentFrame; loop delay 0 only
    // applies to events already behind the playhead).
    sched.set_reverse(false, 2.0f, 60, 1.0f);
    check(sched.playing() && !sched.reverse(), "forward again");
    check_int(sched.pending_count(), 2, "reverse->forward at frame 2: bed + hit");
    sched.advance(0.05);
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 10, "reverse->forward: bed + hit fired");
    if (tr.size() == 10) {
        check_str(tr[8].file, "bed.ogg", "r->f bed");
        check_near(tr[8].actual_sec, 1.0 / 60.0, 1e-12, "r->f bed at 1/60 s (frame 3 is ahead of frame 2)");
        check_str(tr[9].file, "hit.ogg", "r->f hit");
        check_near(tr[9].actual_sec, 3.0 / 60.0, 1e-12, "r->f hit at 3/60 s");
    }

    // speed change to 2x at frame 0: reschedule(false) with delay = start/(60*2)
    sched.set_speed(2.0f, 0.0f);
    check_near(sched.speed(), 2.0, 1e-6, "speed 2.0");
    check_int(sched.pending_count(), 3, "speed change: 3 events rescheduled");
    sched.advance(0.0);
    sched.advance(0.03);
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 12, "2x: start at 0, bed at 3/120 s");
    if (tr.size() == 12) {
        check_near(tr[10].actual_sec, 0.0, 1e-12, "2x start at 0");
        check_str(tr[11].file, "bed.ogg", "2x bed");
        check_near(tr[11].actual_sec, 3.0 / 120.0, 1e-12, "2x bed at 0.025 s");
        check_near(tr[11].expected_sec, 3.0 / 120.0, 1e-12, "2x bed expected 0.025 s");
    }
    sched.advance(0.02);
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 13, "2x: hit at 5/120 s");
    if (tr.size() == 13) {
        check_str(tr[12].file, "hit.ogg", "2x hit");
        check_near(tr[12].actual_sec, 5.0 / 120.0, 1e-12, "2x hit at 0.041667 s");
    }

    // forward loop wrap: fresh cycle re-arms everything (even passed events) at delay 0 / future
    sched.on_loop_wrap();
    check_near(sched.current_frame(), 0.0, 1e-7, "loop wrap sets current frame 0");
    check_int(sched.pending_count(), 3, "loop wrap re-arms all 3 events");
    sched.advance(0.05);
    tr = sched.triggers();
    check_int(static_cast<long long>(tr.size()), 16, "loop wrap cycle fired 3 events");
    if (tr.size() == 16) {
        check_str(tr[13].file, "start.ogg", "wrap start.ogg at 0");
        check_near(tr[13].actual_sec, 0.0, 1e-12, "wrap start actual 0");
        check_near(tr[14].actual_sec, 3.0 / 120.0, 1e-12, "wrap bed actual 0.025 (2x)");
        check_near(tr[15].actual_sec, 5.0 / 120.0, 1e-12, "wrap hit actual 0.041667 (2x)");
    }

    // frame count gate: events with start_frame >= frames are skipped
    sched.set_speed(1.0f, 0.0f);
    sched.start(0.0f, 4, 1.0f);
    check_int(sched.pending_count(), 2, "set_frames/start(0, 4): hit at frame 5 skipped");
    sched.update_frame_position(1.5f, 4);
    check_near(sched.current_frame(), 1.5, 1e-6, "update_frame_position current");
    check_int(sched.frames(), 4, "update_frame_position frames");

    // re-configure while playing uses fresh cycle
    sched.start(0.0f, 60, 1.0f);
    sched.set_rng_seed(99);
    const std::size_t before = sched.triggers().size();
    sched.configure(action, provider);
    check_int(sched.pending_count(), 3, "configure while playing reschedules fresh cycle (3 events)");
    sched.advance(0.0);
    check_int(static_cast<long long>(sched.triggers().size() - before), 1, "fresh cycle: frame-0 event fires at delay 0");

    // clear drops events/assets
    sched.clear();
    check(sched.events().empty(), "clear drops events");
    check(!sched.has_asset("bed.ogg"), "clear drops resolved asset bytes");

    sched.shutdown();
    player.shutdown();
}

static void testSchedulerVariantsProbabilityActionChange()
{
    section("7d. scheduler variants (_a/_b/_c), probability, action-change fade, dedup");
    // ---- variants: resolution + provider caching + deterministic random choice ----
    {
        std::map<std::string, Bytes> assets;
        assets["snd_a.wav"] = make_provider_tone(1000);
        assets["snd_b.wav"] = make_provider_tone(2000);
        assets["snd_c.wav"] = make_provider_tone(3000);
        assets["plain.wav"] = make_provider_tone(4000);
        std::map<std::string, int> calls;
        AssetProvider provider = [&](const std::string& f) {
            ++calls[f];
            const auto it = assets.find(f);
            return it == assets.end() ? Bytes{} : it->second;
        };
        std::vector<ActSignal> sigs;
        for (int i = 1; i <= 9; ++i) sigs.push_back(make_sig11(i, i + 1, "snd_a.wav", 1.0f, 100, 0, 1));
        ActAction va = make_action("Variants", sigs, 20);
        AudioPlayer player(AudioPlayer::OutputMode::Offline);
        ActAudioScheduler sched(player);
        sched.set_virtual_clock(true);
        sched.set_rng_seed(42);
        sched.configure(va, provider);
        std::vector<ActSoundEvent> ev = sched.events();
        check_int(static_cast<long long>(ev.size()), 9, "variant test: 9 events");
        if (!ev.empty()) {
            check(ev[0].variants == std::vector<std::string>({"snd_a.wav", "snd_b.wav", "snd_c.wav"}),
                  "i7 event variants resolved as _a, _b, _c");
        }
        check_int(calls["snd_a.wav"], 1, "snd_a.wav requested once (base + variant probe share the cache)");
        check_int(calls["snd_b.wav"], 1, "snd_b.wav requested once");
        check_int(calls["snd_c.wav"], 1, "snd_c.wav requested once");
        check(sched.has_asset("snd_a.wav") && sched.has_asset("snd_b.wav") && sched.has_asset("snd_c.wav"), "all variants resolved");
        sched.start(0.0f, 20, 1.0f);
        sched.advance(1.0);
        std::vector<SoundTrigger> tr = sched.triggers();
        check_int(static_cast<long long>(tr.size()), 9, "all 9 variant events fired");
        std::set<std::string> distinct;
        bool in_set = true;
        for (const SoundTrigger& t : tr) {
            if (t.file != "snd_a.wav" && t.file != "snd_b.wav" && t.file != "snd_c.wav") in_set = false;
            distinct.insert(t.file);
        }
        check(in_set, "all triggered files are variants of snd_a.wav");
        check(distinct.size() >= 2, "random variant selection used more than one variant");
        std::vector<std::string> seq1;
        for (const SoundTrigger& t : tr) seq1.push_back(t.file);
        sched.shutdown();

        // same seed -> identical variant sequence; different seed -> different sequence
        AudioPlayer player2(AudioPlayer::OutputMode::Offline);
        ActAudioScheduler sched2(player2);
        sched2.set_virtual_clock(true);
        sched2.set_rng_seed(42);
        sched2.configure(va, provider);
        sched2.start(0.0f, 20, 1.0f);
        sched2.advance(1.0);
        std::vector<std::string> seq2;
        for (const SoundTrigger& t : sched2.triggers()) seq2.push_back(t.file);
        check(seq1 == seq2, "same RNG seed reproduces the exact variant sequence");
        sched2.shutdown();
        player2.shutdown();

        AudioPlayer player3(AudioPlayer::OutputMode::Offline);
        ActAudioScheduler sched3(player3);
        sched3.set_virtual_clock(true);
        sched3.set_rng_seed(43);
        sched3.configure(va, provider);
        sched3.start(0.0f, 20, 1.0f);
        sched3.advance(1.0);
        std::vector<std::string> seq3;
        for (const SoundTrigger& t : sched3.triggers()) seq3.push_back(t.file);
        check(seq1 != seq3, "different seed changes the variant sequence");
        sched3.shutdown();
        player3.shutdown();
    }
    // variants only for _a/_b/_c stems; non-variant events have empty variants
    {
        std::map<std::string, Bytes> assets;
        assets["only_a.wav"] = make_provider_tone(1000);
        assets["only_c.wav"] = make_provider_tone(3000);
        assets["plain.wav"] = make_provider_tone(4000);
        std::map<std::string, int> calls;
        AssetProvider provider = [&](const std::string& f) {
            ++calls[f];
            const auto it = assets.find(f);
            return it == assets.end() ? Bytes{} : it->second;
        };
        ActAction a = make_action("V2", {make_sig11(1, 2, "only_a.wav", 1.0f, 100, 0, 1),
                                          make_sig11(2, 3, "plain.wav", 1.0f, 100, 0, 1)}, 10);
        AudioPlayer player(AudioPlayer::OutputMode::Offline);
        ActAudioScheduler sched(player);
        sched.set_virtual_clock(true);
        sched.configure(a, provider);
        std::vector<ActSoundEvent> ev = sched.events();
        check_int(static_cast<long long>(ev.size()), 2, "2 variant events");
        if (ev.size() == 2) {
            check(ev[0].variants == std::vector<std::string>({"only_a.wav", "only_c.wav"}), "only existing variants kept (_a, _c)");
            check(ev[1].variants.empty(), "stem without _a/_b/_c gets no variants (base file played)");
        }
        check_int(calls["only_b.wav"], 1, "missing only_b.wav probed once");
        check_int(calls["plain_b.wav"], 0, "no variant probes for non-_a/_b/_c stems");
        sched.shutdown();
        player.shutdown();
    }
    // ---- probability i5 ----
    {
        auto tone = make_provider_tone(5000);
        AssetProvider provider = [&](const std::string&) { return tone; };
        std::vector<ActSignal> sigs;
        for (int i = 0; i < 64; ++i) sigs.push_back(make_sig11(1, 2, "p.wav", 1.0f, 50, 0, 0, 0, 0, 0.0f, i));
        ActAction half = make_action("Half", sigs, 10);
        std::vector<ActSignal> sigs100;
        for (int i = 0; i < 8; ++i) sigs100.push_back(make_sig11(1, 2, "p.wav", 1.0f, 100, 0, 0, 0, 0, 0.0f, i));
        ActAction always = make_action("Always", sigs100, 10);

        auto run = [&](const ActAction& a, std::uint64_t seed) {
            AudioPlayer player(AudioPlayer::OutputMode::Offline);
            ActAudioScheduler sched(player);
            sched.set_virtual_clock(true);
            sched.set_rng_seed(seed);
            sched.configure(a, provider);
            sched.start(0.0f, 10, 1.0f);
            sched.advance(0.05);
            const std::size_t n = sched.triggers().size();
            sched.shutdown();
            player.shutdown();
            return n;
        };
        const std::size_t n1 = run(half, 777);
        const std::size_t n2 = run(half, 777);
        std::printf("  probability 50%%: %zu/%zu events fired (seed 777)\n", n1, n2);
        check(n1 >= 16 && n1 <= 48, "probability 50: ~half of 64 events fire");
        check_int(static_cast<long long>(n1), static_cast<long long>(n2), "probability 50: same seed is reproducible");
        check_int(static_cast<long long>(run(always, 777)), 8, "probability 100: all 8 events fire");
        // nRandom 0 events are dropped at extraction and never scheduled
        ActAction never = make_action("Never", {make_sig11(1, 2, "p.wav", 1.0f, 0), make_sig11(2, 3, "p.wav", 1.0f, 100)}, 10);
        check_int(static_cast<long long>(extract_sound_events(never).size()), 1, "nRandom==0 dropped by extraction");
        AudioPlayer player(AudioPlayer::OutputMode::Offline);
        ActAudioScheduler sched(player);
        sched.set_virtual_clock(true);
        sched.configure(never, provider);
        sched.start(0.0f, 10, 1.0f);
        check_int(sched.pending_count(), 1, "nRandom==0 event never scheduled");
        sched.advance(1.0);
        check_int(static_cast<long long>(sched.triggers().size()), 1, "only the prob=100 event fires");
        sched.shutdown();
        player.shutdown();
    }
    // ---- action change fade (fadeSec on change) + same action no fade ----
    {
        std::map<std::string, Bytes> assets;
        assets["bedA.ogg"] = make_provider_tone(8192, 60000);
        assets["oneshotFade.ogg"] = make_provider_tone(4096, 60000);
        ActAction A = make_action("ActionA", {make_sig11(1, 2, "bedA.ogg", 1.0f, 100, 0, 0, 0, 1, 0.1f, 1),
                                              make_sig11(2, 3, "oneshotFade.ogg", 1.0f, 100, 0, 0, 0, 0, 0.1f, 2)},
                                  60);
        ActAction B = make_action("ActionB", {}, 60);
        AssetProvider provider = [&](const std::string& f) {
            const auto it = assets.find(f);
            return it == assets.end() ? Bytes{} : it->second;
        };
        AudioPlayer player(AudioPlayer::OutputMode::Offline);
        ActAudioScheduler sched(player);
        sched.set_virtual_clock(true);
        sched.set_rng_seed(5);
        sched.configure(A, provider);
        sched.start(0.0f, 60, 1.0f);
        sched.advance(0.05);
        check_int(static_cast<long long>(sched.triggers().size()), 2, "action A: loop + fade-on-change one-shot fired");
        check(player.wait_decoded("bedA.ogg", 3000) && player.wait_decoded("oneshotFade.ogg", 3000), "action A assets decoded");
        check_int(player.active_voice_count(), 2, "2 voices active in action A");
        std::vector<std::int16_t> block(512 * 2);
        player.set_volume(0.5f);
        player.render_pcm(block.data(), 512);
        const int fullGainSample = expected_mix(8192, 0.5f) + expected_mix(4096, 0.5f); // bed + oneshot (mixed)
        // note: separate voices; sum of truncated per-voice values differs by at most 1 from combined
        check_near(block[0], fullGainSample, 2.0, "before action change: both voices at full gain");

        // switch to action B: configure cancels schedule, calls actionChanged -> both fade (loop + fade>0)
        sched.configure(B, provider);
        check_int(player.active_voice_count(), 2, "action change: voices still active (fading, not cut)");
        int prev = 1 << 30;
        bool decreasing = true;
        for (int b = 0; b < 8; ++b) {
            player.render_pcm(block.data(), 512);
            if (block[0] > prev) decreasing = false;
            prev = block[0];
            check_int(player.active_voice_count(), 2, "fading voices still active before 0.1 s (block " + std::to_string(b) + ")");
        }
        player.render_pcm(block.data(), 512);
        check_int(player.active_voice_count(), 0, "action change: both voices faded out after 9 blocks (0.1 s)");
        check(decreasing && prev > 0 && prev < fullGainSample / 4, "action change fade amplitude decreases towards zero");
        player.render_pcm(block.data(), 512);
        check(all_zero(block), "silence after action-change fade finished");

        // re-configure the same action name: no actionChanged fade
        sched.configure(A, provider);
        sched.start(0.0f, 60, 1.0f);
        sched.advance(0.05);
        check(player.wait_decoded("bedA.ogg", 3000), "bed decoded again (cached)");
        check_int(player.active_voice_count(), 2, "action A voices active again");
        sched.configure(A, provider); // same action key -> no fade
        sched.advance(0.05);          // fresh cycle re-triggers; loop dedup keeps 1 bed, one-shot cut/readded
        player.render_pcm(block.data(), 512);
        const int levelAfterReconfig = block[0];
        check(levelAfterReconfig > 0, "same-action reconfigure keeps output audible");
        for (int b = 0; b < 12; ++b) player.render_pcm(block.data(), 512);
        check(levelAfterReconfig > 0 && block[0] > 0, "same-action reconfigure did not fade the loop bed");
        check(player.active_voice_count() >= 1, "voices still active 12 blocks after same-action reconfigure (no fade)");
        sched.shutdown();
        player.shutdown();
    }
    // ---- dedup by signalId ----
    {
        auto tone = make_provider_tone(16384, 60000);
        AssetProvider provider = [&](const std::string&) { return tone; };
        ActAction a = make_action("Dup", {make_sig11(1, 2, "dup_a.wav", 1.0f, 100, 0, 0, 0, 0, 0.0f, 1),
                                          make_sig11(2, 3, "dup_a.wav", 1.0f, 100, 0, 0, 0, 0, 0.0f, 2),
                                          make_sig11(4, 5, "loopdup.ogg", 1.0f, 100, 0, 0, 0, 1, 0.0f, 3)},
                                  10);
        AudioPlayer player(AudioPlayer::OutputMode::Offline);
        ActAudioScheduler sched(player);
        sched.set_virtual_clock(true);
        sched.set_rng_seed(3);
        sched.configure(a, provider);
        std::vector<ActSoundEvent> ev = sched.events();
        check_int(static_cast<long long>(ev.size()), 3, "3 events (2 same file + 1 loop)");
        if (ev.size() == 3) {
            check(ev[0].signal_id != ev[1].signal_id, "same filename signals get distinct signal ids");
        }
        sched.start(0.0f, 10, 1.0f);
        sched.advance(0.1);
        check_int(static_cast<long long>(sched.triggers().size()), 3, "first cycle: 3 triggers");
        check(player.wait_decoded("dup_a.wav", 3000) && player.wait_decoded("loopdup.ogg", 3000), "dedup assets decoded");
        check_int(player.active_voice_count(), 3, "two same-file SFX + one loop all active (per-signal dedup)");
        // loop wrap re-arms; same signal ids re-trigger: non-loop 3D cuts its own old instance,
        // loop dedup suppresses the second loop voice -> still 3 voices.
        sched.on_loop_wrap();
        sched.advance(0.1);
        check_int(static_cast<long long>(sched.triggers().size()), 6, "second cycle: 3 more triggers");
        check_int(player.active_voice_count(), 3, "after re-trigger: same signal ids cut/suppress, count stays 3");
        sched.shutdown();
        player.shutdown();
    }
}

// =============================================================================================
// 7e. real OverLine + ThorHammer actions (extraction + scheduler, virtual + real clock)
// =============================================================================================
static bool load_act_bytes(const wchar_t* corpus_name, const wchar_t* pak_name, PakIndex& paks, bool have_paks, Bytes& out, std::string& source)
{
    const fs::path acts_dir = env_path("DNT_ACTS_DIR", L"J:\\Temp\\opencode\\dn_fixtures\\acts");
    const fs::path p = acts_dir / corpus_name;
    std::error_code ec;
    if (fs::exists(p, ec) && read_file(p, out) && !out.empty()) {
        source = p.string();
        return true;
    }
    if (have_paks) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, pak_name, -1, nullptr, 0, nullptr, nullptr);
        std::string name(static_cast<std::size_t>(std::max(0, n - 1)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, pak_name, -1, name.data(), n, nullptr, nullptr);
        out = paks.read(name);
        if (!out.empty()) {
            source = "PAK " + name;
            return true;
        }
    }
    return false;
}

static const ActAction* find_action_by_name(const dnt::viewers::Act& act, const std::string& name)
{
    for (const ActAction& a : act.actions) {
        if (a.name == name) return &a;
    }
    return nullptr;
}

static void testRealOverlineAndThorHammer(PakIndex& paks, bool have_paks)
{
    section("7e. real OverLine + ThorHammer ACT signal-11 extraction and scheduling");

    // ---- OverLine (warrior_skill_2st_mysticknight.act) ----
    Bytes act_bytes;
    std::string act_source;
    if (!load_act_bytes(L"resource_char_player_warrior_warrior_skill_2st_mysticknight.act",
                        L"warrior_skill_2st_mysticknight.act", paks, have_paks, act_bytes, act_source)) {
        std::printf("  [SKIP] OverLine ACT not found (acts dir / PAK)\n");
    } else {
        dnt::viewers::ActParseResult pr = dnt::viewers::parse_act(act_bytes);
        check(pr.ok(), "OverLine ACT parses: " + pr.error);
        if (pr.ok()) {
            std::printf("  OverLine ACT from %s: %zu actions, version %d\n", act_source.c_str(), pr.act->actions.size(),
                        pr.act->version);
            const ActAction* landing = find_action_by_name(*pr.act, "Skill_OverLine_Attack_Landing");
            const ActAction* cast = find_action_by_name(*pr.act, "Skill_OverLine");
            check(landing != nullptr, "action Skill_OverLine_Attack_Landing present");
            check(cast != nullptr, "action Skill_OverLine present");
            if (landing) {
                check_int(landing->length, 95, "Landing length 95");
                // single-action extraction keeps signal file order (4, 1, 2); the list overload sorts.
                std::vector<ActSoundEvent> raw = extract_sound_events(*landing);
                check_int(static_cast<long long>(raw.size()), 3, "Landing raw extraction count");
                if (raw.size() == 3) {
                    check_int(raw[0].start_frame, 4, "Landing raw signal order frames: 4 first");
                    check_int(raw[1].start_frame, 1, "Landing raw signal order frames: 1 second");
                    check_int(raw[2].start_frame, 2, "Landing raw signal order frames: 2 third");
                }
                std::vector<ActSoundEvent> ev = extract_sound_events(std::vector<const ActAction*>{landing});
                check_int(static_cast<long long>(ev.size()), 3, "Landing has 3 playable signal-11 events");
                if (ev.size() == 3) {
                    check_int(ev[0].start_frame, 1, "Landing sorted ev0 frame 1");
                    check_int(ev[1].start_frame, 2, "Landing sorted ev1 frame 2");
                    check_int(ev[2].start_frame, 4, "Landing sorted ev2 frame 4");
                    check_str(ev[0].file, "Common_Normal_Rock_GroundImpact02_a.ogg", "Landing frame 1 file");
                    check_str(ev[1].file, "Academic_NewSkill_GravityGrenade_03_Explosion.ogg", "Landing frame 2 file");
                    check_str(ev[2].file, "Player_Warrior_Knight_Skill_OverLine_Voc02_a.ogg", "Landing frame 4 file");
                    check_near(ev[0].volume, 1.0, 1e-6, "Landing frame 1 volume 1.0");
                    check_near(ev[1].volume, 0.804, 1e-5, "Landing frame 2 volume 0.804");
                    check_near(ev[2].volume, 1.0, 1e-6, "Landing frame 4 volume 1.0");
                    check(ev[0].use_random && !ev[0].is_voice && !ev[0].high_priority, "Landing frame 1: random 3D SFX");
                    check(!ev[1].use_random && !ev[1].is_voice, "Landing frame 2: plain 3D SFX");
                    check(ev[2].is_voice && ev[2].high_priority && ev[2].use_random, "Landing frame 4: high-priority random VOICE");
                    check(!ev[0].loop && !ev[1].loop && !ev[2].loop, "Landing: no loops");
                    check_near(ev[0].fade_sec, 0.0, 1e-7, "Landing: fade 0");
                    check_near(ev[0].max_distance, 1200.0, 1e-3, "Landing frame 1 max distance 1200 (f2)");
                    check_near(ev[0].min_ratio, 0.5, 1e-6, "Landing frame 1 min ratio 0.5 (f3)");
                    check_int(ev[0].order, 7, "Landing frame 1 order 7");
                    check_int(ev[1].order, 8, "Landing frame 2 order 8");
                    check_int(ev[2].order, 5, "Landing frame 4 order 5");
                    check(ev[0].signal_id != ev[1].signal_id && ev[1].signal_id != ev[2].signal_id, "Landing unique signal ids");
                }
                std::printf("  Landing: frames 1/2/4 -> %s (%.3f), %s (%.3f), %s (%.3f)\n", ev[0].file.c_str(), ev[0].volume,
                            ev[1].file.c_str(), ev[1].volume, ev[2].file.c_str(), ev[2].volume);
            }
            if (cast) {
                check_int(cast->length, 180, "Skill_OverLine length 180");
                std::vector<ActSoundEvent> ev = extract_sound_events(std::vector<const ActAction*>{cast});
                check_int(static_cast<long long>(ev.size()), 3, "Skill_OverLine has 3 playable signal-11 events");
                if (ev.size() == 3) {
                    check_int(ev[0].start_frame, 5, "Cast ev0 frame 5");
                    check_int(ev[1].start_frame, 20, "Cast ev1 frame 20");
                    check_int(ev[2].start_frame, 27, "Cast ev2 frame 27");
                    check_str(ev[0].file, "StateFx_AttackUp.ogg", "Cast frame 5 file");
                    check_str(ev[1].file, "Warrior_Skill_DashSlash_swing_a.wav", "Cast frame 20 file");
                    check_str(ev[2].file, "Player_Warrior_Knight_Skill_OverLine_Voc01_a.ogg", "Cast frame 27 file");
                    check_near(ev[0].volume, 0.714, 1e-5, "Cast frame 5 volume 0.714");
                    check_near(ev[1].volume, 0.964, 1e-5, "Cast frame 20 volume 0.964");
                    check_near(ev[2].volume, 1.0, 1e-6, "Cast frame 27 volume 1.0");
                    check(ev[2].is_voice && ev[2].use_random && !ev[2].high_priority, "Cast frame 27: random normal-priority VOICE");
                }
            }
            if (landing && have_paks) {
                // ---- virtual clock with real PAK assets ----
                AssetProvider provider = pak_provider(paks);
                AudioPlayer player(AudioPlayer::OutputMode::Offline);
                ActAudioScheduler sched(player);
                sched.set_virtual_clock(true);
                sched.set_rng_seed(2026);
                sched.configure(*landing, provider);
                std::vector<ActSoundEvent> ev = sched.events();
                check_int(static_cast<long long>(ev.size()), 3, "OverLine configured events = 3");
                if (ev.size() == 3) {
                    check(sched.has_asset(ev[0].file) && sched.has_asset(ev[1].file) && sched.has_asset(ev[2].file),
                          "all 3 OverLine sounds resolved from real PAKs");
                    check(ev[0].variants.size() >= 1 && ev[0].variants[0].find("Common_Normal_Rock_GroundImpact02_") == 0,
                          "frame 1 variants resolved (>=1, base name prefix)");
                    check(ev[1].variants.empty(), "frame 2 (i7=0) has no variant list");
                    check(!ev[2].variants.empty(), "frame 4 voice variants resolved");
                    std::printf("  PAK variants: frame1=%zu, frame4=%zu\n", ev[0].variants.size(), ev[2].variants.size());
                }
                sched.start(0.0f, 95, 1.0f);
                check_int(sched.pending_count(), 3, "OverLine virtual: 3 pending");
                sched.advance(0.1);
                std::vector<SoundTrigger> tr = sched.triggers();
                check_int(static_cast<long long>(tr.size()), 3, "OverLine virtual: 3 triggers within 0.1 s");
                if (tr.size() == 3) {
                    check_near(tr[0].actual_sec, 1.0 / 60.0, 1e-9, "OverLine virtual frame 1 at 0.016667 s");
                    check_near(tr[1].actual_sec, 2.0 / 60.0, 1e-9, "OverLine virtual frame 2 at 0.033333 s");
                    check_near(tr[2].actual_sec, 4.0 / 60.0, 1e-9, "OverLine virtual frame 4 at 0.066667 s");
                    check_int(tr[0].start_frame, 1, "virtual trigger 0 frame 1");
                    check_int(tr[1].start_frame, 2, "virtual trigger 1 frame 2");
                    check_int(tr[2].start_frame, 4, "virtual trigger 2 frame 4");
                    check(tr[2].is_voice && !tr[0].is_voice, "virtual voice flags");
                    // decode from the real PAK payloads
                    for (const SoundTrigger& t : tr) {
                        check(player.wait_decoded(t.file, 8000), "PAK sound decodes: " + t.file);
                    }
                    check_int(player.active_voice_count(), 3, "OverLine: 3 overlapping voices active");
                    std::vector<std::int16_t> block(512 * 2);
                    player.set_volume(0.1f);
                    player.render_pcm(block.data(), 512);
                    bool any = false;
                    for (std::int16_t s : block) {
                        if (s != 0) any = true;
                    }
                    check(any, "OverLine mixed output non-silent at default 10% volume");
                }
                sched.shutdown();
                player.shutdown();

                // ---- real wall-clock scheduler (analogous to OverlineAudioTest) ----
                AudioPlayer player2(AudioPlayer::OutputMode::Offline);
                ActAudioScheduler sched2(player2);
                sched2.set_rng_seed(2026);
                sched2.configure(*landing, provider);
                // preload wait (like the test's 500 ms preload settle)
                std::vector<ActSoundEvent> ev2 = sched2.events();
                bool all_decoded = true;
                for (const ActSoundEvent& e : ev2) {
                    const auto& names = e.variants.empty() ? std::vector<std::string>{e.file} : e.variants;
                    bool one = false;
                    for (const std::string& n : names) {
                        if (player2.is_decoded(n) || player2.wait_decoded(n, 8000)) one = true;
                    }
                    all_decoded = all_decoded && one;
                }
                check(all_decoded, "OverLine real-clock: all assets preloaded/decoded before start");
                const double t0 = now_ms();
                sched2.start(0.0f, 95, 1.0f);
                std::vector<SoundTrigger> tr2;
                for (int spin = 0; spin < 400; ++spin) {
                    tr2 = sched2.triggers();
                    if (tr2.size() >= 3) break;
                    sleep_ms(1);
                }
                const double detect_ms = now_ms() - t0;
                check_int(static_cast<long long>(tr2.size()), 3, "OverLine real-clock: 3 triggers fired");
                if (tr2.size() == 3) {
                    const double exp[3] = {1.0 / 60.0, 2.0 / 60.0, 4.0 / 60.0};
                    const int frames_[3] = {1, 2, 4};
                    bool order_ok = true;
                    for (int i = 0; i < 3; ++i) {
                        check_int(tr2[static_cast<std::size_t>(i)].start_frame, frames_[i], "real trigger " + std::to_string(i) + " frame");
                        check_near(tr2[static_cast<std::size_t>(i)].actual_sec, exp[i], 0.034,
                                   "real trigger " + std::to_string(i) + " within 2 frames of expected");
                        if (tr2[static_cast<std::size_t>(i)].actual_sec < -1e-6) order_ok = false;
                    }
                    check(order_ok, "real trigger actual times non-negative");
                    std::printf("  OverLine real-clock triggers: frames 1/2/4 at %.3f / %.3f / %.3f s (expected 0.017 / 0.033 / 0.067), detected at %.1f ms\n",
                                tr2[0].actual_sec, tr2[1].actual_sec, tr2[2].actual_sec, detect_ms);
                }
                // the IO player adds voices synchronously here because everything is decoded
                check_int(player2.active_voice_count(), 3, "OverLine real-clock: 3 voices active");
                sched2.pause();
                check_int(sched2.pending_count(), 0, "OverLine real-clock: pause clears pending");
                check_int(player2.active_voice_count(), 0, "OverLine real-clock: pause stops voices");
                sched2.shutdown();
                player2.shutdown();
            } else if (landing) {
                std::printf("  [SKIP] OverLine real PAK decode/schedule (no PAKs)\n");
            }
        }
    }

    // ---- ThorHammer action from the extracted acts corpus (cleric_skill_1st_paladin.act) ----
    Bytes thor_bytes;
    std::string thor_source;
    if (!load_act_bytes(L"resource_char_player_cleric_cleric_skill_1st_paladin.act",
                        L"cleric_skill_1st_paladin.act", paks, have_paks, thor_bytes, thor_source)) {
        std::printf("  [SKIP] ThorHammer ACT not found (acts dir / PAK)\n");
    } else {
        dnt::viewers::ActParseResult pr = dnt::viewers::parse_act(thor_bytes);
        check(pr.ok(), "ThorHammer ACT parses: " + pr.error);
        if (pr.ok()) {
            const ActAction* thor = find_action_by_name(*pr.act, "Skill_ThorHammer");
            check(thor != nullptr, "action Skill_ThorHammer present");
            if (thor) {
                std::printf("  ThorHammer ACT from %s: action len=%u signals=%zu\n", thor_source.c_str(), thor->length,
                            thor->signals.size());
                check_int(thor->length, 330, "Skill_ThorHammer length 330");
                std::vector<ActSoundEvent> ev = extract_sound_events(std::vector<const ActAction*>{thor});
                check_int(static_cast<long long>(ev.size()), 18, "Skill_ThorHammer has 18 playable signal-11 events");
                if (ev.size() == 18) {
                    const int want_frames[18] = {1, 6, 7, 50, 84, 85, 85, 163, 164, 165, 165, 215, 230, 247, 256, 265, 266, 266};
                    bool frames_ok = true;
                    for (int i = 0; i < 18; ++i) {
                        if (ev[static_cast<std::size_t>(i)].start_frame != want_frames[i]) frames_ok = false;
                    }
                    check(frames_ok, "ThorHammer start frames sorted [1,6,7,50,84,85,85,163,164,165,165,215,230,247,256,265,266,266]");
                    // order of equal start_frame follows signal order (stable sort): frame 85: Explosion_Big_a (sig 2) before Cleric_Skill_Torhammer_03_Explosion (sig 10)
                    check_str(ev[5].file, "Explosion_Big_a.wav", "frame 85 first = Explosion_Big_a.wav (order 3)");
                    check_str(ev[6].file, "Cleric_Skill_Torhammer_03_Explosion.wav", "frame 85 second = Cleric_Skill_Torhammer_03_Explosion.wav (order 4)");
                    check_near(ev[5].volume, 0.625, 1e-6, "Explosion_Big_a volume 0.625");
                    check_near(ev[6].volume, 1.0, 1e-6, "Torhammer_03_Explosion volume 1.0");
                    check_str(ev[0].file, "Elec_Shock_Mid_a.wav", "frame 1 file Elec_Shock_Mid_a.wav");
                    check(approx(ev[0].volume, 0.75), "frame 1 volume 0.75");
                    check(ev[0].use_random && !ev[0].is_voice, "frame 1 random 3D");
                    check_str(ev[2].file, "Player_Cleric2_sksp_24_c.wav", "frame 7 voice file");
                    check(ev[2].is_voice && !ev[2].high_priority, "frame 7 normal-priority VOICE");
                    check(ev[9].file == "Explosion_Big_a.wav" && ev[9].start_frame == 165, "frame 165 Explosion_Big_a.wav");
                    check(ev[10].file == "Cleric_Skill_Torhammer_03_Explosion.wav" && ev[10].start_frame == 165,
                          "frame 165 Cleric_Skill_Torhammer_03_Explosion.wav");
                    check(ev[7].is_voice && ev[7].start_frame == 163, "frame 163 VOICE (sorted index 7)");
                    check_str(ev[7].file, "player_Cleric_bva_03_i.wav", "frame 163 voice file");
                    check_near(ev[7].volume, 0.875, 1e-6, "frame 163 voice volume 0.875");
                    check(ev[14].is_voice && ev[14].start_frame == 256, "frame 256 VOICE (sorted index 14)");
                    check_str(ev[14].file, "player_Cleric_bva_05_f.wav", "frame 256 voice file");
                    check_near(ev[14].volume, 1.0, 1e-6, "frame 256 voice volume 1.0");
                    // distinct files & distinct signal ids across all 18 events
                    std::set<std::string> files;
                    std::set<int> ids;
                    for (const ActSoundEvent& e : ev) {
                        files.insert(e.file);
                        ids.insert(e.signal_id);
                    }
                    check_int(static_cast<long long>(files.size()), 12, "ThorHammer 18 events reference 12 distinct files");
                    check_int(static_cast<long long>(ids.size()), 18, "ThorHammer 18 events have 18 distinct signal ids");
                    // duplicate filenames at different frames keep distinct ids (client dedup is per signal)
                    std::set<int> expl_ids;
                    for (const ActSoundEvent& e : ev) {
                        if (e.file == "Explosion_Big_a.wav") expl_ids.insert(e.signal_id);
                    }
                    check_int(static_cast<long long>(expl_ids.size()), 2, "Explosion_Big_a.wav at frames 85 & 165 -> 2 signal ids");
                    std::set<int> tor_ids;
                    for (const ActSoundEvent& e : ev) {
                        if (e.file == "Cleric_Skill_Torhammer_03_Explosion.wav") tor_ids.insert(e.signal_id);
                    }
                    check_int(static_cast<long long>(tor_ids.size()), 3, "Cleric_Skill_Torhammer_03_Explosion.wav (3 signals) -> 3 signal ids");
                }

                // Schedule all 18 events with synthetic PCM (unique tone per file), virtual clock.
                std::map<std::string, Bytes> synth;
                int calls = 0;
                AssetProvider provider = [&](const std::string& f) {
                    ++calls;
                    auto it = synth.find(f);
                    if (it == synth.end()) {
                        const int idx = static_cast<int>(synth.size());
                        it = synth.emplace(f, make_provider_tone(static_cast<std::int16_t>(2000 + idx * 700), 9000)).first;
                    }
                    return it->second;
                };
                AudioPlayer player(AudioPlayer::OutputMode::Offline);
                ActAudioScheduler sched(player);
                sched.set_virtual_clock(true);
                sched.set_rng_seed(11);
                sched.configure(*thor, provider);
                // 12 distinct base files + 2 random stems (Elec_Shock_Mid_a, Elec_Hit_a) x (_b, _c) probes
                check_int(calls, 16, "ThorHammer provider calls: 12 distinct files + 4 variant probes");
                sched.start(0.0f, 330, 1.0f);
                check_int(sched.pending_count(), 18, "ThorHammer: 18 triggers pending");
                sched.advance(0.05);
                check_int(static_cast<long long>(sched.triggers().size()), 1, "ThorHammer: only frame 1 (0.0167 s) fires before 0.05 s");
                sched.advance(5.6);
                std::vector<SoundTrigger> tr = sched.triggers();
                check_int(static_cast<long long>(tr.size()), 18, "ThorHammer: all 18 triggers fired within 5.65 s");
                bool timing_ok = true;
                for (const SoundTrigger& t : tr) {
                    const double want = static_cast<double>(t.start_frame) / 60.0;
                    if (std::fabs(t.actual_sec - want) > 1e-9 || std::fabs(t.expected_sec - want) > 1e-12) timing_ok = false;
                }
                check(timing_ok, "ThorHammer: every trigger at start_frame/60 s");
                if (tr.size() == 18) {
                    check_near(tr[0].actual_sec, 1.0 / 60.0, 1e-9, "ThorHammer trigger 0 at 1/60");
                    check_near(tr[17].actual_sec, 266.0 / 60.0, 1e-9, "ThorHammer last trigger at 266/60");
                }
                // all 12 files decoded asynchronously -> 18 events, 3 low-priority VOICE events where
                // only the first plays while it is still active (Offline player never advances) => 16 voices.
                for (const auto& kv : synth) {
                    check(player.wait_decoded(kv.first, 5000), "ThorHammer synth decoded: " + kv.first);
                }
                check_int(player.active_voice_count(), 16, "ThorHammer: 18 triggers -> 16 voices (2 low-priority VOICE skipped)");
                std::vector<std::int16_t> block(512 * 2);
                player.set_volume(0.1f);
                player.render_pcm(block.data(), 512);
                bool any = false;
                for (std::int16_t s : block) {
                    if (s != 0) any = true;
                }
                check(any, "ThorHammer mixed output non-silent");
                sched.shutdown();
                player.shutdown();
            }
        }
    }
}

// =============================================================================================
// 8. Auto output-mode smoke (mixer thread + waveOut or null fallback)
// =============================================================================================
static void testAutoModeSmoke()
{
    section("8. Auto output-mode smoke (real-time mixer thread, silent)");
    AudioPlayer auto_player(AudioPlayer::OutputMode::Auto);
    check(auto_player.output_mode() == AudioPlayer::OutputMode::Auto, "Auto output mode");
    check_near(auto_player.volume(), 0.10, 1e-7, "Auto player default volume 0.10");
    auto_player.init();
    auto_player.set_volume(0.0f); // keep the whole smoke test silent even if a device exists
    const Bytes silent = make_tone_wav(0, 3000);
    check(auto_player.play("silence.wav", silent, 1.0f, true, 0.0f), "Auto: play silent loop");
    check_int(auto_player.active_voice_count(), 1, "Auto: voice active");
    std::string status;
    for (int i = 0; i < 200; ++i) {
        status = auto_player.output_status();
        if (status != "not started") break;
        sleep_ms(2);
    }
    std::printf("  Auto output status: %s (device_active=%d)\n", status.c_str(), auto_player.device_active() ? 1 : 0);
    const bool is_waveout = status.rfind("waveOut", 0) == 0;
    const bool is_null = status.rfind("null output", 0) == 0;
    check(is_waveout || is_null, "Auto: mixer thread opened waveOut or fell back to the real-time null pump");
    if (is_waveout) check(auto_player.device_active(), "Auto: device_active true when waveOut opened");
    if (is_null) check(!auto_player.device_active(), "Auto: device_active false in null fallback");
    sleep_ms(60); // let the mixer thread run a few 512-frame blocks (~11.6 ms each)
    check_int(auto_player.active_voice_count(), 1, "Auto: looping voice still active while playing");
    auto_player.stop_voices(); // flush path
    check_int(auto_player.active_voice_count(), 0, "Auto: stop_voices clears");
    sleep_ms(20);
    auto_player.stop(); // joins the mixer thread (closes waveOut if it was opened)
    check(!auto_player.device_active(), "Auto: device released after stop()");
    auto_player.shutdown();
    check(!auto_player.device_active(), "Auto: device released after shutdown");
    check_str(auto_player.output_status(), "not started", "Auto: status reset after shutdown");
    // Auto with decode/playback error does not crash; silence after stop.
    AudioPlayer a2(AudioPlayer::OutputMode::Auto);
    a2.init();
    a2.play_event("bad_not_audio.ogg", Bytes{'O', 'g', 'g', 'S', 1, 2, 3}, 0, 1.0f, false, 0.0f, false, false);
    check(a2.wait_decoded("bad_not_audio.ogg", 2000) == false, "Auto: bad audio decode fails cleanly");
    a2.shutdown();
    // Default-constructed player + destructor without init/shutdown.
    {
        AudioPlayer idle;
        check_near(idle.volume(), 0.10, 1e-7, "default-constructed player volume 0.10");
    }
}

int main()
{
    std::printf("DNT audio subsystem tests (C++20)\n");
    const double t_start = now_ms();

    testMagicDetection();
    testDecodeSamples();
    const fs::path pak_dir = env_path("DNT_PAK_DIR", L"L:\\DragonNest");
    PakIndex paks;
    bool have_paks = false;
    {
        std::error_code ec;
        if (fs::exists(pak_dir, ec)) {
            const double t0 = now_ms();
            have_paks = paks.open_dir(pak_dir);
            std::printf("\n(PAK index opened: %zu files in %.0f ms)\n", paks.pak_count(), now_ms() - t0);
        }
    }
    testPakRealAssets(paks, have_paks);
    testMalformed();
    testWavVariants();
    testMixerOffline();
    testExtractionSynthetic();
    testSchedulerVirtualTimings();
    testSchedulerTransport();
    testSchedulerVariantsProbabilityActionChange();
    testRealOverlineAndThorHammer(paks, have_paks);
    testAutoModeSmoke();

    std::printf("\n=============================================\n");
    std::printf("%d checks, %d failure(s), %.0f ms total\n", g_checks, g_failures, now_ms() - t_start);
    std::printf(g_failures == 0 ? "ALL PASS\n" : "FAILED\n");
    return g_failures == 0 ? 0 : 1;
}

