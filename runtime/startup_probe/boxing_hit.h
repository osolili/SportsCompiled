#pragma once

#include "hle/nunchuk.h"
#include "startup_probe/remote_motion.h"

namespace sportscompiled::probe {

struct BoxingInput {
    uint16_t buttons = 0;
    RemoteAccel remote{128, 154, 128};
    hle::Nunchuk::Sample nunchuk{128, 128, 128, 154, 128, 3};
};

// Skip the lesson with Minus and advance the introductions with A+B.
// Hold both controllers upright. Alternate a short impulse, a braking
// impulse and a recovery interval on each hand.
constexpr BoxingInput BoxingControls(unsigned frame, unsigned round_frame) {
    BoxingInput input;
    if (!round_frame) {
        if (frame > 100 && frame % 120 < 12) input.buttons = 0x1000;
        if (frame > 150 && frame % 120 >= 60 && frame % 120 < 72) input.buttons = 0x0C00;
    } else if (round_frame >= 12) {
        const unsigned step = (round_frame - 12) % 34;
        auto& axis = (round_frame - 12) % 68 < 34 ? input.nunchuk[4] : input.remote[2];
        axis = step < 4 ? 208 : step < 10 ? 64 : 128;
    }
    return input;
}

class BoxingHit {
public:
    bool Started() const { return started_; }

    // Check both hands independently in KPAD's decoded motion samples.
    // They must move during the round, after observing full health.
    void Motion(float remote_g, float nunchuk_g) {
        if (!started_) return;
        if (remote_g > 1.5f && remote_g < 5.f && nunchuk_g > .5f && nunchuk_g < 1.5f) remote_ = true;
        if (nunchuk_g > 1.5f && nunchuk_g < 5.f && remote_g > .5f && remote_g < 1.5f) nunchuk_ = true;
    }

    bool Observe(unsigned phase, float opponent_health) {
        if (phase != 4 || !(opponent_health >= 0.f && opponent_health <= 1.f)) return false;
        if (opponent_health == 1.f) started_ = true;
        return remote_ && nunchuk_ && opponent_health <= .85f;
    }

private:
    bool started_ = false, remote_ = false, nunchuk_ = false;
};

} // namespace sportscompiled::probe
