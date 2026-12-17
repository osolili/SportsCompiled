#pragma once

#include <cstdint>

struct CpuContext;

namespace sportscompiled::hle {

inline constexpr uint32_t kNextMeshContact = 0x801BCC84; // USA Revision 1

// Scan a zero-terminated triangle list for the next sphere contact.
void NextMeshContact(CpuContext* cpu);

} // namespace sportscompiled::hle
