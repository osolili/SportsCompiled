#pragma once

#include <array>
#include <cstdint>

namespace sportscompiled::probe {

// Wii Remote report bytes, not court-space axes. The fixture calibrates 0x80
// as zero G and 0x9A as one G; rest is level (+Z). This is one synthetic
// gesture, not a reconstruction of a physical swing.
using RemoteAccel = std::array<uint8_t, 3>;
inline constexpr RemoteAccel kRestAccel{0x80, 0x80, 0x9A};
inline constexpr unsigned kSwingFrames = 16;

constexpr RemoteAccel SwingAccel(unsigned frame) {
    return frame < 4 ? RemoteAccel{0xD0, 0xA8, 0xD6} : kRestAccel;
}

} // namespace sportscompiled::probe
