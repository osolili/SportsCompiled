#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Wii / GameCube External Interface (0xCD006800 - 0xCD00683B).
// Models all 3 EXI channels (CPR, MAR, LENGTH, CR, DATA), synchronous immediate
// and DMA transfers, and the internal 64-byte IPL SRAM device on channel 0 dev 1.
class ExiController {
public:
    static constexpr uint32_t kBaseAddress = 0xCD006800u;
    static constexpr uint32_t kEndAddress = 0xCD00683Cu;
    static constexpr uint32_t kChannelStride = 0x14u;
    static constexpr size_t kChannelCount = 3;
    static constexpr size_t kSramSize = 64;

    // Channel Parameter Register (CPR) bits.
    static constexpr uint32_t kCprExiIntMask = 1u << 0;
    static constexpr uint32_t kCprExiInt = 1u << 1;
    static constexpr uint32_t kCprTcIntMask = 1u << 2;
    static constexpr uint32_t kCprTcInt = 1u << 3;
    static constexpr uint32_t kCprClkMask = 0x7u << 4;
    static constexpr uint32_t kCprCs0B = 1u << 7;
    static constexpr uint32_t kCprCs1B = 1u << 8;
    static constexpr uint32_t kCprCs2B = 1u << 9;
    static constexpr uint32_t kCprCsMask = kCprCs0B | kCprCs1B | kCprCs2B;
    static constexpr uint32_t kCprExtIntMask = 1u << 10;
    static constexpr uint32_t kCprExtInt = 1u << 11;
    static constexpr uint32_t kCprExt = 1u << 12;
    static constexpr uint32_t kCprRomDis = 1u << 13;
    static constexpr uint32_t kCprW1cBits = kCprExiInt | kCprTcInt | kCprExtInt;
    static constexpr uint32_t kCprWritableBits =
        kCprExiIntMask | kCprTcIntMask | kCprClkMask | kCprCsMask |
        kCprExtIntMask | kCprRomDis;

    // Control Register (CR) bits.
    static constexpr uint32_t kCrTstart = 1u << 0;
    static constexpr uint32_t kCrDma = 1u << 1;
    static constexpr uint32_t kCrRwShift = 2;
    static constexpr uint32_t kCrRwMask = 0x3u << kCrRwShift;
    static constexpr uint32_t kCrTlenShift = 4;
    static constexpr uint32_t kCrTlenMask = 0x3u << kCrTlenShift;

    static constexpr uint32_t kTransferRead = 0;
    static constexpr uint32_t kTransferWrite = 1;
    static constexpr uint32_t kTransferReadWrite = 2;

    struct MemoryCallbacks {
        bool (*read)(uint32_t guest_address, uint8_t* dst, size_t length, void* user_data) = nullptr;
        bool (*write)(uint32_t guest_address, const uint8_t* src, size_t length, void* user_data) = nullptr;
        void* user_data = nullptr;
    };

    explicit ExiController(ProcessorInterface& pi) noexcept : pi_(pi) {
        Reset();
    }

    void Reset() noexcept;
    void SetMemoryCallbacks(MemoryCallbacks callbacks) noexcept {
        memory_ = callbacks;
    }

    bool Read32(uint32_t address, uint32_t& out_value) const noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

    void RaiseInterrupt(unsigned channel, uint32_t flags) noexcept;

    uint32_t ChannelCpr(unsigned channel) const noexcept;
    const std::array<uint8_t, kSramSize>& Sram() const noexcept { return sram_; }

private:
    struct Channel {
        uint32_t cpr = 0;
        uint32_t mar = 0;
        uint32_t length = 0;
        uint32_t cr = 0;
        uint32_t data = 0;
    };

    static bool DecodeAddress(uint32_t address, unsigned& channel, uint32_t& reg_offset) noexcept;
    void ExecuteTransfer(unsigned channel) noexcept;
    void HandleChannel0InternalImm(uint32_t rw, uint32_t len) noexcept;
    void HandleChannel0InternalDma(uint32_t rw) noexcept;
    void SyncInterrupt() noexcept;

    ProcessorInterface& pi_;
    MemoryCallbacks memory_{};
    std::array<Channel, kChannelCount> channels_{};
    std::array<uint8_t, kSramSize> sram_{};
    bool sram_cmd_active_ = false;
    bool sram_cmd_write_ = false;
    size_t sram_cursor_ = 0;
};

} // namespace sportscompiled::hw
