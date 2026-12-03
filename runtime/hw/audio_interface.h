#pragma once

#include <cstdint>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Wii / GameCube Audio Interface (0xCD006C00 - 0xCD006C3F, plus 0xCC006C00 and
// ACR 0xCD806C00 aliases). Models AICR, AIVR, AISCNT, and AIIT with PI AI IRQ
// routing and sample-counter advancement when playback is enabled.
class AudioInterface {
public:
    static constexpr uint32_t kOffsetAicr = 0x00u;
    static constexpr uint32_t kOffsetAivr = 0x04u;
    static constexpr uint32_t kOffsetAiscnt = 0x08u;
    static constexpr uint32_t kOffsetAiit = 0x0Cu;

    // AI_AICR bits (matches ogws AI/ai_hardware.h).
    static constexpr uint32_t kAicrPstat = 1u << 0;
    static constexpr uint32_t kAicrAfr = 1u << 1;
    static constexpr uint32_t kAicrAiIntMsk = 1u << 2;
    static constexpr uint32_t kAicrAiInt = 1u << 3;
    static constexpr uint32_t kAicrAiIntVld = 1u << 4;
    static constexpr uint32_t kAicrScReset = 1u << 5;
    static constexpr uint32_t kAicrSampleRate = 1u << 6;
    static constexpr uint32_t kAicrWritableMask =
        kAicrPstat | kAicrAfr | kAicrAiIntMsk | kAicrAiIntVld |
        kAicrScReset | kAicrSampleRate;

    explicit AudioInterface(ProcessorInterface& pi) noexcept : pi_(pi) { Reset(); }

    static bool DecodeOffset(uint32_t address, uint32_t& out_offset) noexcept;

    void Reset() noexcept;

    bool Read16(uint32_t address, uint16_t& out_value) noexcept;
    bool Write16(uint32_t address, uint16_t value) noexcept;

    bool Read32(uint32_t address, uint32_t& out_value) noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

private:
    bool ReadReg32(uint32_t offset, uint32_t& out_value) noexcept;
    bool WriteReg32(uint32_t offset, uint32_t value) noexcept;
    void SyncInterrupt() noexcept;

    ProcessorInterface& pi_;
    uint32_t aicr_ = 0;
    uint32_t aivr_ = 0;
    uint32_t aiscnt_ = 0;
    uint32_t aiit_ = 0;
};

} // namespace sportscompiled::hw
