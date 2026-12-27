#ifndef DNT_AUDIO_AUDIO_DECODE_HPP
#define DNT_AUDIO_AUDIO_DECODE_HPP

// Audio container detection + decoding to interleaved signed 16-bit PCM.
//
// C++20 implementation of the static decode half of AudioPlayer:
//   - "OggS"                -> Ogg Vorbis  (stb_vorbis, vendor/stb_vorbis.c; the reference used a Vorbis decoder)
//   - "RIFF"                -> RIFF WAVE   (built-in parser; the reference used platform audio APIs)
//   - 0xFF 0xE0.. / "ID3"   -> MPEG audio  (minimp3, vendor/minimp3.h; the reference used an MP3 decoder)
// Dragon Nest ".wav" assets are frequently raw MP3 frames (MP3-in-WAV, magic FF FB, no RIFF
// header) and ".ogg" assets are occasionally MP3 as well, so detection is MAGIC-FIRST exactly
// like AudioPlayer.decode; the file extension is only a fallback when the magic is unknown
// (.ogg -> Vorbis, .mp3 -> MPEG, otherwise RIFF WAV with an MP3 retry).
//
// The decoders are self-contained (vendored public-domain single-file decoders, no external
// DLLs, no Media Foundation). Output is interleaved s16 at the SOURCE sample rate/channels;
// AudioPlayer resamples to 44100 Hz while mixing (same as the reference). Verified against the reference
// implementation on the extracted client corpus: identical sample counts and ~1 LSB (Vorbis) /
// <0.3 % RMS (MP3) sample difference.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::audio {

enum class AudioContainer { Unknown, OggVorbis, Mp3, RiffWav };

// "unknown" / "ogg" / "mp3" / "wav".
const char* to_string(AudioContainer container) noexcept;

struct DecodedAudio {
    std::vector<std::int16_t> pcm; // interleaved signed 16-bit little-endian
    int sample_rate = 0;           // native sample rate in Hz (not resampled)
    int channels = 0;              // native channel count (1 = mono, 2 = stereo, ...)
    AudioContainer container = AudioContainer::Unknown;

    std::size_t frame_count() const noexcept {
        return channels > 0 ? pcm.size() / static_cast<std::size_t>(channels) : 0;
    }
    std::size_t byte_size() const noexcept { return pcm.size() * sizeof(std::int16_t); }
    bool empty() const noexcept { return pcm.empty() || channels <= 0 || sample_rate <= 0; }
};

struct DecodeResult {
    DecodedAudio audio;
    std::string error; // empty on success
    bool ok() const noexcept { return error.empty() && !audio.empty(); }
    explicit operator bool() const noexcept { return ok(); }
};

// Magic-only detection:
//   data[0..3] == "OggS"                  -> OggVorbis
//   data[0..3] == "RIFF"                  -> RiffWav
//   data[0] == 0xFF && (data[1] & 0xE0)==0xE0, or data[0..2] == "ID3" -> Mp3
//   otherwise                              -> Unknown
AudioContainer detect_by_magic(std::span<const std::uint8_t> data) noexcept;

// Magic-first detection with the extension fallback: unknown magic + ".ogg" -> OggVorbis,
// ".mp3" -> Mp3, anything else -> Unknown (decode_audio then tries WAV followed by MP3).
AudioContainer detect_container(std::span<const std::uint8_t> data, std::string_view file_name = {}) noexcept;

// Decodes `data` to interleaved s16 PCM at the native sample rate/channels.
// `file_name` is only used for the extension fallback and error messages. Never throws on bad
// input; failures are reported through DecodeResult::error.
DecodeResult decode_audio(std::span<const std::uint8_t> data, std::string_view file_name = {});

// Individual decoders (exposed for tests / callers that already know the container).
DecodeResult decode_ogg_vorbis(std::span<const std::uint8_t> data);
DecodeResult decode_mp3(std::span<const std::uint8_t> data);
// RIFF WAVE: PCM 8/16/24/32-bit, IEEE float 32/64-bit, WAVE_FORMAT_EXTENSIBLE,
// A-law / mu-law, arbitrary chunk ordering (JUNK/bext/iXML/fact/... ignored). Truncated data
// chunks are clamped to the bytes present; ADPCM and other compressed WAV tags are rejected
// with an explicit error (the extracted client corpus only contains 16-bit PCM WAVs).
DecodeResult decode_wav(std::span<const std::uint8_t> data);

} // namespace dnt::audio

#endif // DNT_AUDIO_AUDIO_DECODE_HPP
