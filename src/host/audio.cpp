#include "audio.hpp"
#include "run_files.hpp"
#include "audio_timing.hpp"
#include "debug_protocol.hpp"
#include <SDL.h>
#ifdef __ANDROID__
#include "audio_android.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <vector>

uint64_t srw64_current_vi();

// MOD music (music.cpp) mixed into every buffer of the game's audio before it is queued;
// null in hosts without MOD support.
void (*srw64_audio_mixer)(int16_t* stereo, size_t frames, uint32_t rate) = nullptr;

namespace {
bool enabled;
std::filesystem::path output;
std::mutex audio_mutex;
SDL_AudioDeviceID device;
// No output device (a PC with nothing to play on, a server): the game runs on without sound.
bool silent{};
uint32_t rate;
// The device's own rate. On Android a stream at any rate but the output's native one
// (48 kHz) is denied a fast track and mixed through the resampler: the game's 44.1 kHz
// played about 100 ms late on the Seeker. There the device opens at 48 kHz and
// `converter` resamples each buffer before it is queued.
uint32_t device_rate;
SDL_AudioStream* converter{};
#ifdef __ANDROID__
// Asked of Android once, at the first opening (audio_android.hpp). A device that starves
// all the same, as after a change of output, is reopened with the larger buffers.
int callback_frames = 0;
Srw64AudioStarvation starvation;
#endif
// Kept queued beyond the usual lead; only Android's larger callbacks ask for it.
size_t extra_lead{};
std::vector<int16_t> converted;

// Frames waiting in the device queue, counted at the game's rate.
size_t pending_frames() {
    const uint64_t frames = SDL_GetQueuedAudioSize(device) / 4;
    return device_rate == rate ? frames : size_t(frames * rate / device_rate);
}
uint64_t queued_samples{}, max_queued_frames{}, captured_samples{};
uint64_t queue_calls{}, latency_recoveries{}, max_feedback_frames{};
Srw64AudioStats stats;
std::chrono::steady_clock::time_point last_queue{};
std::ofstream capture;
// Optional VI window for the bounded capture; see Srw64AudioCaptureWindow.
Srw64AudioCaptureWindow capture_window;
bool capture_opened{};
uint64_t window_read(const char* name) {
    const char* value = std::getenv(name);
    return value && *value ? std::strtoull(value, nullptr, 10) : 0;
}
}

void srw64_configure_audio(bool value, const std::filesystem::path& directory) {
    enabled = value;
    output = directory;
    capture_window = {window_read("SRW64_AUDIO_CAPTURE_FROM"), window_read("SRW64_AUDIO_CAPTURE_TO")};
}

bool srw64_audio_enabled() { return enabled; }

// Opens the device for the game's rate, closing the one before; audio_mutex is held.
static void open_device(uint32_t frequency) {
    if (device) SDL_CloseAudioDevice(device);
    if (converter) SDL_FreeAudioStream(converter);
    converter = nullptr;
#ifdef __ANDROID__
    const uint32_t opened = 48000;
    if (!callback_frames) callback_frames = srw64::audio_android::callback_frames(int(opened));
#else
    const uint32_t opened = frequency;
#endif
    SDL_AudioSpec wanted{}, obtained{};
    wanted.freq = opened;
    wanted.format = AUDIO_S16SYS;
    wanted.channels = 2;
#ifdef __SWITCH__
    // The Switch's backend takes a buffer about every 10 ms: 512 frames at 44.1 kHz left the
    // queue growing past its limit (SRW64_AUDIO_LATENCY_RECOVERY every few seconds).
    wanted.samples = 1024;
#elif defined(__ANDROID__)
    wanted.samples = Uint16(callback_frames);
#else
    wanted.samples = 512;
#endif
    device = SDL_OpenAudioDevice(nullptr, 0, &wanted, &obtained, 0);
    if (!device) {
        fprintf(stderr, "SRW64_AUDIO_SILENT no output device: %s\n", SDL_GetError());
        silent = true;
        rate = frequency;
        return;
    }
    if (obtained.freq != (int)opened || obtained.format != AUDIO_S16SYS || obtained.channels != 2) {
        fprintf(stderr, "SRW64_AUDIO_DEVICE_FAILED %s\n", SDL_GetError());
        std::abort();
    }
    if (opened != frequency) {
        converter = SDL_NewAudioStream(AUDIO_S16SYS, 2, frequency, AUDIO_S16SYS, 2, opened);
        if (!converter) {
            fprintf(stderr, "SRW64_AUDIO_DEVICE_FAILED converter %s\n", SDL_GetError());
            std::abort();
        }
    }
    silent = false;
    rate = frequency;
    device_rate = opened;
#ifdef __ANDROID__
    extra_lead = srw64_audio_extra_lead(obtained.samples, device_rate, rate);
#endif
    SDL_PauseAudioDevice(device, 0);
    fprintf(stderr, "SRW64_AUDIO_DEVICE rate=%u device_rate=%u channels=2 format=S16SYS frames=%u\n",
            rate, device_rate, unsigned(obtained.samples));
}

void srw64_audio_frequency(uint32_t frequency) {
    if (!enabled) return;
    std::lock_guard lock(audio_mutex);
    if ((device || silent) && rate == frequency) return;
    open_device(frequency);
}

void srw64_queue_audio(int16_t* samples, size_t count) {
    if (!enabled || silent) return;
    std::lock_guard lock(audio_mutex);
    if (!device || count % 2 || count > 0x1FFFC) {
        fprintf(stderr, "SRW64_AUDIO_INVALID_DMA samples=%zu rate=%u\n", count, rate);
        std::abort();
    }
    const size_t old_frames = pending_frames();
    {
        ++stats.queues;
        if (!old_frames) ++stats.empty;
        stats.queued_before_frames += old_frames;
        const auto now = std::chrono::steady_clock::now();
        if (last_queue != std::chrono::steady_clock::time_point{}) {
            const double ms = std::chrono::duration<double, std::milli>(now - last_queue).count();
            ++stats.gaps[ms < 12 ? 0 : ms < 15.5 ? 1 : ms < 18 ? 2 : ms < 21.5 ? 3 : 4];
        }
        last_queue = now;
    }
    const bool over_limit = old_frames > srw64_audio_queue_limit(rate, extra_lead);
    if (over_limit) {
        // Recover after a suspended/stalled device instead of retaining seconds
        // of stale audio. Record every recovery; ordinary playback should use none.
        SDL_ClearQueuedAudio(device);
        if (converter) SDL_AudioStreamClear(converter);
        ++latency_recoveries;
        fprintf(stderr, "SRW64_AUDIO_LATENCY_RECOVERY vi=%llu dropped_frames=%zu\n",
                (unsigned long long)srw64_current_vi(), old_frames);
#ifdef __ANDROID__
        if (starvation.recovered(srw64_current_vi()) && callback_frames < srw64::audio_android::kLargest) {
            callback_frames = callback_frames < srw64::audio_android::kSafe ? srw64::audio_android::kSafe
                                                                            : srw64::audio_android::kLargest;
            starvation = {};
            fprintf(stderr, "SRW64_AUDIO_STARVED callback frames now %d\n", callback_frames);
            open_device(rate);
            if (silent) return;
        }
#endif
    }
    std::vector<int16_t> swapped(count);
    // RDRAM is stored with each 32-bit word byte-swapped. Native int16 reads
    // consequently reverse the two channels, as documented by the runtime's
    // reference SDL frontend. Restore L/R before sending samples to SDL.
    for (size_t i = 0; i < count; i += 2) {
        swapped[i] = samples[i + 1];
        swapped[i + 1] = samples[i];
    }
    if (srw64_audio_mixer) srw64_audio_mixer(swapped.data(), count / 2, rate);
    if (over_limit) {
        const size_t fade_frames = std::min<size_t>(64, count / 2);
        for (size_t i = 0; i < fade_frames; ++i) {
            swapped[i * 2] = int32_t(swapped[i * 2]) * int32_t(i) / int32_t(fade_frames);
            swapped[i * 2 + 1] = int32_t(swapped[i * 2 + 1]) * int32_t(i) / int32_t(fade_frames);
        }
    }
    const int16_t* out = swapped.data();
    size_t out_bytes = swapped.size() * sizeof(int16_t);
    if (converter) {
        if (SDL_AudioStreamPut(converter, swapped.data(), int(out_bytes))) {
            fprintf(stderr, "SRW64_AUDIO_QUEUE_FAILED convert %s\n", SDL_GetError());
            std::abort();
        }
        converted.resize(size_t(std::max(SDL_AudioStreamAvailable(converter), 0)) / sizeof(int16_t));
        const int got = converted.empty() ? 0
            : SDL_AudioStreamGet(converter, converted.data(), int(converted.size() * sizeof(int16_t)));
        out = converted.data();
        out_bytes = size_t(std::max(got, 0)) & ~size_t(3);
    }
    if (out_bytes && SDL_QueueAudio(device, out, Uint32(out_bytes))) {
        fprintf(stderr, "SRW64_AUDIO_QUEUE_FAILED %s\n", SDL_GetError());
        std::abort();
    }
    if (srw64::debug::recording().active()) srw64::debug::recording().audio(swapped.data(), count, rate);
    queued_samples += count;
    const uint64_t device_frames = pending_frames();
    max_queued_frames = std::max(max_queued_frames, device_frames);
    if (srw64_run_files() && (++queue_calls == 1 || queue_calls % 60 == 0)) {
        const auto temporary = output / "audio-live.tmp";
        {
            std::ofstream live(temporary);
            live << "{\"schema\":\"srw64.native-audio-live.v1\",\"vi\":" << srw64_current_vi()
                 << ",\"frequency\":" << rate << ",\"device_pending_frames\":" << device_frames
                 << ",\"device_pending_ms\":" << double(device_frames) * 1000 / rate
                 << ",\"max_queued_frames\":" << max_queued_frames
                 << ",\"latency_recoveries\":" << latency_recoveries << "}\n";
        }
        std::filesystem::rename(temporary, output / "audio-live.json");
    }
    // Keep a bounded copy of the actual post-channel-swap device input. With a VI
    // window the copy covers exactly that span; otherwise the first 30 seconds.
    if (!srw64_run_files()) return;
    const auto action = capture_window.act(srw64_current_vi(), capture.is_open());
    if (action == Srw64AudioCaptureWindow::Action::Close) { capture.close(); return; }
    if (action == Srw64AudioCaptureWindow::Action::Skip) return;
    if (!capture_opened) {
        capture_opened = true;
        capture.open(output / "audio-output.s16", std::ios::binary);
        std::ofstream metadata(output / "audio-output.json");
        metadata << "{\"schema\":\"srw64.native-audio-capture.v1\",\"frequency\":" << rate
                 << ",\"channels\":2,\"format\":\"signed-16-little-endian\"";
        if (capture_window.bounded())
            metadata << ",\"capture_from_vi\":" << capture_window.from << ",\"capture_to_vi\":" << capture_window.to;
        else metadata << ",\"duration_limit_seconds\":30";
        metadata << "}\n";
    }
    const size_t keep = capture_window.bounded() ? count
        : std::min<uint64_t>(count, uint64_t(rate) * 2 * 30 - std::min(captured_samples, uint64_t(rate) * 2 * 30));
    capture.write(reinterpret_cast<const char*>(swapped.data()), keep * sizeof(int16_t));
    captured_samples += keep;
}

size_t srw64_audio_remaining() {
    if (!enabled) return 0;
    std::lock_guard lock(audio_mutex);
    if (!device) return 0;
    const size_t queued = pending_frames();
    const size_t remaining = srw64_audio_feedback_frames(queued, rate, extra_lead);
    max_feedback_frames = std::max(max_feedback_frames, uint64_t(remaining));
    ++stats.asks;
    stats.asked_queue_frames += queued;
    stats.told_frames += remaining;
    if (remaining == rate / 60) ++stats.told_capped;
    return remaining;
}

Srw64AudioStats srw64_audio_stats() {
    std::lock_guard lock(audio_mutex);
    auto now = stats;
    now.rate = rate;
    return now;
}

void srw64_close_audio() {
    if (!enabled) return;
    std::lock_guard lock(audio_mutex);
    std::ofstream report(output / "audio-device.json");
    report << "{\"schema\":\"srw64.native-audio-device.v1\",\"frequency\":" << rate
           << ",\"queued_samples\":" << queued_samples << ",\"max_queued_frames\":" << max_queued_frames
           << ",\"remaining_frames\":" << (device ? pending_frames() : 0)
           << ",\"feedback\":\"total-device-queue-with-one-VI-lead-and-one-VI-cap\""
           << ",\"max_feedback_frames\":" << max_feedback_frames
           << ",\"latency_recoveries\":" << latency_recoveries
           << ",\"captured_samples\":" << captured_samples << "}\n";
    capture.close();
    if (converter) SDL_FreeAudioStream(converter);
    converter = nullptr;
    if (device) SDL_CloseAudioDevice(device);
    device = 0;
}
