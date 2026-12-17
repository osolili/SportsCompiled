#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::hle {

// USA Revision 1. The game uses 256 lookup-table steps per revolution.
inline constexpr uint32_t kSinCosIndex = 0x8002F960;
inline constexpr uint32_t kRotateXYZ = 0x8002FF94;

void SinCosIndex(CpuContext* cpu);
void RotateXYZ(CpuContext* cpu);

} // namespace sportscompiled::hle
