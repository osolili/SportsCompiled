#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace sportscompiled::probe {

// Wii Remote report bytes, not court-space axes. The fixture calibrates 0x80
// as zero G and 0x9A as one G; rest is level (+Z). This is one synthetic
// gesture, not a reconstruction of a physical swing.
using RemoteAccel = std::array<uint8_t, 3>;
inline constexpr RemoteAccel kRestAccel{0x80, 0x80, 0x9A};
inline constexpr unsigned kSwingFrames = 26;

struct CameraPoint {
    uint16_t x, y;
};

// Invert the game's KPAD transform for a mouse in the presentation
// viewport (-1 to +1, right/down positive). The camera X axis runs left.
// The sensor height changes both the origin and the usable camera radius.
inline CameraPoint CameraForPointer(float x, float y, bool bar_above) {
    const float height = bar_above ? 0.15f : -0.35f;
    const float radius = 512.f * (0.75f - std::abs(height)) / 1.25f;
    return {static_cast<uint16_t>(std::lround(511.5f - radius * x)),
            static_cast<uint16_t>(std::lround(383.5f + 512.f * height + radius * y))};
}

constexpr RemoteAccel SwingAccel(unsigned frame) {
    // KPAD maps HID (X, Y, Z) to (-X, -Z, Y). Keep guest Z high
    // and sweep guest XY from (-3.4, 0) through (-2.46, -2.46)
    // to (0, -3.4). A fixed impulse does not trigger Tennis's strike.
    if (frame < 4) return {0xDA, 0xDA, 0x80};
    if (frame < 8) return {0xC0, 0xDA, 0xC0};
    if (frame < 14) return {0x80, 0xDA, 0xDA};
    return kRestAccel;
}

} // namespace sportscompiled::probe
