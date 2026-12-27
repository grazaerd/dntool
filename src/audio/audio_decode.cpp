#include "audio/audio_decode.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// Vendored public-domain single-file decoders (see vendor/README.md). Both are included as
// implementation units here so CMake only needs this .cpp.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#endif
#include "vendor/stb_vorbis.c"
#define MINIMP3_IMPLEMENTATION
#include "vendor/minimp3.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dnt::audio {

const char* to_string(AudioContainer container) noexcept
{
    switch (container) {
    case AudioContainer::OggVorbis: return "ogg";
    case AudioContainer::Mp3: return "mp3";
    case AudioContainer::RiffWav: return "wav";
    case AudioContainer::Unknown: break;
    }
    return "unknown";
}

namespace {

bool iequals_ascii(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

bool ends_with_ci(std::string_view s, std::string_view suffix) noexcept
{
    return s.size() >= suffix.size() && iequals_ascii(s.substr(s.size() - suffix.size()), suffix);
}

std::uint16_t rd_u16(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t rd_u32(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::int16_t float_to_s16(double v) noexcept
{
    if (std::isnan(v)) return 0;
    if (v > 1.0) v = 1.0;
    if (v < -1.0) v = -1.0;
    long r = std::lrint(v * 32767.0);
    if (r > 32767) r = 32767;
    if (r < -32768) r = -32768;
    return static_cast<std::int16_t>(r);
}

// ITU-T G.711 A-law / mu-law 8-bit -> 16-bit linear PCM.
std::int16_t alaw_to_s16(std::uint8_t a) noexcept
{
    a ^= 0x55;
    int t = (a & 0x0F) << 4;
    int seg = (a & 0x70) >> 4;
    switch (seg) {
    case 0: t += 8; break;
    case 1: t += 0x108; break;
    default: t += 0x108; t <<= (seg - 1); break;
    }
    return static_cast<std::int16_t>((a & 0x80) ? t : -t);
}

std::int16_t mulaw_to_s16(std::uint8_t u) noexcept
{
    u = static_cast<std::uint8_t>(~u);
    int t = ((u & 0x0F) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    return static_cast<std::int16_t>((u & 0x80) ? (0x84 - t) : (t - 0x84));
}

DecodeResult fail(std::string message)
{
    DecodeResult r;
    r.error = std::move(message);
    return r;
}

} // namespace

AudioContainer detect_by_magic(std::span<const std::uint8_t> data) noexcept
{
    if (data.size() >= 4) {
        const std::uint8_t b0 = data[0], b1 = data[1], b2 = data[2], b3 = data[3];
        if (b0 == 'O' && b1 == 'g' && b2 == 'g' && b3 == 'S') return AudioContainer::OggVorbis;
        if (b0 == 'R' && b1 == 'I' && b2 == 'F' && b3 == 'F') return AudioContainer::RiffWav;
        // MPEG audio frame sync (11 set bits) or ID3 tag. As in the reference, the magic window is 4 bytes.
        if ((b0 == 0xFF && (b1 & 0xE0) == 0xE0) || (b0 == 'I' && b1 == 'D' && b2 == '3')) return AudioContainer::Mp3;
    }
    return AudioContainer::Unknown;
}

AudioContainer detect_container(std::span<const std::uint8_t> data, std::string_view file_name) noexcept
{
    const AudioContainer magic = detect_by_magic(data);
    if (magic != AudioContainer::Unknown) return magic;
    if (ends_with_ci(file_name, ".ogg")) return AudioContainer::OggVorbis;
    if (ends_with_ci(file_name, ".mp3")) return AudioContainer::Mp3;
    return AudioContainer::Unknown;
}

DecodeResult decode_ogg_vorbis(std::span<const std::uint8_t> data)
{
    if (data.empty()) return fail("OGG: empty input");
    if (data.size() > static_cast<std::size_t>(0x7FFFFFFF)) return fail("OGG: input too large");
    int error = 0;
    stb_vorbis* vorbis = stb_vorbis_open_memory(reinterpret_cast<const unsigned char*>(data.data()),
                                                static_cast<int>(data.size()), &error, nullptr);
    if (vorbis == nullptr) {
        return fail("OGG: invalid or unsupported Vorbis stream (stb_vorbis error " + std::to_string(error) + ")");
    }
    const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
    if (info.channels <= 0 || info.sample_rate <= 0) {
        stb_vorbis_close(vorbis);
        return fail("OGG: invalid stream info");
    }
    DecodedAudio audio;
    audio.sample_rate = static_cast<int>(info.sample_rate);
    audio.channels = info.channels;
    audio.container = AudioContainer::OggVorbis;

    const unsigned int total = stb_vorbis_stream_length_in_samples(vorbis);
    const std::size_t reserve_shorts =
        total > 0 ? static_cast<std::size_t>(total) * static_cast<std::size_t>(info.channels) : 0;
    if (reserve_shorts > 0 && reserve_shorts < (static_cast<std::size_t>(1) << 28)) {
        audio.pcm.reserve(reserve_shorts);
    }

    constexpr int kChunkFrames = 4096;
    std::vector<std::int16_t> chunk(static_cast<std::size_t>(kChunkFrames) * static_cast<std::size_t>(info.channels));
    for (;;) {
        const int got = stb_vorbis_get_samples_short_interleaved(
            vorbis, info.channels, chunk.data(), static_cast<int>(chunk.size()));
        if (got <= 0) break;
        audio.pcm.insert(audio.pcm.end(), chunk.begin(),
                         chunk.begin() + static_cast<std::ptrdiff_t>(got) * info.channels);
    }
    stb_vorbis_close(vorbis);
    if (audio.pcm.empty()) return fail("OGG: no audio samples decoded");
    // Drop a trailing partial frame (defensive; stb_vorbis returns whole frames).
    audio.pcm.resize(audio.frame_count() * static_cast<std::size_t>(audio.channels));
    DecodeResult result;
    result.audio = std::move(audio);
    return result;
}

DecodeResult decode_mp3(std::span<const std::uint8_t> data)
{
    if (data.empty()) return fail("MP3: empty input");
    if (data.size() > static_cast<std::size_t>(0x7FFFFFFF)) return fail("MP3: input too large");

    DecodedAudio audio;
    audio.container = AudioContainer::Mp3;
    mp3dec_t decoder;
    mp3dec_init(&decoder);

    std::size_t pos = 0;
    int frames = 0;
    std::int16_t frame_pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    const std::size_t bytes = data.size();
    while (pos < bytes) {
        mp3dec_frame_info_t info{};
        const int samples = mp3dec_decode_frame(&decoder, data.data() + pos, static_cast<int>(bytes - pos),
                                                frame_pcm, &info);
        if (info.frame_bytes <= 0) break;
        pos += static_cast<std::size_t>(info.frame_bytes);
        if (samples <= 0) continue;
        if (info.channels <= 0 || info.hz <= 0) continue;
        if (audio.sample_rate == 0) {
            audio.sample_rate = info.hz;
            audio.channels = info.channels;
        }
        // Keep the first stream's format (the reference decoder records the rate/channels of the last
        // decoded frame; streams never change format mid-file in practice).
        if (info.channels != audio.channels) {
            // Down/up-mix is not expected in the corpus; keep the buffer contiguous by taking
            // the first min(channels) samples per frame would corrupt stereo. Fail explicitly.
            return fail("MP3: channel count changes mid-stream");
        }
        audio.pcm.insert(audio.pcm.end(), frame_pcm,
                         frame_pcm + static_cast<std::size_t>(samples) * static_cast<std::size_t>(info.channels));
        ++frames;
    }
    if (frames == 0 || audio.pcm.empty()) return fail("MP3: no decodable frames");
    audio.pcm.resize(audio.frame_count() * static_cast<std::size_t>(audio.channels));
    DecodeResult result;
    result.audio = std::move(audio);
    return result;
}

DecodeResult decode_wav(std::span<const std::uint8_t> data)
{
    if (data.size() < 12) return fail("WAV: truncated header");
    if (std::memcmp(data.data(), "RIFF", 4) != 0 || std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
        return fail("WAV: not a RIFF/WAVE file");
    }

    bool have_fmt = false;
    bool have_data = false;
    std::uint16_t format_tag = 0;
    std::uint16_t channels = 0;
    std::uint32_t sample_rate = 0;
    std::uint16_t block_align = 0;
    std::uint16_t bits = 0;
    std::size_t data_offset = 0;
    std::size_t data_size = 0;

    std::size_t pos = 12;
    while (pos + 8 <= data.size()) {
        const std::uint8_t* hdr = data.data() + pos;
        const std::uint32_t chunk_size = rd_u32(hdr + 4);
        const std::size_t body = pos + 8;
        const std::size_t avail = data.size() - body;
        if (std::memcmp(hdr, "fmt ", 4) == 0 && !have_fmt) {
            if (chunk_size < 16 || avail < 16) return fail("WAV: truncated fmt chunk");
            const std::uint8_t* f = data.data() + body;
            format_tag = rd_u16(f + 0);
            channels = rd_u16(f + 2);
            sample_rate = rd_u32(f + 4);
            block_align = rd_u16(f + 12);
            bits = rd_u16(f + 14);
            if (format_tag == 0xFFFE) { // WAVE_FORMAT_EXTENSIBLE: real tag is the first u16 of the SubFormat GUID
                if (chunk_size < 40 || avail < 40) return fail("WAV: truncated WAVE_FORMAT_EXTENSIBLE fmt chunk");
                format_tag = rd_u16(f + 24);
            }
            have_fmt = true;
        } else if (std::memcmp(hdr, "data", 4) == 0 && !have_data) {
            // Streaming/unknown size (0 or 0xFFFFFFFF) or a truncated file: clamp to bytes present.
            data_offset = body;
            data_size = (chunk_size == 0 || chunk_size == 0xFFFFFFFFu || chunk_size > avail)
                            ? avail
                            : static_cast<std::size_t>(chunk_size);
            have_data = true;
        }
        if (chunk_size > avail) break; // truncated chunk: nothing after it can be trusted
        std::size_t next = body + chunk_size + (chunk_size & 1u); // chunks are word-aligned
        if (next <= pos) break;                                    // defensive against overflow
        pos = next;
    }
    if (!have_fmt) return fail("WAV: missing fmt chunk");
    if (!have_data) return fail("WAV: missing data chunk");
    if (channels == 0) return fail("WAV: zero channels");
    if (sample_rate == 0 || sample_rate > 1000000) return fail("WAV: invalid sample rate");
    if (data_size == 0) return fail("WAV: data chunk is empty");

    if (block_align == 0) {
        if (bits == 0 || (bits % 8) != 0) return fail("WAV: invalid block alignment");
        block_align = static_cast<std::uint16_t>(channels * (bits / 8));
    }
    if (block_align < channels) return fail("WAV: invalid block alignment");

    DecodedAudio audio;
    audio.sample_rate = static_cast<int>(sample_rate);
    audio.channels = static_cast<int>(channels);
    audio.container = AudioContainer::RiffWav;

    const std::uint8_t* src = data.data() + data_offset;
    const std::size_t bytes_per_sample = bits / 8;

    if (format_tag == 1) { // PCM integer
        if (!(bits == 8 || bits == 16 || bits == 24 || bits == 32) || bytes_per_sample * channels > block_align) {
            return fail("WAV: unsupported PCM bit depth " + std::to_string(bits));
        }
        const std::size_t frame_bytes = bytes_per_sample * channels;
        const std::size_t frames = data_size / frame_bytes;
        if (frames == 0) return fail("WAV: no complete PCM frames");
        audio.pcm.resize(frames * channels);
        std::int16_t* dst = audio.pcm.data();
        for (std::size_t i = 0; i < frames; ++i) {
            const std::uint8_t* f = src + i * frame_bytes;
            for (std::uint16_t c = 0; c < channels; ++c) {
                const std::uint8_t* s = f + static_cast<std::size_t>(c) * bytes_per_sample;
                std::int16_t out = 0;
                if (bits == 8) {
                    out = static_cast<std::int16_t>((static_cast<int>(s[0]) - 128) * 256);
                } else if (bits == 16) {
                    out = static_cast<std::int16_t>(static_cast<std::uint16_t>(s[0] | (static_cast<std::uint16_t>(s[1]) << 8)));
                } else if (bits == 24) {
                    std::int32_t v = static_cast<std::int32_t>(s[0]) | (static_cast<std::int32_t>(s[1]) << 8) |
                                     (static_cast<std::int32_t>(s[2]) << 16);
                    if (v & 0x800000) v |= ~0xFFFFFF;
                    out = static_cast<std::int16_t>(v >> 8);
                } else { // 32
                    std::int32_t v = static_cast<std::int32_t>(rd_u32(s));
                    out = static_cast<std::int16_t>(v >> 16);
                }
                *dst++ = out;
            }
        }
    } else if (format_tag == 3) { // IEEE float
        int frac_bytes = 0;
        if (bits == 32) {
            frac_bytes = 4;
        } else if (bits == 64) {
            frac_bytes = 8;
        } else {
            return fail("WAV: unsupported IEEE float bit depth " + std::to_string(bits));
        }
        const std::size_t frame_bytes = static_cast<std::size_t>(frac_bytes) * channels;
        const std::size_t frames = data_size / frame_bytes;
        if (frames == 0) return fail("WAV: no complete float frames");
        audio.pcm.resize(frames * channels);
        std::int16_t* dst = audio.pcm.data();
        for (std::size_t i = 0; i < frames; ++i) {
            const std::uint8_t* f = src + i * frame_bytes;
            for (std::uint16_t c = 0; c < channels; ++c) {
                const std::uint8_t* s = f + static_cast<std::size_t>(c) * frac_bytes;
                if (frac_bytes == 4) {
                    const std::uint32_t u = rd_u32(s);
                    float v = 0.0f;
                    std::memcpy(&v, &u, sizeof(v));
                    *dst++ = float_to_s16(static_cast<double>(v));
                } else {
                    const std::uint64_t u = static_cast<std::uint64_t>(rd_u32(s)) |
                                            (static_cast<std::uint64_t>(rd_u32(s + 4)) << 32);
                    double v = 0.0;
                    std::memcpy(&v, &u, sizeof(v));
                    *dst++ = float_to_s16(v);
                }
            }
        }
    } else if (format_tag == 6 || format_tag == 7) { // A-law / mu-law (8-bit)
        if (bits != 8 || block_align < channels) return fail("WAV: unsupported companded layout");
        const std::size_t frames = data_size / channels;
        if (frames == 0) return fail("WAV: no complete companded frames");
        audio.pcm.resize(frames * channels);
        for (std::size_t i = 0; i < frames * channels; ++i) {
            audio.pcm[i] = format_tag == 6 ? alaw_to_s16(src[i]) : mulaw_to_s16(src[i]);
        }
    } else {
        char tag[16];
        std::snprintf(tag, sizeof(tag), "0x%04X", static_cast<unsigned>(format_tag));
        return fail(std::string("WAV: unsupported format tag ") + tag);
    }

    DecodeResult result;
    result.audio = std::move(audio);
    return result;
}

DecodeResult decode_audio(std::span<const std::uint8_t> data, std::string_view file_name)
{
    const AudioContainer container = detect_container(data, file_name);
    switch (container) {
    case AudioContainer::OggVorbis:
        return decode_ogg_vorbis(data);
    case AudioContainer::Mp3:
        return decode_mp3(data);
    case AudioContainer::RiffWav: {
        DecodeResult wav = decode_wav(data);
        if (wav.ok()) return wav;
        // decode(): a RIFF header that the reference audio layer cannot decode is retried as MP3.
        DecodeResult mp3 = decode_mp3(data);
        if (mp3.ok()) return mp3;
        return wav;
    }
    case AudioContainer::Unknown:
    default:
        break;
    }
    // Unknown magic + unknown extension: try WAV first, then MP3.
    DecodeResult wav = decode_wav(data);
    if (wav.ok()) return wav;
    DecodeResult mp3 = decode_mp3(data);
    if (mp3.ok()) return mp3;
    return fail("unrecognized audio data (not OGG Vorbis / RIFF WAV / MP3)");
}

} // namespace dnt::audio
