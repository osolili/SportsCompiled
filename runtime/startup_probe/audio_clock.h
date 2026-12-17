#pragma once

#include <algorithm>

namespace sportscompiled::probe {

// SDL's output clock can drift against the host timer that drives Wii AI.
// Use the average queue depth over 16 AX blocks (48 ms), keeping individual
// device reads out of the feedback loop. Avoid retuning on ordinary jitter.
class AudioClock {
public:
    static constexpr int kTargetMs = 96;

    float Observe(float queued_ms) {
        sum_ += queued_ms;
        if (++blocks_ != 16) return ratio_;
        const float error_ms = sum_ / blocks_ - kTargetMs;
        sum_ = 0;
        blocks_ = 0;
        const float outside = error_ms - std::clamp(error_ms, -16.f, 16.f);
        const float target = 1.f + std::clamp(outside / 2400.f, -.01f, .01f);
        // Limit the rate of change to about 1% per second. A full queue
        // consumes samples a little faster, a low one a little slower.
        ratio_ += std::clamp(target - ratio_, -.0005f, .0005f);
        return ratio_;
    }

private:
    float ratio_ = 1;
    float sum_ = 0;
    unsigned blocks_ = 0;
};

} // namespace sportscompiled::probe
