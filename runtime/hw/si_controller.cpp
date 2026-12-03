#include "hw/si_controller.h"

namespace sportscompiled::hw {

namespace {

constexpr uint32_t kSiNoRepChannel3Bit = 1u << 3;

} // namespace

void SiController::Reset() noexcept {
    channel_buffers_.fill(0);
    poll_ = 0;
    com_csr_ = 0;
    status_ = 0;
    exi_lock_ = 0;
    comm_ram_.fill(0);
    SyncInterrupt();
}

bool SiController::Read32(uint32_t address, uint32_t& out_value) const noexcept {
    if (address < kBaseAddress || address >= kEndAddress || (address & 3u) != 0) {
        return false;
    }
    if (address < kRegPoll) {
        out_value = channel_buffers_[(address - kBaseAddress) / 4u];
        return true;
    }
    if (address >= kRamBaseAddress) {
        out_value = comm_ram_[(address - kRamBaseAddress) / 4u];
        return true;
    }
    switch (address) {
    case kRegPoll:
        out_value = poll_;
        return true;
    case kRegComCsr:
        out_value = com_csr_;
        return true;
    case kRegStatus:
        out_value = status_;
        return true;
    case kRegExiLock:
        out_value = exi_lock_;
        return true;
    default:
        return false;
    }
}

bool SiController::Write32(uint32_t address, uint32_t value) noexcept {
    if (address < kBaseAddress || address >= kEndAddress || (address & 3u) != 0) {
        return false;
    }
    if (address < kRegPoll) {
        channel_buffers_[(address - kBaseAddress) / 4u] = value;
        return true;
    }
    if (address >= kRamBaseAddress) {
        comm_ram_[(address - kRamBaseAddress) / 4u] = value;
        return true;
    }
    switch (address) {
    case kRegPoll:
        poll_ = value;
        return true;
    case kRegComCsr: {
        const uint32_t remaining_irqs =
            (com_csr_ & kComCsrW1cBits) & ~(value & kComCsrW1cBits);
        const uint32_t preserved_err = com_csr_ & kComCsrComErr;
        com_csr_ = remaining_irqs | preserved_err | (value & kComCsrWritableBits);
        if ((com_csr_ & kComCsrTstart) != 0) {
            ExecuteTransfer();
        } else {
            SyncInterrupt();
        }
        return true;
    }
    case kRegStatus:
        // Error/status bits are W1C; bit 31 (WR) triggers buffer copy on hardware.
        status_ &= ~(value & 0x3F3F3F3Fu);
        return true;
    case kRegExiLock:
        exi_lock_ = value;
        return true;
    default:
        return false;
    }
}

void SiController::ExecuteTransfer() noexcept {
    const uint32_t channel = (com_csr_ & kComCsrChannelMask) >> kComCsrChannelShift;
    const uint32_t norep_bit = kSiNoRepChannel3Bit << ((3u - channel) * 8u);
    status_ |= norep_bit;
    com_csr_ &= ~kComCsrTstart;
    com_csr_ |= kComCsrComErr | kComCsrTcInt;
    SyncInterrupt();
}

void SiController::SyncInterrupt() noexcept {
    const bool tc_pending =
        (com_csr_ & kComCsrTcInt) != 0 && (com_csr_ & kComCsrTcIntMask) != 0;
    const bool rdst_pending =
        (com_csr_ & kComCsrRdstInt) != 0 && (com_csr_ & kComCsrRdstIntMask) != 0;
    pi_.SetInterrupt(ProcessorInterface::kIntSi, tc_pending || rdst_pending);
}

} // namespace sportscompiled::hw
