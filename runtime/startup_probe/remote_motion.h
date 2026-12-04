#pragma once

#include <array>
#include <cstdint>

namespace sportscompiled::probe {

// Wii Remote report bytes, not court-space axes. The fixture calibrates 0x80
// as zero G and 0x9A as one G; rest is level (+Z). This is one synthetic
// gesture, not a reconstruction of a physical swing.
using RemoteAccel = std::array<uint8_t, 3>;
inline constexpr RemoteAccel kRestAccel{0x80, 0x80, 0x9A};
inline constexpr unsigned kSwingFrames = 26;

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
