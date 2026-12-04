#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Video Interface (0xCC002000..0xCC0020FF): 16-bit and aligned 32-bit
// display-timing / framebuffer / DI retrace interrupt registers.
class VideoInterface {
public:
    static constexpr uint32_t kBaseAddress = 0xCC002000u;
    static constexpr uint32_t kEndAddress = 0xCC002100u;
    static constexpr std::size_t kRegCount = 64u;

    static constexpr uint16_t kVerticalTimingOffset = 0x00u;
    static constexpr uint16_t kActiveVideoLinesMask = 0x3FF0u;
    static constexpr uint16_t kDcrOffset = 0x02u;
    static constexpr uint16_t kDpvOffset = 0x2Cu;
    static constexpr uint16_t kDphOffset = 0x2Eu;
    static constexpr uint16_t kDi0HighOffset = 0x30u;
    static constexpr uint16_t kDi3HighOffset = 0x3Cu;
    static constexpr uint16_t kViClkOffset = 0x6Cu;
    static constexpr uint16_t kViSelOffset = 0x6Eu;

    static constexpr uint16_t kDcrReset = 1u << 1;
    static constexpr uint16_t kDiEnable = 1u << 12;
    static constexpr uint16_t kDiInt = 1u << 15;

    using MirrorWriteCallback = void (*)(uint32_t address, uint16_t value, void* user_data);

    explicit VideoInterface(ProcessorInterface& pi) noexcept : pi_(pi) { Reset(); }

    void SetMirrorWriteCallback(MirrorWriteCallback callback, void* user_data) noexcept;
    void Reset() noexcept;

    bool Read16(uint32_t address, uint16_t& out_value) const noexcept;
    bool Write16(uint32_t address, uint16_t value) noexcept;

    bool Read32(uint32_t address, uint32_t& out_value) const noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

    // Simulates a display vertical/beam interrupt and updates PI_INTSR[VI].
    void TriggerDisplayInterrupt(unsigned index = 0u) noexcept;
    void SetBeamPosition(uint16_t dpv, uint16_t dph) noexcept;

    uint16_t ReadRegByOffset(uint32_t offset) const noexcept;

private:
    static bool DecodeOffset(uint32_t address, uint32_t& out_offset) noexcept;
    void WriteRegOffset(uint32_t offset, uint16_t value) noexcept;
    void SyncViInterrupt() noexcept;
    void SyncMirror(uint32_t offset) const noexcept;

    ProcessorInterface& pi_;
    std::array<uint16_t, kRegCount> regs_{};
    MirrorWriteCallback mirror_callback_ = nullptr;
    void* mirror_user_data_ = nullptr;
};

} // namespace sportscompiled::hw
