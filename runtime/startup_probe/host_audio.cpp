#include "startup_probe/host_audio.h"

#include "hw/ax_mixer.h"

#include <SDL3/SDL_audio.h>

#include <array>
#include <cstdio>

namespace sportscompiled::probe {
namespace {

// Keep >1 SDL period ready before starting. Never grow the host queue without
// bound if the renderer stalls or the guest runs faster than the device.
constexpr int kPrefillBytes = kAudioSampleRate * kPcmFrameBytes * 96 / 1000;
constexpr int kMaxQueuedBytes = 2 * kPrefillBytes;
SDL_AudioStream* stream = nullptr;
std::array<uint8_t, hw::AxMixer::kOutputBytes> batch;
size_t used = 0;
uint64_t submitted = 0;
bool running = false;
bool was_empty = false;
HostAudioStatus status;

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

} // namespace sportscompiled::probe
