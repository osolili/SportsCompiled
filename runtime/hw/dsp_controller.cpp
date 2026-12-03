#include "hw/dsp_controller.h"

namespace sportscompiled::hw {

namespace {

uint32_t NormalizeAddress(uint32_t address) noexcept {
    if (address >= 0xCD005000u && address < 0xCD005040u) {
        return address - 0x01000000u;
    }
    return address;
}

} // namespace

void DspController::Reset() noexcept {
    dsp_mbox_hi_ = 0;
    dsp_mbox_lo_ = 0;
    cpu_mbox_hi_ = 0;
    cpu_mbox_lo_ = 0;
    csr_ = 0;
    ar_size_ = 0;
    ar_mode_ = 0;
    ar_refresh_ = 0;
    ar_dma_mmaddr_ = 0;
    ar_dma_araddr_ = 0;
    ar_dma_cnt_ = 0;
    ai_dma_start_hi_ = 0;
    ai_dma_start_lo_ = 0;
    ai_dma_csr_ = 0;
    ai_dma_bytes_left_ = 0;
    pending_init_mail_ = false;
    awaiting_start_vector_ = false;
    SyncInterrupt();
}

bool DspController::Read16(uint32_t address, uint16_t& out_value) noexcept {
    switch (NormalizeAddress(address)) {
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
    case kRegArMode:
        out_value = ar_mode_;
        return true;
    case kRegArRefresh:
        out_value = ar_refresh_;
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
    case kRegAiDmaStartHi:
        out_value = ai_dma_start_hi_;
        return true;
    case kRegAiDmaStartLo:
        out_value = ai_dma_start_lo_;
        return true;
    case kRegAiDmaCsr:
        out_value = ai_dma_csr_;
        return true;
    case kRegAiDmaBytesLeft:
        out_value = ai_dma_bytes_left_;
        return true;
    default:
        return false;
    }
}

bool DspController::Write16(uint32_t address, uint16_t value) noexcept {
    switch (NormalizeAddress(address)) {
    case kRegDspMboxHi:
        dsp_mbox_hi_ = static_cast<uint16_t>(value & ~kCpuMboxStatusBit);
        return true;
    case kRegDspMboxLo: {
        dsp_mbox_lo_ = value;
        const uint32_t mail =
            (static_cast<uint32_t>(dsp_mbox_hi_) << 16) | dsp_mbox_lo_;
        if (mail == kMailSetStartVectorLow31) {
            awaiting_start_vector_ = true;
        } else if (awaiting_start_vector_) {
            awaiting_start_vector_ = false;
            cpu_mbox_hi_ = static_cast<uint16_t>(kDspInitDoneMail >> 16);
            cpu_mbox_lo_ = static_cast<uint16_t>(kDspInitDoneMail & 0xFFFFu);
            csr_ |= kCsrDspInt;
            SyncInterrupt();
        }
        return true;
    }
    case kRegCsr: {
        const uint16_t remaining_irqs =
            static_cast<uint16_t>((csr_ & kCsrW1cBits) & ~(value & kCsrW1cBits));
        const bool is_reset_write = (value & (kCsrReset | kCsrRes)) != 0;
        csr_ = static_cast<uint16_t>(remaining_irqs | (value & kCsrWritableBits));
        if (is_reset_write) {
            // Hardware DSP reset clears reset bits immediately and arms boot ROM mail
            // for when HALT is cleared without asserting reset.
            pending_init_mail_ = true;
            awaiting_start_vector_ = false;
            cpu_mbox_hi_ = 0;
            cpu_mbox_lo_ = 0;
        } else if (pending_init_mail_ && (csr_ & kCsrHalt) == 0) {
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
    case kRegArMode:
        ar_mode_ = value;
        return true;
    case kRegArRefresh:
        ar_refresh_ = value;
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
    case kRegAiDmaStartHi:
        ai_dma_start_hi_ = value;
        return true;
    case kRegAiDmaStartLo:
        ai_dma_start_lo_ = value;
        return true;
    case kRegAiDmaCsr:
        ai_dma_csr_ = value;
        ai_dma_bytes_left_ = static_cast<uint16_t>(value & 0x7FFFu);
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
