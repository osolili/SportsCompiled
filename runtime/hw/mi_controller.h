#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Wii / GameCube Memory Interface (0xCC004000 - 0xCC00402F).
// Models the 16-bit MI protection and interrupt mask/cause registers used by
// OSInterrupt and __OSInitMemoryProtection.
class MiController {
public:
    static constexpr uint32_t kBaseAddress = 0xCC004000u;
    static constexpr uint32_t kEndAddress = 0xCC004030u;

    static constexpr uint32_t kRegIntMask = 0xCC00401Cu;
    static constexpr uint32_t kRegIntCause = 0xCC00401Eu;
    static constexpr uint16_t kInterruptBitsMask = 0x001Fu;

    explicit MiController(ProcessorInterface& pi) noexcept : pi_(pi) {
        Reset();
    }

    void Reset() noexcept;

    bool Read16(uint32_t address, uint16_t& out_value) const noexcept;
    bool Write16(uint32_t address, uint16_t value) noexcept;

    void RaiseInterrupt(uint16_t flags) noexcept;

private:
    void SyncInterrupt() noexcept;

    ProcessorInterface& pi_;
    std::array<uint16_t, (kEndAddress - kBaseAddress) / 2u> regs_{};
};

} // namespace sportscompiled::hw
