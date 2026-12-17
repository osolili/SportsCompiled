#pragma once

#include "startup_probe/remote_motion.h"

#include <optional>

namespace sportscompiled::probe {

// Scene frames, including the strap prompt. Press Minus to dismiss the
// optional practice tutorial, then address the ball by holding A.
constexpr uint16_t GolfButtons(unsigned frame) {
    if (frame < 320) return frame % 60 < 12 ? (frame % 120 < 12 ? 0x0C00 : 0x0800) : 0;
    if (frame >= 360 && frame < 380) return 0x1000;
    return frame >= 429 && frame < 590 ? 0x0800 : 0;
}

constexpr RemoteAccel GolfAcceleration(unsigned frame) {
    if (frame < 320) return kRestAccel;
    // Point the remote down (+Y), draw back slowly, then accelerate
    // through the ball and follow through in the opposite direction.
    const auto tilt = [](int x, int y) -> RemoteAccel {
        return {static_cast<uint8_t>(128 + x), static_cast<uint8_t>(128 + y), 128};
    };
    if (frame < 465 || frame >= 543) return tilt(0, 26);
    const int t = static_cast<int>(frame) - 420;
    if (t < 60) return tilt((t - 45) * 2, 26 - (t - 45));
    if (t < 70) return tilt(26, 7);
    if (t < 76) return tilt(26 + (t - 70) * 6, 7 + (t - 70) * 8);
    if (t < 82) return tilt(62 - (t - 76) * 11, 55 + (t - 76) * 8);
    if (t < 88) return tilt(-4 - (t - 82) * 9, 103 - (t - 82) * 8);
    if (t < 96) return tilt(-58 + (t - 88) * 4, 55 - (t - 88) * 6);
    return tilt(-26, 6);
}

struct GolfLie {
    uint32_t stroke;
    float x, z;
};

class GolfShot {
public:
    // Observe the golfer's next address, after the ball has landed.
    // A practice swing or a camera pan leaves the stroke unchanged.
    bool Observe(unsigned frame, GolfLie lie) {
        if (frame < 429 && lie.stroke == 1) tee_ = lie;
        if (!tee_ || frame < 590 || lie.stroke != 2) return false;
        const float dx = lie.x - tee_->x, dz = lie.z - tee_->z;
        const float travel2 = dx * dx + dz * dz;
        return travel2 > 100 * 100 && travel2 < 5000 * 5000;
    }

private:
    std::optional<GolfLie> tee_;
};

} // namespace sportscompiled::probe
