#include "hw/interrupt_controllers.h"

namespace sportscompiled::hw {

void InterruptControllers::Reset() noexcept {
    hollywood_irq_flag_ = 0;
    hollywood_irq_mask_ = 0;
    mi_intmr_ = 0;
    mi_intsr_ = 0;
    dsp_csr_ = 0;
    ai_control_ = 0;
    exi_.Reset();
    SyncHollywoodIrq();
    SyncMiInterrupt();
    SyncDspInterrupt();
    SyncAiInterrupt();
}

bool InterruptControllers::Read16(uint32_t address, uint16_t& out_value) const noexcept {
    switch (address) {
    case kRegMiIntMask:
        out_value = mi_intmr_;
        return true;
    case kRegMiIntCause:
        out_value = mi_intsr_;
        return true;
    case kRegDspCsr:
        out_value = dsp_csr_;
        return true;
    default:
        return false;
    }
}

bool InterruptControllers::Write16(uint32_t address, uint16_t value) noexcept {
    switch (address) {
    case kRegMiIntMask:
        mi_intmr_ = value & kMiInterruptBitsMask;
        SyncMiInterrupt();
        return true;
    case kRegMiIntCause:
        mi_intsr_ &= static_cast<uint16_t>(~(value & kMiInterruptBitsMask));
        SyncMiInterrupt();
        return true;
    case kRegDspCsr: {
        const uint16_t remaining_irqs =
            static_cast<uint16_t>((dsp_csr_ & kDspCsrW1cBits) & ~(value & kDspCsrW1cBits));
        dsp_csr_ = static_cast<uint16_t>(remaining_irqs | (value & kDspCsrWritableBits));
        SyncDspInterrupt();
        return true;
    }
    default:
        return false;
    }
}

bool InterruptControllers::Read32(uint32_t address, uint32_t& out_value) const noexcept {
    if (pi_.Read32(address, out_value) || exi_.Read32(address, out_value)) {
        return true;
    }
    switch (address) {
    case kRegHollywoodPpcIrqFlag:
        out_value = hollywood_irq_flag_;
        return true;
    case kRegHollywoodPpcIrqMask:
        out_value = hollywood_irq_mask_;
        return true;
    case kRegAiControl:
        out_value = ai_control_;
        return true;
    default:
        return false;
    }
}

bool InterruptControllers::Write32(uint32_t address, uint32_t value) noexcept {
    if (pi_.Write32(address, value) || exi_.Write32(address, value)) {
        return true;
    }
    switch (address) {
    case kRegHollywoodPpcIrqFlag:
        hollywood_irq_flag_ &= ~value;
        SyncHollywoodIrq();
        return true;
    case kRegHollywoodPpcIrqMask:
        hollywood_irq_mask_ = value;
        SyncHollywoodIrq();
        return true;
    case kRegAiControl: {
        const uint32_t remaining_irq = (ai_control_ & kAiInt) & ~(value & kAiInt);
        ai_control_ = remaining_irq | (value & kAiWritableBits);
        SyncAiInterrupt();
        return true;
    }
    default:
        return false;
    }
}

void InterruptControllers::RaiseHollywoodIrq(uint32_t flags) noexcept {
    hollywood_irq_flag_ |= flags;
    SyncHollywoodIrq();
}

void InterruptControllers::RaiseMiInterrupt(uint16_t flags) noexcept {
    mi_intsr_ |= (flags & kMiInterruptBitsMask);
    SyncMiInterrupt();
}

void InterruptControllers::RaiseDspInterrupt(uint16_t flags) noexcept {
    dsp_csr_ |= (flags & kDspCsrW1cBits);
    SyncDspInterrupt();
}

void InterruptControllers::RaiseAiInterrupt() noexcept {
    ai_control_ |= kAiInt;
    SyncAiInterrupt();
}

void InterruptControllers::RaiseExiInterrupt(unsigned channel, uint32_t flags) noexcept {
    exi_.RaiseInterrupt(channel, flags);
}

void InterruptControllers::SyncHollywoodIrq() noexcept {
    pi_.SetInterrupt(ProcessorInterface::kIntAcr,
                     (hollywood_irq_flag_ & hollywood_irq_mask_) != 0);
}

void InterruptControllers::SyncMiInterrupt() noexcept {
    pi_.SetInterrupt(ProcessorInterface::kIntMem, (mi_intsr_ & mi_intmr_) != 0);
}

void InterruptControllers::SyncDspInterrupt() noexcept {
    const uint16_t pending =
        static_cast<uint16_t>(dsp_csr_ & (dsp_csr_ >> 1) & kDspCsrW1cBits);
    pi_.SetInterrupt(ProcessorInterface::kIntDsp, pending != 0);
}

void InterruptControllers::SyncAiInterrupt() noexcept {
    const bool pending =
        (ai_control_ & kAiInt) != 0 && (ai_control_ & kAiIntMask) != 0;
    pi_.SetInterrupt(ProcessorInterface::kIntAi, pending);
}

} // namespace sportscompiled::hw
