#pragma once
#include <aaudio/AAudio.h>
#include <cstdio>

// The callback size for SDL's AAudio backend, settled before the device opens. SDL keeps a
// ring of three callback buffers, whatever track Android gives. On the low-latency track 256
// frames never run dry; a device that denies it (AYN Thor, at any rate) takes 20 ms or more
// at a time from a normal one, and 768 frames ran dry every round: the music stuttered from
// the title screen on (0.5.5). SDL does not say which track it got, so a stream like the one
// it will open is opened here first and asked (about 20 ms), and closed unplayed.
// Measured on the Seeker with a normal track: 3 x 512 frames still lose 8%, 3 x 1024 none.
namespace srw64::audio_android {
// kLargest is only for a device that starves with kSafe too.
constexpr int kFast = 256, kSafe = 1024, kLargest = 2048;

inline aaudio_data_callback_result_t silence(AAudioStream*, void*, void*, int32_t) {
    return AAUDIO_CALLBACK_RESULT_STOP;   // never started, so never called
}

inline int callback_frames(int rate) {
    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) return kSafe;
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSampleRate(builder, rate);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setBufferCapacityInFrames(builder, 2 * kFast);
    AAudioStreamBuilder_setFramesPerDataCallback(builder, kFast);
    AAudioStreamBuilder_setDataCallback(builder, silence, nullptr);   // no callback, no fast track
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStream* stream = nullptr;
    const aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    const bool opened = result == AAUDIO_OK && stream;
    const bool fast = opened && AAudioStream_getPerformanceMode(stream) == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY;
    std::fprintf(stderr, "SRW64_AUDIO_PROBE rate=%d low_latency=%s burst=%d result=%d\n", rate, fast ? "granted" : "denied",
                 opened ? int(AAudioStream_getFramesPerBurst(stream)) : 0, int(result));
    if (stream) AAudioStream_close(stream);
    return fast ? kFast : kSafe;
}
}
