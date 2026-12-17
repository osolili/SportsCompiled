#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::hle {

inline constexpr uint32_t kNextOutsidePlane = 0x801BE574; // USA Revision 1

// Resume the camera-space sphere test. A caller can ask for all the
// outside planes by repeating the call until it returns zero.
void NextOutsidePlane(CpuContext* cpu);

} // namespace sportscompiled::hle
