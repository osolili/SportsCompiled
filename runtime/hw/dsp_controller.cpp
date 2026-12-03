#include "hw/dsp_controller.h"

namespace sportscompiled::hw {

void DspController::Reset() noexcept {
    dsp_mbox_hi_ = 0;
    dsp_mbox_lo_ = 0;
    cpu_mbox_hi_ = 0;
    cpu_mbox_lo_ = 0;
    csr_ = 0;
    ar_size_ = 0;
    ar_dma_mmaddr_ = 0;
    ar_dma_araddr_ = 0;
    ar_dma_cnt_ = 0;
    pending_init_mail_ = false;
    SyncInterrupt();
}

bool DspController::Read16(uint32_t address, uint16_t& out_value) noexcept {
    switch (address) {
    case kRegDspMboxHi:
        out_value = dsp_mbox_hi_;
        return true;
    case kRegDspMboxLo:
        out_value = dsp_mbox_lo_;
        return true;
    case kRegCpuMboxHi:
        out_value = cpu_mbox_hi_;
        return true;
    case kRegCpuMboxLo:
        out_value = cpu_mbox_lo_;
        // Reading the low mailbox half consumes the DSP->CPU mail and clears the status bit.
        cpu_mbox_hi_ &= static_cast<uint16_t>(~kCpuMboxStatusBit);
        return true;
    case kRegCsr:
        out_value = csr_;
        return true;
    case kRegArSize:
        out_value = ar_size_;
        return true;
    case kRegArDmaMmAddrHi:
        out_value = static_cast<uint16_t>(ar_dma_mmaddr_ >> 16);
        return true;
    case kRegArDmaMmAddrLo:
        out_value = static_cast<uint16_t>(ar_dma_mmaddr_ & 0xFFFFu);
        return true;
    case kRegArDmaArAddrHi:
        out_value = static_cast<uint16_t>(ar_dma_araddr_ >> 16);
        return true;
    case kRegArDmaArAddrLo:
        out_value = static_cast<uint16_t>(ar_dma_araddr_ & 0xFFFFu);
        return true;
    case kRegArDmaCntHi:
        out_value = static_cast<uint16_t>(ar_dma_cnt_ >> 16);
        return true;
    case kRegArDmaCntLo:
        out_value = static_cast<uint16_t>(ar_dma_cnt_ & 0xFFFFu);
        return true;
    default:
        return false;
    }
}

bool DspController::Write16(uint32_t address, uint16_t value) noexcept {
    switch (address) {
    case kRegDspMboxHi:
        dsp_mbox_hi_ = static_cast<uint16_t>(value & ~kCpuMboxStatusBit);
        return true;
    case kRegDspMboxLo:
        dsp_mbox_lo_ = value;
        return true;
    case kRegCsr: {
        const uint16_t remaining_irqs =
            static_cast<uint16_t>((csr_ & kCsrW1cBits) & ~(value & kCsrW1cBits));
        const uint16_t prev_halt = csr_ & kCsrHalt;
        csr_ = static_cast<uint16_t>(remaining_irqs | (value & kCsrWritableBits));
        if ((value & kCsrReset) != 0) {
            // Hardware DSP reset clears bit 0 immediately and arms the boot ROM mail
            // for when HALT is later cleared.
            pending_init_mail_ = true;
            cpu_mbox_hi_ = 0;
            cpu_mbox_lo_ = 0;
        }
        if (pending_init_mail_ && prev_halt != 0 && (csr_ & kCsrHalt) == 0 &&
            (csr_ & kCsrRes) == 0) {
            pending_init_mail_ = false;
            cpu_mbox_hi_ = static_cast<uint16_t>(kDspInitDoneMail >> 16);
            cpu_mbox_lo_ = static_cast<uint16_t>(kDspInitDoneMail & 0xFFFFu);
        }
        SyncInterrupt();
        return true;
    }
    case kRegArSize:
        ar_size_ = value;
        return true;
    case kRegArDmaMmAddrHi:
        ar_dma_mmaddr_ = (ar_dma_mmaddr_ & 0x0000FFFFu) | (static_cast<uint32_t>(value) << 16);
        return true;
    case kRegArDmaMmAddrLo:
        ar_dma_mmaddr_ = (ar_dma_mmaddr_ & 0xFFFF0000u) | value;
        return true;
    case kRegArDmaArAddrHi:
        ar_dma_araddr_ = (ar_dma_araddr_ & 0x0000FFFFu) | (static_cast<uint32_t>(value) << 16);
        return true;
    case kRegArDmaArAddrLo:
        ar_dma_araddr_ = (ar_dma_araddr_ & 0xFFFF0000u) | value;
        return true;
    case kRegArDmaCntHi:
        ar_dma_cnt_ = (ar_dma_cnt_ & 0x0000FFFFu) | (static_cast<uint32_t>(value) << 16);
        return true;
    case kRegArDmaCntLo:
        ar_dma_cnt_ = (ar_dma_cnt_ & 0xFFFF0000u) | value;
        csr_ |= kCsrArInt;
        SyncInterrupt();
        return true;
    default:
        return false;
    }
}

bool DspController::Read32(uint32_t address, uint32_t& out_value) noexcept {
    if ((address & 3u) != 0) {
        return false;
    }
    uint16_t hi = 0;
    uint16_t lo = 0;
    if (!Read16(address, hi) || !Read16(address + 2u, lo)) {
        return false;
    }
    out_value = (static_cast<uint32_t>(hi) << 16) | lo;
    return true;
}

bool DspController::Write32(uint32_t address, uint32_t value) noexcept {
    if ((address & 3u) != 0) {
        return false;
    }
    const uint16_t hi = static_cast<uint16_t>(value >> 16);
    const uint16_t lo = static_cast<uint16_t>(value & 0xFFFFu);
    return Write16(address, hi) && Write16(address + 2u, lo);
}

void DspController::RaiseInterrupt(uint16_t flags) noexcept {
    csr_ |= (flags & kCsrW1cBits);
    SyncInterrupt();
}

void DspController::SyncInterrupt() noexcept {
    const uint16_t pending =
        static_cast<uint16_t>(csr_ & (csr_ >> 1) & kCsrW1cBits);
    pi_.SetInterrupt(ProcessorInterface::kIntDsp, pending != 0);
}

} // namespace sportscompiled::hw
