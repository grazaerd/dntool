#ifndef DNT_AUDIO_AUDIO_PLAYER_HPP
#define DNT_AUDIO_AUDIO_PLAYER_HPP

// Multi-channel audio playback for ACT sound signals (.ogg / .wav / MP3-in-WAV).
//
// C++20 port of AudioPlayer:
//   - decoders: stb_vorbis (OGG), minimp3 (MP3 / MP3-in-WAV), built-in RIFF WAV parser
//     (see audio/audio_decode.hpp; no external DLLs, no Media Foundation)
//   - software mixer: any number of overlapping voices, 44100 Hz stereo s16 output in 512-frame
//     blocks, linear resampling from each voice's native rate, mono -> both channels, per-voice
//     event volume (clamped 0..4), live master volume (default 0.10 = 10 %), loops, per-voice
//     fade (action_changed), soft clipping
//   - output backend: WAVEFORMATEX 44.1 kHz stereo s16 via waveOut (winmm.dll loaded with
//     LoadLibrary, so no import library is required). When no audio endpoint exists the player
//     falls back to a real-time "null output" pump (same mixing / timing, no sound) and keeps
//     working headless. OutputMode::Offline runs no mixer thread at all; the caller drives
//     mixing deterministically with render_pcm().
//   - 64 MiB PCM decode cache keyed by normalized asset name (basename, lowercase, '\' separators),
//     asynchronous decode worker (preload / play_event queue pending voices until decoded)
//   - voice rules: VOICE slot arbitration (low priority skipped while a voice
//     is active, high priority cuts the active voice), loop dedup and non-loop 3D retrigger cut
//     per ACT signal id (signal_id != 0) or per filename when signal_id == 0.
//
// Threading: all public methods are thread-safe. Decoding runs on one background worker thread;
// the mixer runs on its own thread only in OutputMode::Auto and only while playing.

#include "audio/audio_decode.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::audio {

// Decode-cache / pending key (port of AudioPlayer.normKey): trims ASCII whitespace,
// converts '/' to '\', lowercases ASCII and keeps the part after the last '\' (the file name).
std::string norm_audio_key(std::string_view name);

class AudioPlayer {
public:
    static constexpr int kOutputRate = 44100; // mixer output rate (Hz), like OUTPUT_RATE
    static constexpr int kOutputChannels = 2; // mixer output channels (stereo)
    static constexpr int kBlockFrames = 512;  // mixer block size (BLOCK_FRAMES)
    static constexpr std::size_t kMaxCacheBytes = 64u * 1024u * 1024u; // MAX_CACHE_BYTES
    static constexpr float kDefaultVolume = 0.10f; // `volume = 0.1f` (10 %)

    enum class OutputMode {
        Auto,    // waveOut device when available, otherwise real-time null pump (no sound)
        Offline, // no device and no mixer thread: caller drives mixing through render_pcm()
    };

    explicit AudioPlayer(OutputMode mode = OutputMode::Auto);
    ~AudioPlayer();
    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    // Starts the background decode worker (idempotent). Also started lazily by preload(),
    // preload_sync(), play() and play_event().
    void init();
    // Stops playback and joins every thread (mixer + decode worker), releases the output device
    // and clears the PCM cache / pending state. The player can be used again afterwards.
    void shutdown();

    OutputMode output_mode() const noexcept;
    // True while a waveOut output device is open (Auto mode with an audio endpoint).
    bool device_active() const noexcept;
    // "waveOut 44100 Hz stereo s16" | "null output (...)" | "offline" | "not started".
    std::string output_status() const;

    float volume() const noexcept;
    // Master volume, clamped to [0, 1]; default 0.10 (10 %), matching the default and the UI slider.
    void set_volume(float v) noexcept;
    std::string current_name() const;

    // ---- Decode cache -----------------------------------------------------------------------
    // Asynchronously decode and cache a sound so a later trigger starts with minimal latency.
    // `data` is copied; no-op for empty data or when already cached / queued.
    void preload(std::string_view name, std::span<const std::uint8_t> data);
    // Synchronous decode into the cache (returns false and sets *error on failure).
    bool preload_sync(std::string_view name, std::span<const std::uint8_t> data, std::string* error = nullptr);
    bool is_decoded(std::string_view name) const;
    // Waits until `name` is decoded, its decode failed, or timeout_ms elapsed. Returns is_decoded().
    bool wait_decoded(std::string_view name, int timeout_ms = 5000) const;
    // Blocking stateless decode of an in-memory buffer (wrapper around decode_audio()).
    static DecodeResult decode_buffer(std::span<const std::uint8_t> data, std::string_view file_name = {});

    // ---- Playback ---------------------------------------------------------------------------
    // Legacy one-file helper (playAsync): stops the current voices/mixer, decodes
    // (synchronously, from cache when possible) and plays one voice. `volume` is the per-voice
    // event volume (clamped 0..4; master volume() still applies on top). Returns false on failure.
    bool play(std::string_view name, std::span<const std::uint8_t> data, float volume = 1.0f,
              bool loop = true, float fade_out_seconds = 0.0f);

    // Triggers one ACT sound event (signal 11). Decodes asynchronously on a cache miss and
    // queues the voice until the PCM is ready. `signal_id != 0` selects client-faithful loop
    // suppression / non-loop retrigger cut per ACT signal instead of per filename.
    void play_event(std::string_view name, std::span<const std::uint8_t> data, int signal_id,
                    float event_volume, bool loop, float fade_sec, bool is_voice, bool high_priority);
    void play_event(std::string_view name, std::span<const std::uint8_t> data, float event_volume,
                    bool loop, float fade_sec, bool is_voice, bool high_priority);

    // Silences every sounding voice, drops queued triggers and flushes the queued output
    // (~46 ms) while keeping the PCM cache, pending decoders and the mixer/device alive.
    void stop_voices();
    // Stops looping / fade-on-change voices when switching to another ACT action; one-shot SFX
    // finish naturally (actionChanged()).
    void action_changed();
    // Stops all voices and the mixer thread, bumps the generation (pending decodes dropped) and
    // closes the output device. Cache and decode worker stay alive.
    void stop();
    int active_voice_count() const;

    // ---- Deterministic mixing (tests / Offline mode) ----------------------------------------
    // Mixes `frames` stereo s16 frames from the current voices into `out` (interleaved L,R;
    // must hold 2*frames samples) and returns the number of frames produced. Mixing happens in
    // <= kBlockFrames chunks with exactly the real-time mixer math (volume, resampling, loops,
    // fades, clipping), so voices finish/fade as if that much audio had been played. Output is
    // silence when no voices are active. Intended for OutputMode::Offline (do not call while a
    // real-time mixer thread is running).
    std::size_t render_pcm(std::int16_t* out, std::size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dnt::audio

#endif // DNT_AUDIO_AUDIO_PLAYER_HPP
