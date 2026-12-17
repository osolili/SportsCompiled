#pragma once

#include <cstdint>
#include <span>

namespace sportscompiled::probe {

inline constexpr int kAudioSampleRate = 32'000;
inline constexpr int kPcmFrameBytes = 4;

// Called only on the probe thread. SDL owns the device consumer thread.
bool StartHostAudio();
bool CheckAudioOutput();
void PauseHostAudio(bool pause);
void StopHostAudio();
void QueueHostAudio(std::span<const uint8_t> pcm);

struct HostAudioStatus {
    bool failed = false;
    uint64_t consumed_frames = 0;
    uint64_t dropped_frames = 0;
    unsigned empty_periods = 0;
};

HostAudioStatus GetHostAudioStatus();

} // namespace sportscompiled::probe
