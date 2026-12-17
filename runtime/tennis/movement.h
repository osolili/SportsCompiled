#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::tennis {

inline constexpr uint32_t kMovePlayer = 0x802181D8;
inline constexpr uint32_t kResolveMovement = 0x80217B88;

// The original front player is limited by the depth of their partner.
// The additional player in 3v3 has an independent target at midcourt.
enum class Formation { Doubles, Independent };
void MovePlayer(CpuContext* cpu, Formation formation);

} // namespace sportscompiled::tennis
