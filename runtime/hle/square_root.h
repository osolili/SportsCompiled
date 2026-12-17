#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::hle {

inline constexpr uint32_t kSquareRoot = 0x800C0E84; // USA Rev 1 __ieee754_sqrt
void SquareRoot(CpuContext* cpu);

} // namespace sportscompiled::hle
