#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::hle {

// USA Revision 1. The array variant applies the same left transform to
// every matrix on the right, with a minimum of two matrices.
inline constexpr uint32_t kConcat = 0x800E7658;
inline constexpr uint32_t kConcatArray = 0x800E7724;
inline constexpr uint32_t kTransformPoint = 0x800E8260;
inline constexpr uint32_t kAffineLastPair = 0x804BD660;
inline constexpr uint32_t kAffineArrayPairOffset = 32032;

void Concat(CpuContext* cpu);
void ConcatArray(CpuContext* cpu);
void TransformPoint(CpuContext* cpu);

} // namespace sportscompiled::hle
