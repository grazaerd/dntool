#include "audio/audio_player.hpp"
#include "ui/precise_sleep.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace dnt::audio {

std::string norm_audio_key(std::string_view name)
{
    // normKey: trim (chars <= ' '), '/' -> '\', lowercase, basename after the last '\'.
    std::size_t b = 0;
    std::size_t e = name.size();
    while (b < e && static_cast<unsigned char>(name[b]) <= 0x20) ++b;
    while (e > b && static_cast<unsigned char>(name[e - 1]) <= 0x20) --e;
    std::string n;
    n.reserve(e - b);
    for (std::size_t i = b; i < e; ++i) {
        char c = name[i];
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        n.push_back(c);
    }
    const std::size_t sl = n.rfind('\\');
    if (sl != std::string::npos) n.erase(0, sl + 1);
    return n;
}

namespace {

// ---------------------------------------------------------------------------------------------
// waveOut backend (winmm.dll is loaded dynamically: no import library / CMake link change).
// ---------------------------------------------------------------------------------------------
using WaveOutOpenFn = MMRESULT(WINAPI*)(HWAVEOUT*, UINT, const WAVEFORMATEX*, DWORD_PTR, DWORD_PTR, DWORD);
using WaveOutCloseFn = MMRESULT(WINAPI*)(HWAVEOUT);
using WaveOutPrepareHeaderFn = MMRESULT(WINAPI*)(HWAVEOUT, LPWAVEHDR, UINT);
using WaveOutUnprepareHeaderFn = MMRESULT(WINAPI*)(HWAVEOUT, LPWAVEHDR, UINT);
using WaveOutWriteFn = MMRESULT(WINAPI*)(HWAVEOUT, LPWAVEHDR, UINT);
using WaveOutResetFn = MMRESULT(WINAPI*)(HWAVEOUT);

struct WinMmApi {
    WaveOutOpenFn open = nullptr;
    WaveOutCloseFn close = nullptr;
    WaveOutPrepareHeaderFn prepare = nullptr;
    WaveOutUnprepareHeaderFn unprepare = nullptr;
    WaveOutWriteFn write = nullptr;
    WaveOutResetFn reset = nullptr;
    bool loaded = false;

    WinMmApi()
    {
        HMODULE mod = LoadLibraryW(L"winmm.dll");
        if (!mod) return;
        open = reinterpret_cast<WaveOutOpenFn>(reinterpret_cast<void*>(GetProcAddress(mod, "waveOutOpen")));
        close = reinterpret_cast<WaveOutCloseFn>(reinterpret_cast<void*>(GetProcAddress(mod, "waveOutClose")));
        prepare = reinterpret_cast<WaveOutPrepareHeaderFn>(reinterpret_cast<void*>(GetProcAddress(mod, "waveOutPrepareHeader")));
        unprepare = reinterpret_cast<WaveOutUnprepareHeaderFn>(reinterpret_cast<void*>(GetProcAddress(mod, "waveOutUnprepareHeader")));
        write = reinterpret_cast<WaveOutWriteFn>(reinterpret_cast<void*>(GetProcAddress(mod, "waveOutWrite")));
        reset = reinterpret_cast<WaveOutResetFn>(reinterpret_cast<void*>(GetProcAddress(mod, "waveOutReset")));
        loaded = open && close && prepare && unprepare && write && reset;
    }
};

const WinMmApi& winmm_api()
{
    static const WinMmApi api; // thread-safe magic-static init; the module stays loaded for the process
    return api;
}

class WaveOutDevice {
public:
    static constexpr int kBuffers = 4; // 4 x 512 frames = 46 ms of queued audio (line buffer 8192 B)

    WaveOutDevice() = default;
    ~WaveOutDevice() { close(); }
    WaveOutDevice(const WaveOutDevice&) = delete;
    WaveOutDevice& operator=(const WaveOutDevice&) = delete;

    bool open(int rate, int channels, int frames_per_block)
    {
        close();
        const WinMmApi& api = winmm_api();
        if (!api.loaded) return false;
        api_ = &api;
        bytes_ = static_cast<DWORD>(frames_per_block * channels * 2);
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event_) return false;

        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = static_cast<WORD>(channels);
        fmt.nSamplesPerSec = static_cast<DWORD>(rate);
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = static_cast<WORD>(channels * 2);
        fmt.nAvgBytesPerSec = static_cast<DWORD>(rate) * fmt.nBlockAlign;
        fmt.cbSize = 0;

        MMRESULT mr = api_->open(&hwo_, WAVE_MAPPER, &fmt, reinterpret_cast<DWORD_PTR>(event_), 0, CALLBACK_EVENT);
        if (mr != MMSYSERR_NOERROR) {
            hwo_ = nullptr;
            mr = api_->open(&hwo_, 0, &fmt, reinterpret_cast<DWORD_PTR>(event_), 0, CALLBACK_EVENT);
            if (mr != MMSYSERR_NOERROR) {
                hwo_ = nullptr;
                CloseHandle(event_);
                event_ = nullptr;
                return false;
            }
        }
        for (int i = 0; i < kBuffers; ++i) {
            data_[i].assign(bytes_, 0);
            std::memset(&hdr_[i], 0, sizeof(WAVEHDR));
            hdr_[i].lpData = reinterpret_cast<LPSTR>(data_[i].data());
            hdr_[i].dwBufferLength = bytes_;
            if (api_->prepare(hwo_, &hdr_[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
                close();
                return false;
            }
            prepared_[i] = true;
            inflight_[i] = false;
        }
        next_ = 0;
        return true;
    }

    bool is_open() const noexcept { return hwo_ != nullptr; }

    // Queues one block. Waits (bounded) for the chosen ring slot to finish playing.
    bool write(const std::int16_t* pcm)
    {
        if (!hwo_ || !api_) return false;
        const int slot = next_;
        for (int spin = 0; spin < 250 && inflight_[slot]; ++spin) {
            if (hdr_[slot].dwFlags & WHDR_DONE) break;
            WaitForSingleObject(event_, 20);
        }
        if (inflight_[slot]) {
            if (hdr_[slot].dwFlags & WHDR_DONE) {
                inflight_[slot] = false;
            } else {
                return false; // device stalled / lost
            }
        }
        std::memcpy(data_[slot].data(), pcm, bytes_);
        hdr_[slot].dwBufferLength = bytes_;
        hdr_[slot].dwFlags &= ~static_cast<DWORD>(WHDR_DONE);
        const MMRESULT mr = api_->write(hwo_, &hdr_[slot], sizeof(WAVEHDR));
        if (mr != MMSYSERR_NOERROR) return false;
        inflight_[slot] = true;
        next_ = (next_ + 1) % kBuffers;
        return true;
    }

    // Drops all queued audio immediately (flush on stopVoices).
    void flush()
    {
        if (!hwo_ || !api_) return;
        api_->reset(hwo_);
        for (int i = 0; i < kBuffers; ++i) {
            if (!inflight_[i]) continue;
            for (int spin = 0; spin < 100 && !(hdr_[i].dwFlags & WHDR_DONE); ++spin) dntui::precise_sleep(0.001);
            inflight_[i] = false;
        }
        next_ = 0;
    }

    void close()
    {
        if (hwo_ && api_) {
            api_->reset(hwo_);
            for (int i = 0; i < kBuffers; ++i) {
                if (!prepared_[i]) continue;
                for (int spin = 0; spin < 200 && !(hdr_[i].dwFlags & WHDR_DONE); ++spin) dntui::precise_sleep(0.001);
                api_->unprepare(hwo_, &hdr_[i], sizeof(WAVEHDR));
                prepared_[i] = false;
                inflight_[i] = false;
            }
            api_->close(hwo_);
        }
        hwo_ = nullptr;
        api_ = nullptr;
        if (event_) {
            CloseHandle(event_);
            event_ = nullptr;
        }
    }

private:
    const WinMmApi* api_ = nullptr;
    HWAVEOUT hwo_ = nullptr;
    HANDLE event_ = nullptr;
    WAVEHDR hdr_[kBuffers]{};
    bool prepared_[kBuffers]{};
    bool inflight_[kBuffers]{};
    std::vector<std::uint8_t> data_[kBuffers];
    int next_ = 0;
    DWORD bytes_ = 0;
};

} // namespace

// ---------------------------------------------------------------------------------------------
// AudioPlayer::Impl
// ---------------------------------------------------------------------------------------------
struct AudioPlayer::Impl {
    struct Voice {
        std::string name;
        std::string key;
        int signalId = 0;
        std::shared_ptr<const DecodedAudio> audio;
        double pos = 0.0;
        double step = 1.0;
        float eventVolume = 1.0f;
        bool loop = false;
        bool isVoice = false;
        bool highPriority = false;
        float fadeOnChangeSec = 0.0f;
        bool fading = false;
        float fadeElapsed = 0.0f;
        float fadeDuration = 0.0f;
        bool done = false;
    };

    struct Pending {
        std::string name;
        std::string key;
        int signalId = 0;
        float eventVolume = 1.0f;
        bool loop = false;
        float fadeSec = 0.0f;
        bool isVoice = false;
        bool highPriority = false;
    };

    struct DecodeJob {
        std::string name;
        std::string key;
        std::vector<std::uint8_t> data;
        std::uint64_t gen = 0;
    };

    explicit Impl(OutputMode m) : mode(m) { wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr); }
    ~Impl()
    {
        if (wake_event_) CloseHandle(wake_event_);
    }

    // Helpers (static members so they can name the private nested type).
    static float sample_at(const DecodedAudio& a, int frame, int ch, int channels) noexcept;
    static bool add_voice_locked(Impl& p, const std::string& name, const std::string& key, int signalId,
                                 const std::shared_ptr<const DecodedAudio>& audio, float eventVolume, bool loop,
                                 float fadeSec, bool isVoice, bool highPriority);
    static void mix_block_locked(Impl& p, std::int16_t* out, int frames);
    static void ensure_mixer(Impl& p);
    static void decode_loop(Impl& p);
    static void put_cache_locked(Impl& p, const std::string& key, const std::shared_ptr<const DecodedAudio>& audio);
    void mixer_main(std::uint64_t gen);

    OutputMode mode = OutputMode::Auto;
    std::atomic<float> volume{kDefaultVolume};
    std::atomic<std::uint64_t> generation{0};

    // Decode worker + shared state (voices, pending, cache, mixing).
    mutable std::mutex m;
    std::condition_variable decode_done_cv;
    std::condition_variable jobs_cv;
    std::deque<DecodeJob> jobs;
    std::thread decode_thread;
    bool decode_stop = false;

    std::vector<Voice> voices;
    std::unordered_map<std::string, std::vector<Pending>> pending;
    std::unordered_map<std::string, std::shared_ptr<const DecodedAudio>> cache;
    std::size_t cached_bytes = 0;
    std::unordered_set<std::string> decoding;
    std::unordered_set<std::string> failed_logged;
    std::string current_name;

    // Mixer thread.
    std::mutex mixer_m;
    std::thread mixer_thread;
    std::atomic<bool> mixer_running{false};
    std::uint64_t mixer_gen = 0;
    std::atomic<bool> flush_requested{false};
    HANDLE wake_event_ = nullptr;
    std::atomic<bool> device_active{false};
    mutable std::mutex status_m;
    std::string status = "not started";
};

// ---------------------------------------------------------------------------------------------
// Impl helpers
// ---------------------------------------------------------------------------------------------
float AudioPlayer::Impl::sample_at(const DecodedAudio& a, int frame, int ch, int channels) noexcept
{
    const std::size_t idx = static_cast<std::size_t>(frame) * static_cast<std::size_t>(channels) + static_cast<std::size_t>(ch);
    if (idx >= a.pcm.size()) return 0.0f;
    return static_cast<float>(a.pcm[idx]) / 32768.0f;
}

// Port of AudioPlayer.addVoiceLocked.
bool AudioPlayer::Impl::add_voice_locked(Impl& p, const std::string& name, const std::string& key, int signalId,
                                         const std::shared_ptr<const DecodedAudio>& audio, float eventVolume, bool loop,
                                         float fadeSec, bool isVoice, bool highPriority)
{
    if (!audio || audio->pcm.size() < 2) return false;
    // Voice slot arbitration.
    if (isVoice) {
        for (int i = static_cast<int>(p.voices.size()) - 1; i >= 0; --i) {
            Voice& v = p.voices[static_cast<std::size_t>(i)];
            if (v.isVoice && !v.done && !v.fading) {
                if (highPriority) {
                    v.done = true;
                } else {
                    return false; // skip new low-priority voice while one is active
                }
            }
        }
    }
    // Client dedups/cuts 3D sounds per signal instance (actionIndex, signalIndex), not filename,
    // so two signals referencing the same .wav do not cancel each other.
    const bool bySignal = signalId != 0;
    if (loop) {
        for (const Voice& v : p.voices) {
            const bool same = bySignal ? (v.signalId == signalId) : (v.key == key);
            if (!v.done && !v.fading && v.loop && same) return false; // looping sound already running
        }
    } else if (!isVoice) {
        // Re-triggering a non-loop 3D SFX cuts the old instance of the same signal.
        for (Voice& v : p.voices) {
            const bool same = bySignal ? (v.signalId == signalId) : (v.key == key);
            if (!v.done && !v.loop && !v.isVoice && same) v.done = true;
        }
    }
    Voice v;
    v.name = name;
    v.key = key;
    v.signalId = signalId;
    v.audio = audio;
    v.pos = 0.0;
    v.step = static_cast<double>(audio->sample_rate) / static_cast<double>(AudioPlayer::kOutputRate);
    v.eventVolume = std::max(0.0f, std::min(4.0f, eventVolume));
    v.loop = loop;
    v.isVoice = isVoice;
    v.highPriority = highPriority;
    v.fadeOnChangeSec = std::max(0.0f, fadeSec);
    p.voices.push_back(std::move(v));
    p.current_name = name;
    return true;
}

// Port of AudioPlayer.mixBlock (frame count <= kBlockFrames; fade time advances by
// frames / 44100, identical to the reference's blockSec for its 512-frame blocks).
void AudioPlayer::Impl::mix_block_locked(Impl& p, std::int16_t* out, int frames)
{
    float mixL[AudioPlayer::kBlockFrames];
    float mixR[AudioPlayer::kBlockFrames];
    if (frames <= 0) return;
    if (frames > AudioPlayer::kBlockFrames) frames = AudioPlayer::kBlockFrames;
    std::fill_n(mixL, frames, 0.0f);
    std::fill_n(mixR, frames, 0.0f);
    const float global = p.volume.load(std::memory_order_relaxed);
    const float blockSec = static_cast<float>(frames) / static_cast<float>(AudioPlayer::kOutputRate);

    for (int vi = static_cast<int>(p.voices.size()) - 1; vi >= 0; --vi) {
        Voice& v = p.voices[static_cast<std::size_t>(vi)];
        if (v.done) {
            p.voices.erase(p.voices.begin() + vi);
            continue;
        }
        const DecodedAudio& a = *v.audio;
        const int ch = std::max(1, a.channels);
        // a.pcm holds interleaved 16-bit SAMPLES (the reference's byte[] holds 2 bytes per sample).
        const std::int64_t nFrames = static_cast<std::int64_t>(a.pcm.size()) / ch;
        if (nFrames <= 0) {
            p.voices.erase(p.voices.begin() + vi);
            continue;
        }
        float fadeGain = 1.0f;
        if (v.fading) {
            const float rem = std::max(0.0f, 1.0f - v.fadeElapsed / std::max(0.001f, v.fadeDuration));
            fadeGain = rem;
        }
        const float gain = global * v.eventVolume * fadeGain;
        double pos = v.pos;
        for (int f = 0; f < frames; ++f) {
            if (pos >= static_cast<double>(nFrames)) {
                if (v.loop) {
                    pos = std::fmod(pos, static_cast<double>(nFrames));
                } else {
                    v.done = true;
                    break;
                }
            }
            const int i0 = static_cast<int>(pos);
            const float frac = static_cast<float>(pos - static_cast<double>(i0));
            int i1 = i0 + 1;
            if (i1 >= nFrames) i1 = v.loop ? 0 : i0;
            float l0, r0, l1, r1;
            if (a.channels <= 1) {
                l0 = r0 = sample_at(a, i0, 0, 1);
                l1 = r1 = sample_at(a, i1, 0, 1);
            } else {
                l0 = sample_at(a, i0, 0, a.channels);
                r0 = sample_at(a, i0, 1, a.channels);
                l1 = sample_at(a, i1, 0, a.channels);
                r1 = sample_at(a, i1, 1, a.channels);
            }
            mixL[f] += (l0 + (l1 - l0) * frac) * gain;
            mixR[f] += (r0 + (r1 - r0) * frac) * gain;
            pos += v.step;
        }
        v.pos = pos;
        if (v.fading) {
            v.fadeElapsed += blockSec;
            if (v.fadeElapsed >= v.fadeDuration) v.done = true;
        }
        if (v.done) p.voices.erase(p.voices.begin() + vi);
    }

    for (int f = 0; f < frames; ++f) {
        int l = static_cast<int>(mixL[f] * 32767.0f);
        int r = static_cast<int>(mixR[f] * 32767.0f);
        if (l > 32767) l = 32767;
        else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767;
        else if (r < -32768) r = -32768;
        out[2 * f] = static_cast<std::int16_t>(l);
        out[2 * f + 1] = static_cast<std::int16_t>(r);
    }
}

void AudioPlayer::Impl::ensure_mixer(Impl& p)
{
    if (p.mode == OutputMode::Offline) return;
    {
        std::lock_guard<std::mutex> lk(p.m);
        bool any = false;
        for (const auto& v : p.voices) {
            if (!v.done) {
                any = true;
                break;
            }
        }
        if (!any) return;
    }
    std::lock_guard<std::mutex> mlk(p.mixer_m);
    if (p.mixer_thread.joinable()) return; // already running for the current generation
    p.mixer_running.store(true);
    p.mixer_gen = p.generation.load();
    const std::uint64_t gen = p.mixer_gen;
    p.mixer_thread = std::thread([&p, gen]() { p.mixer_main(gen); });
}

void AudioPlayer::Impl::mixer_main(std::uint64_t gen)
{
    Impl& p = *this;
    WaveOutDevice dev;
    bool device = false;
    if (p.mode == OutputMode::Auto) {
        device = dev.open(AudioPlayer::kOutputRate, AudioPlayer::kOutputChannels, AudioPlayer::kBlockFrames);
    }
    p.device_active.store(device);
    {
        std::lock_guard<std::mutex> slk(p.status_m);
        if (device) p.status = "waveOut 44100 Hz stereo s16";
        else if (p.mode == OutputMode::Auto) p.status = "null output (no audio device; real-time pump)";
        else p.status = "offline";
    }
    std::vector<std::int16_t> block(static_cast<std::size_t>(AudioPlayer::kBlockFrames) * AudioPlayer::kOutputChannels);
    const auto block_dur =
        std::chrono::nanoseconds(static_cast<long long>(AudioPlayer::kBlockFrames) * 1000000000LL / AudioPlayer::kOutputRate);
    auto next_tick = std::chrono::steady_clock::now();
    while (p.mixer_running.load() && gen == p.generation.load()) {
        if (p.flush_requested.exchange(false)) {
            if (device) dev.flush();
        }
        bool any;
        {
            std::lock_guard<std::mutex> lk(p.m);
            any = !p.voices.empty();
        }
        if (!any) {
            WaitForSingleObject(p.wake_event_, 5);
            next_tick = std::chrono::steady_clock::now();
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(p.m);
            mix_block_locked(p, block.data(), AudioPlayer::kBlockFrames);
        }
        if (device) {
            if (!dev.write(block.data())) {
                dev.close();
                device = false;
                p.device_active.store(false);
                std::lock_guard<std::mutex> slk(p.status_m);
                p.status = "null output (device write failed; real-time pump)";
            }
        } else {
            next_tick += block_dur;
            const auto now = std::chrono::steady_clock::now();
            if (next_tick < now) next_tick = now;
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(next_tick - now).count();
            if (ms > 0) WaitForSingleObject(p.wake_event_, static_cast<DWORD>(ms));
            else std::this_thread::yield();
        }
    }
    if (device) dev.close();
    p.device_active.store(false);
}

void AudioPlayer::Impl::decode_loop(Impl& p)
{
    std::unique_lock<std::mutex> lk(p.m);
    for (;;) {
        p.jobs_cv.wait(lk, [&p] { return p.decode_stop || !p.jobs.empty(); });
        if (p.jobs.empty()) {
            if (p.decode_stop) break;
            continue;
        }
        DecodeJob job = std::move(p.jobs.front());
        p.jobs.pop_front();
        lk.unlock();

        DecodeResult res = decode_audio(job.data, job.name);

        bool added_voice = false;
        lk.lock();
        if (res.ok()) {
            std::shared_ptr<const DecodedAudio> audio = std::make_shared<DecodedAudio>(std::move(res.audio));
            const auto existing = p.cache.find(job.key);
            if (existing == p.cache.end()) {
                const std::size_t bytes = audio->byte_size();
                if (p.cached_bytes + bytes > AudioPlayer::kMaxCacheBytes) {
                    // reference: clear the whole cache and keep the new entry.
                    p.cache.clear();
                    p.cached_bytes = 0;
                }
                p.cache.emplace(job.key, audio);
                p.cached_bytes += bytes;
            } else {
                audio = existing->second;
            }
            p.decoding.erase(job.key);
            const auto pit = p.pending.find(job.key);
            if (pit != p.pending.end()) {
                std::vector<Pending> ready = std::move(pit->second);
                p.pending.erase(pit);
                if (job.gen == p.generation.load()) {
                    for (const Pending& pd : ready) {
                        added_voice |= add_voice_locked(p, pd.name, pd.key, pd.signalId, audio, pd.eventVolume, pd.loop,
                                                        pd.fadeSec, pd.isVoice, pd.highPriority);
                    }
                }
            }
        } else {
            if (p.failed_logged.insert(job.key).second) {
                std::fprintf(stderr, "Audio: failed to decode %s: %s\n", job.name.c_str(), res.error.c_str());
            }
            p.decoding.erase(job.key);
            p.pending.erase(job.key);
        }
        p.decode_done_cv.notify_all();
        lk.unlock();

        if (added_voice) ensure_mixer(p);
        lk.lock();
    }
}

void AudioPlayer::Impl::put_cache_locked(Impl& p, const std::string& key, const std::shared_ptr<const DecodedAudio>& audio)
{
    const auto existing = p.cache.find(key);
    if (existing != p.cache.end()) return;
    const std::size_t bytes = audio->byte_size();
    if (p.cached_bytes + bytes > AudioPlayer::kMaxCacheBytes) {
        p.cache.clear();
        p.cached_bytes = 0;
    }
    p.cache.emplace(key, audio);
    p.cached_bytes += bytes;
}

// ---------------------------------------------------------------------------------------------
// AudioPlayer
// ---------------------------------------------------------------------------------------------
AudioPlayer::AudioPlayer(OutputMode mode) : impl_(std::make_unique<Impl>(mode)) {}

AudioPlayer::~AudioPlayer()
{
    shutdown();
}

void AudioPlayer::init()
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    if (p.decode_thread.joinable()) return;
    p.decode_stop = false;
    p.decode_thread = std::thread([&p]() { Impl::decode_loop(p); });
}

void AudioPlayer::shutdown()
{
    if (!impl_) return;
    Impl& p = *impl_;
    stop();
    {
        std::lock_guard<std::mutex> lk(p.m);
        p.decode_stop = true;
        p.jobs.clear();
    }
    p.jobs_cv.notify_all();
    if (p.decode_thread.joinable()) p.decode_thread.join();
    {
        std::lock_guard<std::mutex> lk(p.m);
        p.decode_stop = false;
        p.jobs.clear();
        p.cache.clear();
        p.cached_bytes = 0;
        p.decoding.clear();
        p.pending.clear();
        p.failed_logged.clear();
        p.voices.clear();
        p.current_name.clear();
        p.decode_done_cv.notify_all();
    }
    p.flush_requested.store(false);
    std::lock_guard<std::mutex> slk(p.status_m);
    p.status = "not started";
}

AudioPlayer::OutputMode AudioPlayer::output_mode() const noexcept
{
    return impl_->mode;
}

bool AudioPlayer::device_active() const noexcept
{
    return impl_->device_active.load();
}

std::string AudioPlayer::output_status() const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> slk(p.status_m);
    return p.status;
}

float AudioPlayer::volume() const noexcept
{
    return impl_->volume.load(std::memory_order_relaxed);
}

void AudioPlayer::set_volume(float v) noexcept
{
    if (std::isnan(v)) v = 0.0f;
    impl_->volume.store(std::max(0.0f, std::min(1.0f, v)), std::memory_order_relaxed);
}

std::string AudioPlayer::current_name() const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.current_name;
}

void AudioPlayer::preload(std::string_view name, std::span<const std::uint8_t> data)
{
    if (name.empty() || data.empty()) return;
    init();
    Impl& p = *impl_;
    const std::string key = norm_audio_key(name);
    {
        std::lock_guard<std::mutex> lk(p.m);
        if (p.cache.count(key) || p.decoding.count(key)) return;
        p.decoding.insert(key);
        Impl::DecodeJob job;
        job.name = std::string(name);
        job.key = key;
        job.data.assign(data.begin(), data.end());
        job.gen = p.generation.load();
        p.jobs.push_back(std::move(job));
    }
    p.jobs_cv.notify_one();
}

bool AudioPlayer::preload_sync(std::string_view name, std::span<const std::uint8_t> data, std::string* error)
{
    if (name.empty() || data.empty()) {
        if (error) *error = "empty name or data";
        return false;
    }
    init();
    Impl& p = *impl_;
    const std::string key = norm_audio_key(name);
    {
        std::lock_guard<std::mutex> lk(p.m);
        const auto it = p.cache.find(key);
        if (it != p.cache.end()) return true;
    }
    DecodeResult res = decode_audio(data, name);
    if (!res.ok()) {
        if (error) *error = res.error;
        {
            std::lock_guard<std::mutex> lk(p.m);
            p.decoding.erase(key);
            p.failed_logged.insert(key);
        }
        p.decode_done_cv.notify_all();
        return false;
    }
    auto audio = std::make_shared<DecodedAudio>(std::move(res.audio));
    {
        std::lock_guard<std::mutex> lk(p.m);
        Impl::put_cache_locked(p, key, audio);
    }
    p.decode_done_cv.notify_all();
    return true;
}

bool AudioPlayer::is_decoded(std::string_view name) const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    return p.cache.count(norm_audio_key(name)) > 0;
}

bool AudioPlayer::wait_decoded(std::string_view name, int timeout_ms) const
{
    Impl& p = *impl_;
    const std::string key = norm_audio_key(name);
    std::unique_lock<std::mutex> lk(p.m);
    p.decode_done_cv.wait_for(lk, std::chrono::milliseconds(std::max(0, timeout_ms)), [&p, &key] {
        return p.cache.count(key) > 0 || p.decoding.count(key) == 0;
    });
    return p.cache.count(key) > 0;
}

DecodeResult AudioPlayer::decode_buffer(std::span<const std::uint8_t> data, std::string_view file_name)
{
    return decode_audio(data, file_name);
}

bool AudioPlayer::play(std::string_view name, std::span<const std::uint8_t> data, float volume, bool loop,
                       float fade_out_seconds)
{
    if (name.empty() || data.empty()) return false;
    init();
    Impl& p = *impl_;
    stop(); // playAsync: replaces any running voice/mixer first
    const std::string key = norm_audio_key(name);
    std::shared_ptr<const DecodedAudio> audio;
    {
        std::lock_guard<std::mutex> lk(p.m);
        const auto it = p.cache.find(key);
        if (it != p.cache.end()) audio = it->second;
    }
    if (!audio) {
        DecodeResult res = decode_audio(data, name);
        if (!res.ok()) {
            std::fprintf(stderr, "Audio: failed to play %s: %s\n", std::string(name).c_str(), res.error.c_str());
            return false;
        }
        audio = std::make_shared<DecodedAudio>(std::move(res.audio));
        std::lock_guard<std::mutex> lk(p.m);
        Impl::put_cache_locked(p, key, audio);
        p.decode_done_cv.notify_all();
    }
    if (!audio || audio->pcm.size() < 2) return false;
    bool added;
    {
        std::lock_guard<std::mutex> lk(p.m);
        added = Impl::add_voice_locked(p, std::string(name), key, 0, audio, volume, loop, fade_out_seconds, false, false);
    }
    if (added) Impl::ensure_mixer(p);
    return added;
}

void AudioPlayer::play_event(std::string_view name, std::span<const std::uint8_t> data, int signal_id,
                             float event_volume, bool loop, float fade_sec, bool is_voice, bool high_priority)
{
    if (name.empty() || data.empty()) return;
    init();
    Impl& p = *impl_;
    const std::string key = norm_audio_key(name);
    bool need_mixer = false;
    bool need_notify = false;
    {
        std::lock_guard<std::mutex> lk(p.m);
        const auto it = p.cache.find(key);
        if (it != p.cache.end()) {
            if (it->second->pcm.size() < 2) return;
            Impl::add_voice_locked(p, std::string(name), key, signal_id, it->second, event_volume, loop, fade_sec, is_voice,
                                   high_priority);
            need_mixer = true;
        } else {
            Impl::Pending pd;
            pd.name = std::string(name);
            pd.key = key;
            pd.signalId = signal_id;
            pd.eventVolume = event_volume;
            pd.loop = loop;
            pd.fadeSec = fade_sec;
            pd.isVoice = is_voice;
            pd.highPriority = high_priority;
            p.pending[key].push_back(std::move(pd));
            if (!p.decoding.count(key)) {
                p.decoding.insert(key);
                Impl::DecodeJob job;
                job.name = std::string(name);
                job.key = key;
                job.data.assign(data.begin(), data.end());
                job.gen = p.generation.load();
                p.jobs.push_back(std::move(job));
                need_notify = true;
            }
        }
    }
    if (need_notify) p.jobs_cv.notify_one();
    if (need_mixer) Impl::ensure_mixer(p);
}

void AudioPlayer::play_event(std::string_view name, std::span<const std::uint8_t> data, float event_volume, bool loop,
                             float fade_sec, bool is_voice, bool high_priority)
{
    play_event(name, data, 0, event_volume, loop, fade_sec, is_voice, high_priority);
}

void AudioPlayer::stop_voices()
{
    Impl& p = *impl_;
    {
        std::lock_guard<std::mutex> lk(p.m);
        p.voices.clear();
        p.pending.clear();
        p.current_name.clear();
    }
    p.flush_requested.store(true);
    if (p.wake_event_) SetEvent(p.wake_event_);
}

void AudioPlayer::action_changed()
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    for (Impl::Voice& v : p.voices) {
        if (!v.done && (v.loop || v.fadeOnChangeSec > 0.0f)) {
            v.fading = true;
            v.fadeElapsed = 0.0f;
            v.fadeDuration = std::max(0.05f, v.fadeOnChangeSec);
        }
    }
}

void AudioPlayer::stop()
{
    Impl& p = *impl_;
    p.generation.fetch_add(1);
    {
        std::lock_guard<std::mutex> lk(p.m);
        p.voices.clear();
        p.pending.clear();
        p.current_name.clear();
    }
    p.flush_requested.store(true);
    if (p.wake_event_) SetEvent(p.wake_event_);
    std::lock_guard<std::mutex> mlk(p.mixer_m);
    p.mixer_running.store(false);
    if (p.wake_event_) SetEvent(p.wake_event_);
    if (p.mixer_thread.joinable()) p.mixer_thread.join();
    p.flush_requested.store(false);
}

int AudioPlayer::active_voice_count() const
{
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    int n = 0;
    for (const Impl::Voice& v : p.voices) {
        if (!v.done) ++n;
    }
    return n;
}

std::size_t AudioPlayer::render_pcm(std::int16_t* out, std::size_t frames)
{
    if (!out || frames == 0) return 0;
    Impl& p = *impl_;
    std::lock_guard<std::mutex> lk(p.m);
    std::size_t done = 0;
    while (done < frames) {
        const int chunk = static_cast<int>(std::min<std::size_t>(kBlockFrames, frames - done));
        Impl::mix_block_locked(p, out + done * 2, chunk);
        done += static_cast<std::size_t>(chunk);
    }
    return done;
}

} // namespace dnt::audio
