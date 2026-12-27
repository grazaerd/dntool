#ifndef DNT_AUDIO_ACT_AUDIO_HPP
#define DNT_AUDIO_ACT_AUDIO_HPP

// ACT signal-11 (STE_Sound) extraction + wall-clock sound scheduler.
//
// Audio scheduling and transport helpers (configureAudio / scheduleAudio /
// cancelAudioSchedule / triggerSoundEvent) and its transport-bar hooks, built on top of
// dnt::audio::AudioPlayer and the ACT parser in viewers/act.hpp.
//
// Signal 11 slot map:
//   str0 = audio file (.ogg/.wav/.mp3; .wav may be raw MP3 frames)
//   f1   = volume (NaN or <= 0 -> 1.0, capped at 4)
//   f2   = max distance, f3 = min-distance ratio (informational; flat preview ignores 3D)
//   i5   = nRandom chance percent (rand()%100 < nRandom; 0 = NEVER plays -> event dropped)
//   i6   = type (1 = VOICE slot with arbitration, else 3D SFX)
//   i7   = useRandomSound (_a/_b/_c variants)
//   i8   = high priority (voice: cut current voice vs skip new)
//   i9   = loop flag
//   f10  = fade-out seconds on action change (>0 fades when switching action; 0 = never)
//
// Timing: every signal-11 entry fires ONCE when the forward playhead enters
// [startFrame, endFrame) (endFrame exclusive and never stops sound), at wall-clock time
// delay = (startFrame - currentFrame) / (60 * speed) seconds (retail ACT/ANI clock = 60 fps).
// Events are scheduled against wall clock (scheduler thread), not the render loop, so slow
// frames / effect loading cannot delay audio. Reverse playback is silent.
//
// Integration (mirrors MshRenderer):
//   configure(actions, provider)   when the matched ACT action(s) change (preloads + variants;
//                                  fades loops of the previous action via player.action_changed())
//   start(frame, frameCount, speed) when forward playback starts/resumes (schedule(false))
//   pause()                         on Pause / step / stop (cancel + player.stop_voices())
//   seek(target)                    on slider seek (cancel + stop_voices + reschedule if playing)
//   set_reverse(reverse, ...)       on direction toggle (cancel + stop_voices; reverse silent)
//   set_speed(speed, frame)         on speed change (reschedule(false) while playing)
//   on_loop_wrap()                  when the animation wraps to frame 0 (schedule(true))
//   shutdown()                      on dispose (also called by the destructor)
// For a deterministic virtual clock (tests/headless) call set_virtual_clock(true) before
// start() and drive time with advance(seconds); no scheduler thread is used and triggers fire
// at their exact due times.

#include "audio/audio_player.hpp"
#include "viewers/act.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::audio {

inline constexpr int ACT_SOUND_SIGNAL_INDEX = 11;
inline constexpr double ACT_PLAYBACK_FPS = 60.0;

// Resolves an ACT sound file to its bytes; returns an empty vector when the asset is missing
// (ViewerUtils.findAssetBytes returning null / byte[0]. Callers typically bind their PAK
// index lookup by file name here (see test/audio_test.cpp for a PakFile-based provider).
using AssetProvider = std::function<std::vector<std::uint8_t>(const std::string& file_name)>;

// One extracted signal-11 STE_Sound entry.
struct ActSoundEvent {
    int start_frame = 0;
    int end_frame = 0;
    int order = 0;
    int signal_index = 0; // index of the ActSignal inside its action's signals[] (informational)
    int signal_id = 0;    // unique non-zero id per signal instance (dedup/cut key for AudioPlayer)
    std::string file;     // str0 with NULs stripped and ASCII whitespace trimmed
    float volume = 1.0f;  // f1: NaN or <= 0 -> 1.0; capped at 4.0
    float max_distance = 0.0f; // f2 (raw, informational)
    float min_ratio = 0.0f;    // f3 (raw, informational)
    int probability = 100;     // i5 clamped to 1..100 (events with i5 <= 0 are dropped)
    bool is_voice = false;     // i6 == 1
    bool use_random = false;   // i7 != 0 (_a/_b/_c variants)
    bool high_priority = false; // i8 != 0
    bool loop = false;         // i9 != 0
    float fade_sec = 0.0f;     // f10: NaN or <= 0 -> 0
    // Existing variant names resolved for use_random events (in _a, _b, _c order); empty until
    // resolved (configure() / resolve_sound_variants()); when empty the base `file` is played.
    std::vector<std::string> variants;
};

// One fired trigger (for tests / diagnostics; also printed to stderr when set_debug(true)).
struct SoundTrigger {
    int start_frame = 0;
    int signal_id = 0;
    double actual_sec = 0.0;   // seconds after the schedule()/start() cycle start
    double expected_sec = 0.0; // start_frame / (60 * speed)
    std::string file;          // actually triggered file (variant applied)
    bool loop = false;
    bool is_voice = false;
    float volume = 1.0f;
};

// MshRenderer.resolveSoundVariants: if the stem of `file` ends with "_a", "_b" or "_c"
// (case-sensitive, after the last '.'), returns the names base+"_a".."_c"+ext for which
// provider(name) returns non-empty bytes, in _a, _b, _c order; otherwise returns empty.
std::vector<std::string> resolve_sound_variants(std::string_view file, const AssetProvider& provider);

// Extracts all playable signal-11 events of one action (file order; i5 <= 0, empty file name,
// endFrame <= startFrame dropped). `first_signal_id` is assigned to the first kept event, the
// next ones increment by 1. Not sorted (signal file order), matching the reference's loop before sorting.
std::vector<ActSoundEvent> extract_sound_events(const dnt::viewers::ActAction& action, int first_signal_id = 1);

// Extracts events from several actions in order, assigns unique signal ids starting at 1 and
// returns them stably sorted by start_frame (reference: audioEvents.sort(comparing startFrame)).
std::vector<ActSoundEvent> extract_sound_events(const std::vector<const dnt::viewers::ActAction*>& actions);

class ActAudioScheduler {
public:
    // `player` must outlive the scheduler. `player` should be in AudioPlayer::OutputMode::Offline
    // for deterministic tests or OutputMode::Auto for real output.
    explicit ActAudioScheduler(AudioPlayer& player);
    ~ActAudioScheduler();
    ActAudioScheduler(const ActAudioScheduler&) = delete;
    ActAudioScheduler& operator=(const ActAudioScheduler&) = delete;

    // ---- configuration (configureAudio) ------------------------------------------------
    // Cancels the pending schedule, fades loops/fade-on-change voices of the previous action
    // when the action-name key changed (player.action_changed()), extracts the signal-11 events,
    // resolves and preloads all sound files (+ _a/_b/_c variants for i7) via `provider`, and
    // reschedules with freshCycle=true when currently playing. `provider` is only called here
    // (never at trigger time); results (including misses as empty bytes) are cached by
    // normalized full path.
    void configure(const std::vector<const dnt::viewers::ActAction*>& actions, const AssetProvider& provider);
    void configure(const dnt::viewers::ActAction& action, const AssetProvider& provider);
    void configure(std::span<const dnt::viewers::ActAction> actions, const AssetProvider& provider);
    // Drops configured events and cached asset bytes (does not stop the player).
    void clear();

    // Extracted events in schedule order (copy).
    std::vector<ActSoundEvent> events() const;
    // True when bytes were resolved for `file` (or a variant) during configure().
    bool has_asset(std::string_view file) const;
    // True when the AudioPlayer has already decoded `file` (sync preload or finished async).
    bool is_asset_decoded(std::string_view file) const;

    // ---- transport (MshRenderer transport hooks) ---------------------------------------
    // startTimer(): forward play from current_frame; schedule(false).
    void start(float current_frame = 0.0f, int frame_count = 0, float speed = 1.0f);
    // stopTimer(): cancel pending triggers, player.stop_voices(), playback stopped.
    void pause();
    // seekTo(): cancel + stop_voices; reschedule(false) only when playing forward.
    void seek(float target_frame);
    // setPlayback() direction change: cancel + stop_voices; reverse is silent, forward reschedules(false).
    void set_reverse(bool reverse, float current_frame = 0.0f, int frame_count = 0, float speed = 1.0f);
    // Speed slider: reschedule(false) while playing (like the reference, reverse playback stays silent).
    void set_speed(float speed, float current_frame);
    // Animation length changed (frame_count <= 0 means "auto": no upper bound beyond the events).
    void set_frames(int frame_count);
    // Forward animation loop wrap: current frame becomes 0 and schedule(true) re-arms the cycle.
    void on_loop_wrap();
    // Bookkeeping for external frame clocks (does not schedule anything).
    void update_frame_position(float current_frame, int frame_count);

    // ---- low-level (scheduleAudio / cancelAudioSchedule) -------------------------------
    // cancel() first, then schedule the configured events (no-op when not playing, reversed,
    // disposed or no events). Events with start_frame >= currentFrame-1e-3 are scheduled at
    // (start - currentFrame)/(60*speed) s; earlier events only when fresh_cycle or loop (delay 0).
    void schedule(bool fresh_cycle);
    // Bumps the epoch (stale triggers self-drop) and removes all pending triggers.
    void cancel();

    bool playing() const noexcept;
    bool reverse() const noexcept;
    float speed() const noexcept;
    float current_frame() const noexcept;
    int frames() const noexcept;
    int pending_count() const;

    // ---- deterministic virtual clock (no scheduler thread) ----------------------------------
    // Enables/resets the virtual clock (time 0) and cancels pending triggers.
    void set_virtual_clock(bool enabled);
    // Advances virtual time by `seconds`, firing every trigger that becomes due in (due, seq)
    // order at its exact due time (actual_sec = due time - cycle start).
    void advance(double seconds);
    double virtual_time() const noexcept;

    // Deterministic RNG for the i5 probability roll and i7 variant choice (xorshift64*).
    // Default seed is random; set a seed for reproducible schedules.
    void set_rng_seed(std::uint64_t seed);
    // Prints "AUDIO TRIGGER start=.. actual=..s expected=..s file=.. loop=.. voice=.. vol=.." to stderr.
    void set_debug(bool enabled);

    // Trigger log (oldest first) and helpers.
    std::vector<SoundTrigger> triggers() const;
    void clear_triggers();

    // Cancels pending triggers, stops and joins the scheduler thread (idempotent; the scheduler
    // can be reconfigured and started again afterwards).
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dnt::audio

#endif // DNT_AUDIO_ACT_AUDIO_HPP
