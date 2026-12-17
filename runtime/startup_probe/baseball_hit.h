#pragma once

#include "startup_probe/remote_motion.h"

#include <optional>

namespace sportscompiled::probe {

struct BaseballPosition {
    float x, y, z;
};

// The pitch travels down the diagonal from the mound to home plate.
// Read the game's ball every update, including frames with no display copy.
// Keep all ball physics and contact decisions inside the game.
class BaseballHit {
public:
    enum class Event { None, Swing, Contact, Hit };

    Event Observe(std::optional<BaseballPosition> ball) {
        if (swing_age_ < 100) ++swing_age_;
        const auto previous = previous_;
        previous_ = ball;
        if (!ball || !previous) {
            incoming_ = 0;
            outbound_ = false;
            return Event::None;
        }
        const auto [x, y, z] = *ball;
        const float depth = (x + z) * 0.5f;
        const float speed = (previous->x + previous->z) * 0.5f - depth;
        const float distance2 = x * x + z * z;
        if (speed > 1 && speed < 6 && depth > 0 && y > 0 && y < 30) {
            ++incoming_;
            // Allow the controller and the batter's animation time to react.
            if (incoming_ >= 4 && swing_age_ == 100 && depth < 65 && depth < 14 * speed) {
                swing_age_ = 0;
                outbound_ = false;
                return Event::Swing;
            }
        } else {
            incoming_ = 0;
        }
        if (swing_age_ >= 8 && swing_age_ <= 22 && !outbound_ && speed < -0.3f &&
            depth > 0 && distance2 < 32 * 32 && y > 0 && y < 30) {
            outbound_ = true;
            return Event::Contact;
        }
        // A missed pitch can bounce near the catcher behind the plate.
        // Require real flight into the field before calling this a hit.
        if (outbound_ && swing_age_ < 90 && depth > 25 && distance2 > 65 * 65 &&
            distance2 < 400 * 400 && speed < 0) {
            outbound_ = false;
            return Event::Hit;
        }
        return Event::None;
    }

    RemoteAccel Acceleration() const {
        if (swing_age_ < 4) return {143, 174, 128};
        if (swing_age_ < 9) return {205, 196, 128};
        if (swing_age_ < 13) return {185, 173, 163};
        if (swing_age_ < 17) return {133, 160, 153};
        return {128, 154, 128};
    }

private:
    std::optional<BaseballPosition> previous_;
    unsigned incoming_ = 0;
    unsigned swing_age_ = 100;
    bool outbound_ = false;
};

} // namespace sportscompiled::probe
