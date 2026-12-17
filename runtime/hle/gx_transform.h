#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::hle {

inline constexpr uint32_t kLoadPosMtxImm = 0x800E327C;
inline constexpr uint32_t kLoadNrmMtxImm = 0x800E32F8;
inline constexpr uint32_t kLoadTexMtxImm = 0x800E33A4;

void LoadPosMtxImm(CpuContext* cpu);
void LoadNrmMtxImm(CpuContext* cpu);
void LoadTexMtxImm(CpuContext* cpu);

} // namespace sportscompiled::hle
