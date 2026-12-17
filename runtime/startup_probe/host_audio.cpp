#include "startup_probe/host_audio.h"

#include "hw/ax_mixer.h"
#include "startup_probe/audio_clock.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_init.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <thread>

namespace sportscompiled::probe {
namespace {

// Keep >1 SDL period ready before starting. Never grow the host queue without
// bound if the renderer stalls or the guest runs faster than the device.
constexpr int kBytesPerMs = kAudioSampleRate * kPcmFrameBytes / 1000;
constexpr int kPrefillBytes = kBytesPerMs * AudioClock::kTargetMs;
constexpr int kMaxQueuedBytes = 2 * kPrefillBytes;
SDL_AudioStream* stream = nullptr;
std::array<uint8_t, hw::AxMixer::kOutputBytes> batch;
size_t used = 0;
uint64_t submitted = 0;
bool running = false;
bool was_empty = false;
HostAudioStatus status;
AudioClock clock_control;
float rate = 1;

void ReportError(const char* operation) {
    std::fprintf(stderr, "[audio] %s: %s\n", operation, SDL_GetError());
    status.failed = true;
}

int ReadQueuedBytes() {
    const int queued = SDL_GetAudioStreamQueued(stream);
    if (queued < 0) {
        ReportError("could not read SDL stream queue");
        return queued;
    }
    if (running) {
        status.consumed_frames = (submitted - static_cast<uint64_t>(queued)) / kPcmFrameBytes;
        const bool empty = queued == 0;
        if (empty && !was_empty) {
            ++status.empty_periods;
        }
        was_empty = empty;
    }
    return queued;
}

} // namespace

bool StartHostAudio() {
    // Aurora has already initialized SDL audio. Specify the DMA conversion's
    // byte order explicitly and let SDL convert to the device's format/rate.
    const SDL_AudioSpec pcm{SDL_AUDIO_S16LE, 2, kAudioSampleRate};
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &pcm, nullptr, nullptr);
    if (!stream) {
        ReportError("could not open the default SDL playback device");
        return false;
    }
    std::fprintf(stderr, "[audio] SDL playback opened (%s; 32000 Hz stereo input)\n",
                 SDL_GetCurrentAudioDriver());
    return true;
}

void PauseHostAudio(bool pause) {
    if (!stream || !running || status.failed) return;
    if (!(pause ? SDL_PauseAudioStreamDevice(stream) : SDL_ResumeAudioStreamDevice(stream)))
        ReportError("could not change audio playback state");
}

void StopHostAudio() {
    if (stream) {
        SDL_DestroyAudioStream(stream);
        stream = nullptr;
    }
    used = 0;
    submitted = 0;
    running = false;
    was_empty = false;
    status = {};
    clock_control = {};
    rate = 1;
}

void QueueHostAudio(std::span<const uint8_t> pcm) {
    if (!stream || status.failed) {
        return;
    }
    for (const uint8_t sample_byte : pcm) {
        batch[used++] = sample_byte;
        if (used != batch.size()) {
            continue;
        }
        used = 0;
        const int queued = ReadQueuedBytes();
        if (queued < 0) {
            return;
        }
        if (running) {
            const float desired = clock_control.Observe(static_cast<float>(queued) / kBytesPerMs);
            if (rate != desired) {
                if (!SDL_SetAudioStreamFrequencyRatio(stream, desired)) {
                    ReportError("could not adjust SDL playback rate");
                    return;
                }
                rate = desired;
            }
        }
        constexpr int bytes = static_cast<int>(batch.size());
        if (queued > kMaxQueuedBytes - bytes) {
            status.dropped_frames += bytes / kPcmFrameBytes;
            continue;
        }
        if (!SDL_PutAudioStreamData(stream, batch.data(), bytes)) {
            ReportError("could not queue guest PCM");
            return;
        }
        submitted += bytes;
        was_empty = false;
        if (!running && queued + bytes >= kPrefillBytes) {
            if (!SDL_ResumeAudioStreamDevice(stream)) {
                ReportError("could not start SDL playback");
                return;
            }
            running = true;
        }
    }
}

HostAudioStatus GetHostAudioStatus() {
    if (stream && !status.failed) {
        ReadQueuedBytes();
    }
    return status;
}

bool CheckAudioOutput() {
    if (!SDL_Init(SDL_INIT_AUDIO)) {
        ReportError("could not initialize the SDL audio driver");
        return false;
    }
    if (!StartHostAudio()) {
        SDL_Quit();
        return false;
    }
    std::fputs("Listen for a low tone on the left, then a higher tone on the right.\n", stderr);
    // Use the game's 32 kHz stereo stream, including resampling, prefill
    // and clock feedback. A short fade on each tone prevents clicks.
    constexpr int ms = kAudioSampleRate / 1000;
    constexpr int tone = 400 * ms;
    constexpr int fade = 20 * ms;
    constexpr int step = 15 * ms;
    const auto start = std::chrono::steady_clock::now();
    for (int base = 0; base < 2100 * ms && !status.failed; base += step) {
        std::array<uint8_t, step * kPcmFrameBytes> pcm{};
        for (int i = 0; i < step; ++i) {
            const int sample = base + i;
            const bool right = sample >= 1000 * ms;
            const int t = sample - (right ? 1000 : 300) * ms;
            if (t < 0 || t >= tone) continue;
            const double gain = 2600.0 * std::min({t, tone - t, fade}) / fade;
            const double phase = 2 * std::numbers::pi * (right ? 660 : 440) * t / kAudioSampleRate;
            const auto value = static_cast<uint16_t>(std::lround(gain * std::sin(phase)));
            const int offset = i * kPcmFrameBytes + (right ? 2 : 0);
            pcm[offset] = static_cast<uint8_t>(value);
            pcm[offset + 1] = static_cast<uint8_t>(value >> 8);
        }
        QueueHostAudio(pcm);
        std::this_thread::sleep_until(start + std::chrono::milliseconds((base + step) / ms));
    }
    const auto result = GetHostAudioStatus();
    StopHostAudio();
    SDL_Quit();
    if (result.failed || result.consumed_frames < 1500 * ms) {
        std::fputs("Playback stalled. Check the selected sound output on the desktop.\n", stderr);
        return false;
    }
    std::fprintf(stderr, "Audio stream played %llu frames, %llu dropped, %u empty periods.\n",
                 static_cast<unsigned long long>(result.consumed_frames),
                 static_cast<unsigned long long>(result.dropped_frames), result.empty_periods);
    return true;
}

} // namespace sportscompiled::probe
