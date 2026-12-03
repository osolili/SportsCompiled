#pragma once

#include <cstdint>

namespace sportscompiled::hw {

// Seeds the low-MEM1 Revolution OS boot globals expected by OSInit and SDK
// subsystems (disc ID, clocks, MEM1/MEM2 bounds, IPC buffer, IOS36 version).
void SeedWiiBootState() noexcept;

} // namespace sportscompiled::hw
