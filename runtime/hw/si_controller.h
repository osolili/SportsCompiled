#pragma once

#include <array>
#include <cstdint>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Wii / GameCube Serial Interface (0xCD006400 - 0xCD0064FF).
// Models the SI poll, control/status, channel buffer, and communication RAM
// registers needed by SIInit, SISetSamplingRate, and __SITransfer.
class SiController {
public:
    static constexpr uint32_t kBaseAddress = 0xCD006400u;
    static constexpr uint32_t kEndAddress = 0xCD006500u;

    static constexpr uint32_t kRegPoll = 0xCD006430u;
    static constexpr uint32_t kRegComCsr = 0xCD006434u;
    static constexpr uint32_t kRegStatus = 0xCD006438u;
    static constexpr uint32_t kRegExiLock = 0xCD00643Cu;
    static constexpr uint32_t kRamBaseAddress = 0xCD006480u;
    static constexpr uint32_t kRamWords = 32;

    // SICOMCSR bits.
    static constexpr uint32_t kComCsrTcInt = 1u << 31;
    static constexpr uint32_t kComCsrTcIntMask = 1u << 30;
    static constexpr uint32_t kComCsrComErr = 1u << 29;
    static constexpr uint32_t kComCsrRdstInt = 1u << 28;
    static constexpr uint32_t kComCsrRdstIntMask = 1u << 27;
    static constexpr uint32_t kComCsrChannelShift = 1;
    static constexpr uint32_t kComCsrChannelMask = 0x3u << kComCsrChannelShift;
    static constexpr uint32_t kComCsrTstart = 1u << 0;

    static constexpr uint32_t kComCsrW1cBits = kComCsrTcInt | kComCsrRdstInt;
    static constexpr uint32_t kComCsrWritableBits =
        kComCsrTcIntMask | kComCsrRdstIntMask | (0x7Fu << 16) | (0x7Fu << 8) |
        kComCsrChannelMask | kComCsrTstart;

    explicit SiController(ProcessorInterface& pi) noexcept : pi_(pi) {
        Reset();
    }

    void Reset() noexcept;

    bool Read32(uint32_t address, uint32_t& out_value) const noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

private:
    void ExecuteTransfer() noexcept;
    void SyncInterrupt() noexcept;

    ProcessorInterface& pi_;
    std::array<uint32_t, 12> channel_buffers_{};
    uint32_t poll_ = 0;
    uint32_t com_csr_ = 0;
    uint32_t status_ = 0;
    uint32_t exi_lock_ = 0;
    std::array<uint32_t, kRamWords> comm_ram_{};
};

} // namespace sportscompiled::hw
