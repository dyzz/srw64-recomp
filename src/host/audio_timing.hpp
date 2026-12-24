#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

// Native SRW64 pacing: include the whole device queue in synthesis feedback.
// Reserve one VI of output lead, then expose at most one VI to the game. The
// runtime adds its own smaller lead. This bounds the original signed-halfword
// length formula without discarding feedback about queued future DMA buffers.
//
// `extra` is held back on top, for a device that takes its sound in callbacks larger than
// 512 frames (srw64_audio_extra_lead): one of 1024 emptied the queue every two seconds.
inline size_t srw64_audio_feedback_frames(size_t queued_frames, uint32_t rate, size_t extra = 0) {
    const size_t frames_per_vi = rate / 60, lead = frames_per_vi + extra;
    return std::min(queued_frames > lead ? queued_frames - lead : 0, frames_per_vi);
}

// Half a callback, for one larger than 512 frames. The callback's size is in frames of the
// device's rate, the result in the game's.
inline size_t srw64_audio_extra_lead(size_t callback_frames, uint32_t device_rate, uint32_t rate) {
    if (!device_rate) return 0;
    const size_t frames = size_t(uint64_t(callback_frames) * rate / device_rate);
    return frames > 512 ? frames / 2 : 0;
}

inline size_t srw64_audio_queue_limit(uint32_t rate, size_t extra = 0) { return rate / 10 + 2 * extra; }

// Tells a device whose callback buffers are too small for it from one that is not playing.
// A starved device still takes most of the sound, so the queue passes its limit again and
// again, a fraction of a second to a few seconds apart; a suspended one (the app in the
// background) takes nothing and passes it every 6 VIs. Two such recoveries in a row after
// the first ask for larger buffers.
struct Srw64AudioStarvation {
    uint64_t last{};
    int run{};
    bool recovered(uint64_t vi) {
        const uint64_t gap = vi - last;
        const bool starved = last && gap >= 15 && gap <= 600;
        last = vi;
        run = starved ? run + 1 : 0;
        return run >= 2;
    }
};

// Bounded diagnostic capture of the device input. Without a VI window the copy
// keeps the first 30 seconds, which is the wrong span when the sound being
// investigated happens minutes into a scripted run; SRW64_AUDIO_CAPTURE_FROM/_TO
// narrow it to the commands of interest. Played audio is never affected.
struct Srw64AudioCaptureWindow {
    uint64_t from{}, to{};
    bool bounded() const { return to > from; }
    // What this VI should do with the capture file: skip it, write it, or close it.
    enum class Action { Skip, Write, Close };
    Action act(uint64_t vi, bool open) const {
        if (!bounded()) return Action::Write;
        if (vi >= to) return open ? Action::Close : Action::Skip;
        return vi >= from ? Action::Write : Action::Skip;
    }
};

