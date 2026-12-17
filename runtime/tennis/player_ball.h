#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::tennis {

// RSPE01 Rev 1 entry points. All addresses in this interface are guest addresses.
inline constexpr uint32_t kPlayerBall = 0x8021BD48;
inline constexpr uint32_t kPlayerBallPosition = 0x8021BCDC;
inline constexpr uint32_t kAddCandidate = 0x8021C04C;
inline constexpr uint32_t kRemoveCandidate = 0x8021BE50;

void GetPlayerBall(CpuContext* cpu);
void GetPlayerBallPosition(CpuContext* cpu);
void AddCandidate(CpuContext* cpu);
void RemoveCandidate(CpuContext* cpu);

} // namespace sportscompiled::tennis
