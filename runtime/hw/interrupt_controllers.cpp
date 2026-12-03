#include "hw/interrupt_controllers.h"

namespace sportscompiled::hw {

void InterruptControllers::Reset() noexcept {
    ipc_ppc_msg_ = 0;
    ipc_ppc_ctrl_ = 0;
    ipc_arm_msg_ = 0;
    ipc_arm_ctrl_ = 0;
    hollywood_irq_flag_ = 0;
    hollywood_irq_mask_ = 0;
    hollywood_di_flags_ = 0;
    hollywood_gpio2_dir_ = 0;
    hollywood_gpio2_in_ = 0;
    hollywood_gpio1_.fill(0u);
    ai_control_ = 0;
    dsp_.Reset();
    mi_.Reset();
    exi_.Reset();
    SyncHollywoodIrq();
    SyncAiInterrupt();
}

bool InterruptControllers::Read16(uint32_t address, uint16_t& out_value) noexcept {
    return mi_.Read16(address, out_value) || dsp_.Read16(address, out_value);
}

bool InterruptControllers::Write16(uint32_t address, uint16_t value) noexcept {
    return mi_.Write16(address, value) || dsp_.Write16(address, value);
}

bool InterruptControllers::Read32(uint32_t address, uint32_t& out_value) noexcept {
    if (pi_.Read32(address, out_value) || dsp_.Read32(address, out_value) ||
        exi_.Read32(address, out_value)) {
        return true;
    }
    const uint32_t gpio1_addr =
        (address >= kRegHollywoodGpio1AliasBase && address < kRegHollywoodGpio1AliasEnd)
            ? (address - 0x00800000u)
            : address;
    if (gpio1_addr >= kRegHollywoodGpio1Base && gpio1_addr < kRegHollywoodGpio1End &&
        (gpio1_addr & 3u) == 0u) {
        out_value = hollywood_gpio1_[(gpio1_addr - kRegHollywoodGpio1Base) / 4u];
        return true;
    }
    switch (address) {
    case kRegIpcPpcMsg:
        out_value = ipc_ppc_msg_;
        return true;
    case kRegIpcPpcCtrl:
        out_value = ipc_ppc_ctrl_;
        return true;
    case kRegIpcArmMsg:
        out_value = ipc_arm_msg_;
        return true;
    case kRegIpcArmCtrl:
        out_value = ipc_arm_ctrl_;
        return true;
    case kRegHollywoodPpcIrqFlag:
        out_value = hollywood_irq_flag_;
        return true;
    case kRegHollywoodPpcIrqMask:
        out_value = hollywood_irq_mask_;
        return true;
    case kRegHollywoodDiFlags:
        out_value = hollywood_di_flags_;
        return true;
    case kRegHollywoodGpio2Dir:
        out_value = hollywood_gpio2_dir_;
        return true;
    case kRegHollywoodGpio2In:
        out_value = hollywood_gpio2_in_;
        return true;
    case kRegAiControl:
        out_value = ai_control_;
        return true;
    default:
        return false;
    }
}

bool InterruptControllers::Write32(uint32_t address, uint32_t value) noexcept {
    if (pi_.Write32(address, value) || dsp_.Write32(address, value) ||
        exi_.Write32(address, value)) {
        return true;
    }
    const uint32_t gpio1_addr =
        (address >= kRegHollywoodGpio1AliasBase && address < kRegHollywoodGpio1AliasEnd)
            ? (address - 0x00800000u)
            : address;
    if (gpio1_addr >= kRegHollywoodGpio1Base && gpio1_addr < kRegHollywoodGpio1End &&
        (gpio1_addr & 3u) == 0u) {
        hollywood_gpio1_[(gpio1_addr - kRegHollywoodGpio1Base) / 4u] = value;
        return true;
    }
    switch (address) {
    case kRegIpcPpcMsg:
        ipc_ppc_msg_ = value;
        return true;
    case kRegIpcPpcCtrl: {
        const uint32_t remaining =
            (ipc_ppc_ctrl_ & kIpcPpcCtrlW1cBits) & ~(value & kIpcPpcCtrlW1cBits);
        ipc_ppc_ctrl_ = remaining | (value & kIpcPpcCtrlWritableBits);
        return true;
    }
    case kRegIpcArmMsg:
        ipc_arm_msg_ = value;
        return true;
    case kRegIpcArmCtrl:
        ipc_arm_ctrl_ = value;
        return true;
    case kRegHollywoodPpcIrqFlag:
        hollywood_irq_flag_ &= ~value;
        SyncHollywoodIrq();
        return true;
    case kRegHollywoodPpcIrqMask:
        hollywood_irq_mask_ = value;
        SyncHollywoodIrq();
        return true;
    case kRegHollywoodDiFlags:
        hollywood_di_flags_ = value;
        return true;
    case kRegHollywoodGpio2Dir:
        hollywood_gpio2_dir_ = value;
        return true;
    case kRegHollywoodGpio2In:
        hollywood_gpio2_in_ = value;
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
    mi_.RaiseInterrupt(flags);
}

void InterruptControllers::RaiseDspInterrupt(uint16_t flags) noexcept {
    dsp_.RaiseInterrupt(flags);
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

void InterruptControllers::SyncAiInterrupt() noexcept {
    const bool pending =
        (ai_control_ & kAiInt) != 0 && (ai_control_ & kAiIntMask) != 0;
    pi_.SetInterrupt(ProcessorInterface::kIntAi, pending);
}

} // namespace sportscompiled::hw
