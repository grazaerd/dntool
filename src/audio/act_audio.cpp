#include "audio/act_audio.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace dnt::audio {

namespace {

std::string trim_ascii(std::string_view text)
{
    // String.trim(): strips chars <= U+0020 from both ends.
    std::size_t b = 0;
    std::size_t e = text.size();
    while (b < e && static_cast<unsigned char>(text[b]) <= 0x20) ++b;
    while (e > b && static_cast<unsigned char>(text[e - 1]) <= 0x20) --e;
    return std::string(text.substr(b, e - b));
}

// MshRenderer.normAudioKey: trim, '/' -> '\', lowercase; keeps the full path (unlike
// AudioPlayer.normKey which keeps only the basename) so the scheduler's asset map is keyed by
// the ACT-provided path.
std::string norm_asset_path(std::string_view text)
{
    const std::string t = trim_ascii(text);
    std::string out;
    out.reserve(t.size());
    for (char c : t) {
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        out.push_back(c);
    }
    return out;
}

bool is_variant_stem(std::string_view stem) noexcept
{
    if (stem.size() < 2) return false;
    const std::size_t n = stem.size();
    return stem[n - 2] == '_' && (stem[n - 1] == 'a' || stem[n - 1] == 'b' || stem[n - 1] == 'c');
}

} // namespace

std::vector<std::string> resolve_sound_variants(std::string_view file, const AssetProvider& provider)
{
    std::vector<std::string> out;
    const std::string f(file);
    const std::size_t dot = f.rfind('.');
    if (dot != std::string::npos && dot > 0) {
        const std::string stem = f.substr(0, dot);
        const std::string ext = f.substr(dot);
        if (is_variant_stem(stem)) {
            const std::string base = stem.substr(0, stem.size() - 2);
            for (const char* suffix : {"_a", "_b", "_c"}) {
                const std::string candidate = base + suffix + ext;
                if (provider) {
                    const std::vector<std::uint8_t> bytes = provider(candidate);
                    if (!bytes.empty()) out.push_back(candidate);
                }
            }
        }
    }
    return out;
}

std::vector<ActSoundEvent> extract_sound_events(const dnt::viewers::ActAction& action, int first_signal_id)
{
    std::vector<ActSoundEvent> out;
    int next_id = first_signal_id;
    int sig_index = 0;
    for (const dnt::viewers::ActSignal& s : action.signals) {
        const int index_in_action = sig_index++;
        if (s.signal_index != ACT_SOUND_SIGNAL_INDEX) continue;
        if (s.end_frame <= s.start_frame) continue;
        const std::string* sp = s.string_at_slot(0);
        if (sp == nullptr) continue;
        std::string file;
        file.reserve(sp->size());
        for (char c : *sp) {
            if (c != '\0') file.push_back(c);
        }
        file = trim_ascii(file);
        if (file.empty()) continue;
        const int prob = s.data_int(5);
        // DnActionSignalImp.cpp:773: rand()%100 < nRandom; 0 = never play.
        if (prob <= 0) continue;

        ActSoundEvent ev;
        ev.start_frame = s.start_frame;
        ev.end_frame = s.end_frame;
        ev.order = s.order;
        ev.signal_index = index_in_action;
        ev.signal_id = next_id++;
        ev.file = std::move(file);
        const float vol = s.data_float(1);
        ev.volume = (std::isnan(vol) || vol <= 0.0f) ? 1.0f : std::min(4.0f, vol);
        ev.max_distance = s.data_float(2);
        ev.min_ratio = s.data_float(3);
        ev.probability = std::min(100, prob);
        ev.is_voice = s.data_int(6) == 1;
        ev.use_random = s.data_int(7) != 0;
        ev.high_priority = s.data_int(8) != 0;
        ev.loop = s.data_int(9) != 0;
        const float fd = s.data_float(10);
        ev.fade_sec = (std::isnan(fd) || fd <= 0.0f) ? 0.0f : fd;
        out.push_back(std::move(ev));
    }
    return out;
}

std::vector<ActSoundEvent> extract_sound_events(const std::vector<const dnt::viewers::ActAction*>& actions)
{
    std::vector<ActSoundEvent> out;
    int next_id = 1;
    for (const dnt::viewers::ActAction* action : actions) {
        if (action == nullptr) continue;
        std::vector<ActSoundEvent> part = extract_sound_events(*action, next_id);
        next_id += static_cast<int>(part.size());
        for (ActSoundEvent& ev : part) out.push_back(std::move(ev));
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const ActSoundEvent& a, const ActSoundEvent& b) { return a.start_frame < b.start_frame; });
    return out;
}

// ---------------------------------------------------------------------------------------------
// ActAudioScheduler::Impl
// ---------------------------------------------------------------------------------------------
struct ActAudioScheduler::Impl {
    struct PendingTrigger {
        std::uint64_t epoch = 0;
        std::uint64_t seq = 0;
        ActSoundEvent ev;
        double speed = 1.0;
        std::chrono::steady_clock::time_point due; // real-clock due time
        double due_v = 0.0;                        // virtual-clock due time
    };

    explicit Impl(AudioPlayer& aplayer) : player(aplayer)
    {
        std::random_device rd;
        std::uint64_t seed = (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
        seed ^= static_cast<std::uint64_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count());
        rng_state = seed != 0 ? seed : 0x9E3779B97F4A7C15ull;
    }
    ~Impl() { shutdown(); }

    void shutdown();
    void scheduler_main();
    void start_thread_locked();
    void cancel_locked();
    void schedule_locked(bool fresh_cycle);
    void fire_event_locked(const PendingTrigger& pt);
    void cache_and_preload_locked(const std::string& file, const AssetProvider& provider);
    int effective_frames_locked() const;

    std::uint64_t rng_next()
    {
        // xorshift64*
        std::uint64_t x = rng_state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        rng_state = x;
        return x * 2685821657736338717ull;
    }
    double rng_unit() { return static_cast<double>(rng_next() >> 11) * (1.0 / 9007199254740992.0); }

    AudioPlayer& player;

    mutable std::mutex m;
    std::condition_variable cv;
    std::thread thread;
    bool thread_started = false;
    bool stop_thread = false;
    bool disposed = false;

    std::vector<ActSoundEvent> events;
    std::unordered_map<std::string, std::vector<std::uint8_t>> audio_bytes;
    std::unordered_set<std::string> missing_logged;
    std::string action_key;
    bool has_action_key = false;

    bool playing = false;
    bool reverse = false;
    float speed = 1.0f;
    float current_frame = 0.0f;
    int frames = 0;

    std::uint64_t epoch = 0;
    std::uint64_t seq = 0;
    std::vector<PendingTrigger> pending;
    std::vector<SoundTrigger> trigger_log;
    bool debug = false;

    bool virtual_clock = false;
    double vnow = 0.0;
    double cycle_start_v = 0.0;
    std::chrono::steady_clock::time_point cycle_start_rt{};

    std::uint64_t rng_state = 0x9E3779B97F4A7C15ull;
};

int ActAudioScheduler::Impl::effective_frames_locked() const
{
    if (frames > 0) return std::max(1, frames);
    int best = 1;
    for (const ActSoundEvent& ev : events) {
        if (ev.end_frame > best) best = ev.end_frame;
    }
    return best;
}

void ActAudioScheduler::Impl::cancel_locked()
{
    ++epoch;
    pending.clear();
    cv.notify_all();
}

void ActAudioScheduler::Impl::start_thread_locked()
{
    if (thread_started) return;
    stop_thread = false;
    thread_started = true;
    thread = std::thread([this]() { scheduler_main(); });
}

void ActAudioScheduler::Impl::shutdown()
{
    {
        std::lock_guard<std::mutex> lk(m);
        disposed = true;
        ++epoch;
        pending.clear();
        stop_thread = true;
        cv.notify_all();
    }
    if (thread.joinable()) thread.join();
    std::lock_guard<std::mutex> lk(m);
    thread_started = false;
}

void ActAudioScheduler::Impl::cache_and_preload_locked(const std::string& file, const AssetProvider& provider)
{
    const std::string key = norm_asset_path(file);
    if (audio_bytes.find(key) != audio_bytes.end()) return;
    std::vector<std::uint8_t> bytes;
    if (provider) bytes = provider(file);
    if (!bytes.empty()) player.preload(file, bytes);
    audio_bytes.emplace(key, std::move(bytes));
}

void ActAudioScheduler::Impl::schedule_locked(bool fresh_cycle)
{
    cancel_locked();
    if (events.empty() || !playing || disposed || reverse) return;
    const float cur = current_frame;
    const double sp = std::max(0.01, static_cast<double>(speed));
    const int fr = effective_frames_locked();
    const std::uint64_t ep = epoch;
    const auto now_rt = std::chrono::steady_clock::now();
    const double now_v = vnow;
    if (virtual_clock) cycle_start_v = now_v;
    else cycle_start_rt = now_rt;
    for (const ActSoundEvent& ev : events) {
        if (ev.start_frame >= ev.end_frame) continue;
        if (ev.start_frame >= fr) continue;
        double delta_frames;
        if (static_cast<float>(ev.start_frame) >= cur - 1e-3f) {
            delta_frames = std::max(0.0, static_cast<double>(ev.start_frame) - static_cast<double>(cur));
        } else if (fresh_cycle || ev.loop) {
            delta_frames = 0.0; // loop beds re-arm on resume/seek/speed change / fresh cycle
        } else {
            continue; // resume/pause mid-action: don't replay already-passed one-shots
        }
        const double delay = delta_frames / (ACT_PLAYBACK_FPS * sp);
        PendingTrigger pt;
        pt.epoch = ep;
        pt.seq = seq++;
        pt.ev = ev;
        pt.speed = sp;
        if (virtual_clock) {
            pt.due_v = now_v + delay;
        } else {
            pt.due = now_rt + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                 std::chrono::duration<double>(delay));
        }
        pending.push_back(std::move(pt));
    }
    if (!virtual_clock) start_thread_locked();
    cv.notify_all();
}

void ActAudioScheduler::Impl::fire_event_locked(const PendingTrigger& pt)
{
    if (disposed || pt.epoch != epoch) return;
    const ActSoundEvent& ev = pt.ev;
    if (ev.probability < 100) {
        if (rng_unit() * 100.0 >= static_cast<double>(ev.probability)) return;
    }
    std::string file = ev.file;
    if (ev.use_random && !ev.variants.empty()) {
        std::size_t idx = static_cast<std::size_t>(rng_unit() * static_cast<double>(ev.variants.size()));
        if (idx >= ev.variants.size()) idx = ev.variants.size() - 1;
        file = ev.variants[idx];
    }
    const std::string key = norm_asset_path(file);
    const auto it = audio_bytes.find(key);
    if (it == audio_bytes.end()) {
        if (missing_logged.insert(key).second) {
            std::fprintf(stderr, "ACT sound not found: %s\n", file.c_str());
        }
        return;
    }
    if (it->second.empty()) return; // resolved as missing by the provider
    double actual;
    if (virtual_clock) {
        actual = pt.due_v - cycle_start_v;
    } else {
        actual = std::chrono::duration<double>(std::chrono::steady_clock::now() - cycle_start_rt).count();
    }
    SoundTrigger tr;
    tr.start_frame = ev.start_frame;
    tr.signal_id = ev.signal_id;
    tr.actual_sec = actual;
    tr.expected_sec = static_cast<double>(ev.start_frame) / (ACT_PLAYBACK_FPS * pt.speed);
    tr.file = file;
    tr.loop = ev.loop;
    tr.is_voice = ev.is_voice;
    tr.volume = ev.volume;
    trigger_log.push_back(tr);
    if (debug) {
        std::fprintf(stderr, "AUDIO TRIGGER start=%d actual=%.3fs expected=%.3fs file=%s loop=%d voice=%d vol=%.2f\n",
                     ev.start_frame, actual, tr.expected_sec, file.c_str(), ev.loop ? 1 : 0, ev.is_voice ? 1 : 0,
                     static_cast<double>(ev.volume));
    }
    // AudioPlayer.playEvent(file, bytes, signalId, volume, loop, fadeSec, isVoice, highPriority).
    player.play_event(file, it->second, ev.signal_id, ev.volume, ev.loop, ev.fade_sec, ev.is_voice, ev.high_priority);
}

void ActAudioScheduler::Impl::scheduler_main()
{
    std::unique_lock<std::mutex> lk(m);
    for (;;) {
        if (stop_thread) break;
        if (pending.empty()) {
            cv.wait(lk);
            continue;
        }
        auto it = std::min_element(pending.begin(), pending.end(), [](const PendingTrigger& a, const PendingTrigger& b) {
            if (a.due != b.due) return a.due < b.due;
            return a.seq < b.seq;
        });
        const auto now = std::chrono::steady_clock::now();
        if (now < it->due) {
            cv.wait_until(lk, it->due);
            continue;
        }
        PendingTrigger pt = std::move(*it);
        pending.erase(it);
        if (pt.epoch != epoch || disposed) continue; // stale trigger after pause/seek/reverse/reschedule
        fire_event_locked(pt);
    }
}

// ---------------------------------------------------------------------------------------------
// ActAudioScheduler
// ---------------------------------------------------------------------------------------------
ActAudioScheduler::ActAudioScheduler(AudioPlayer& player) : impl_(std::make_unique<Impl>(player)) {}

ActAudioScheduler::~ActAudioScheduler()
{
    shutdown();
}

void ActAudioScheduler::configure(const std::vector<const dnt::viewers::ActAction*>& actions, const AssetProvider& provider)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.disposed = false;
    p.cancel_locked();
    std::string new_key;
    for (const dnt::viewers::ActAction* a : actions) {
        if (a) new_key += a->name;
        new_key += '|';
    }
    if (p.has_action_key && p.action_key != new_key) {
        p.player.action_changed();
    }
    p.action_key = new_key;
    p.has_action_key = true;
    p.events = extract_sound_events(actions);
    // reference: cacheAndPreload(ev.file); if (ev.useRandom) resolveSoundVariants(ev.file) (which also
    // caches/preloads _a/_b/_c candidates and keeps the ones with non-empty bytes).
    for (ActSoundEvent& ev : p.events) {
        p.cache_and_preload_locked(ev.file, provider);
        if (!ev.use_random) continue;
        const std::size_t dot = ev.file.rfind('.');
        if (dot == std::string::npos || dot == 0) continue;
        const std::string stem = ev.file.substr(0, dot);
        const std::string ext = ev.file.substr(dot);
        if (!is_variant_stem(stem)) continue;
        const std::string base = stem.substr(0, stem.size() - 2);
        for (const char* suffix : {"_a", "_b", "_c"}) {
            const std::string candidate = base + suffix + ext;
            p.cache_and_preload_locked(candidate, provider);
            const auto it = p.audio_bytes.find(norm_asset_path(candidate));
            if (it != p.audio_bytes.end() && !it->second.empty()) ev.variants.push_back(candidate);
        }
    }
    if (p.playing) p.schedule_locked(true);
}

void ActAudioScheduler::configure(const dnt::viewers::ActAction& action, const AssetProvider& provider)
{
    configure(std::vector<const dnt::viewers::ActAction*>{&action}, provider);
}

void ActAudioScheduler::configure(std::span<const dnt::viewers::ActAction> actions, const AssetProvider& provider)
{
    std::vector<const dnt::viewers::ActAction*> ptrs;
    ptrs.reserve(actions.size());
    for (const dnt::viewers::ActAction& a : actions) ptrs.push_back(&a);
    configure(ptrs, provider);
}

void ActAudioScheduler::clear()
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.cancel_locked();
    p.events.clear();
    p.audio_bytes.clear();
    p.missing_logged.clear();
    p.action_key.clear();
    p.has_action_key = false;
}

std::vector<ActSoundEvent> ActAudioScheduler::events() const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.events;
}

bool ActAudioScheduler::has_asset(std::string_view file) const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    const auto it = p.audio_bytes.find(norm_asset_path(file));
    return it != p.audio_bytes.end() && !it->second.empty();
}

bool ActAudioScheduler::is_asset_decoded(std::string_view file) const
{
    Impl& p = *impl_;
    // The player's cache is keyed by basename; p.events etc. are not needed to validate.
    return p.player.is_decoded(file);
}

void ActAudioScheduler::start(float current_frame, int frame_count, float speed)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.disposed = false;
    p.playing = true;
    p.reverse = false;
    p.current_frame = current_frame;
    p.frames = frame_count;
    p.speed = std::max(0.01f, speed);
    p.schedule_locked(false);
}

void ActAudioScheduler::pause()
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.cancel_locked();
    p.player.stop_voices();
    p.playing = false;
    p.reverse = false;
}

void ActAudioScheduler::seek(float target_frame)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.cancel_locked();
    p.player.stop_voices();
    p.current_frame = target_frame;
    if (p.playing && !p.reverse) p.schedule_locked(false);
}

void ActAudioScheduler::set_reverse(bool reverse, float current_frame, int frame_count, float speed)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.current_frame = current_frame;
    p.frames = frame_count;
    p.speed = std::max(0.01f, speed);
    p.cancel_locked();
    p.player.stop_voices();
    p.playing = true;
    p.reverse = reverse;
    if (!reverse) p.schedule_locked(false);
}

void ActAudioScheduler::set_speed(float speed, float current_frame)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.speed = std::max(0.01f, speed);
    p.current_frame = current_frame;
    if (p.playing) p.schedule_locked(false);
}

void ActAudioScheduler::set_frames(int frame_count)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.frames = frame_count;
}

void ActAudioScheduler::on_loop_wrap()
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.current_frame = 0.0f;
    p.schedule_locked(true);
}

void ActAudioScheduler::update_frame_position(float current_frame, int frame_count)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.current_frame = current_frame;
    p.frames = frame_count;
}

void ActAudioScheduler::schedule(bool fresh_cycle)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.schedule_locked(fresh_cycle);
}

void ActAudioScheduler::cancel()
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.cancel_locked();
}

bool ActAudioScheduler::playing() const noexcept
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.playing;
}

bool ActAudioScheduler::reverse() const noexcept
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.reverse;
}

float ActAudioScheduler::speed() const noexcept
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.speed;
}

float ActAudioScheduler::current_frame() const noexcept
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.current_frame;
}

int ActAudioScheduler::frames() const noexcept
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.frames;
}

int ActAudioScheduler::pending_count() const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    int n = 0;
    for (const Impl::PendingTrigger& pt : p.pending) {
        if (pt.epoch == p.epoch) ++n;
    }
    return n;
}

void ActAudioScheduler::set_virtual_clock(bool enabled)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.cancel_locked();
    p.virtual_clock = enabled;
    p.vnow = 0.0;
    p.cycle_start_v = 0.0;
}

void ActAudioScheduler::advance(double seconds)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    if (!p.virtual_clock) return;
    const double target = p.vnow + std::max(0.0, seconds);
    for (;;) {
        auto it = p.pending.end();
        for (auto i = p.pending.begin(); i != p.pending.end(); ++i) {
            if (it == p.pending.end() || i->due_v < it->due_v || (i->due_v == it->due_v && i->seq < it->seq)) it = i;
        }
        if (it == p.pending.end() || it->due_v > target) break;
        if (it->epoch != p.epoch) {
            p.pending.erase(it);
            continue;
        }
        Impl::PendingTrigger pt = std::move(*it);
        p.pending.erase(it);
        p.vnow = pt.due_v; // fire at its exact due time (discrete-event simulation)
        p.fire_event_locked(pt);
    }
    p.vnow = target;
}

double ActAudioScheduler::virtual_time() const noexcept
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.vnow;
}

void ActAudioScheduler::set_rng_seed(std::uint64_t seed)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.rng_state = seed != 0 ? seed : 0x9E3779B97F4A7C15ull;
}

void ActAudioScheduler::set_debug(bool enabled)
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.debug = enabled;
}

std::vector<SoundTrigger> ActAudioScheduler::triggers() const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.trigger_log;
}

void ActAudioScheduler::clear_triggers()
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    p.trigger_log.clear();
}

void ActAudioScheduler::shutdown()
{
    if (impl_) impl_->shutdown();
}

} // namespace dnt::audio
