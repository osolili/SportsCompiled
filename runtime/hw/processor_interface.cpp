#include "hw/processor_interface.h"

namespace sportscompiled::hw {

void ProcessorInterface::Reset() noexcept {
    interrupt_cause_ = 0;
    interrupt_mask_ = 0;
    reset_code_ = 0;
    reset_switch_pressed_ = false;
    UpdatePendingInterrupt();
}

bool ProcessorInterface::Read32(uint32_t address, uint32_t& out_value) const noexcept {
    switch (address) {
    case kRegInterruptCause:
        out_value = InterruptCause();
        return true;
    case kRegInterruptMask:
        out_value = interrupt_mask_;
        return true;
    case kRegResetCode:
        out_value = reset_code_;
        return true;
    default:
        return false;
    }
}

bool ProcessorInterface::Write32(uint32_t address, uint32_t value) noexcept {
    switch (address) {
    case kRegInterruptCause:
        // PI_INTSR uses write-1-to-clear on interrupt cause bits; RSWST is read-only.
        interrupt_cause_ &= ~(value & kInterruptBitsMask);
        UpdatePendingInterrupt();
        return true;
    case kRegInterruptMask:
        interrupt_mask_ = value & kInterruptBitsMask;
        UpdatePendingInterrupt();
        return true;
    default:
        return false;
    }
}

void ProcessorInterface::SetInterrupt(uint32_t cause_bits, bool asserted) noexcept {
    const uint32_t masked_bits = cause_bits & kInterruptBitsMask;
    if (asserted) {
        interrupt_cause_ |= masked_bits;
    } else {
        interrupt_cause_ &= ~masked_bits;
    }
    UpdatePendingInterrupt();
}

void ProcessorInterface::SetResetSwitchPressed(bool pressed) noexcept {
    reset_switch_pressed_ = pressed;
}

void ProcessorInterface::SetResetCode(uint32_t reset_code) noexcept {
    reset_code_ = reset_code;
}

uint32_t ProcessorInterface::InterruptCause() const noexcept {
    return (interrupt_cause_ & kInterruptBitsMask) |
           (reset_switch_pressed_ ? 0u : kResetSwitchState);
}

void ProcessorInterface::SetPendingInterruptCallback(PendingInterruptCallback callback,
                                                       void* user_data) noexcept {
    pending_callback_ = callback;
    pending_callback_user_data_ = user_data;
}

void ProcessorInterface::UpdatePendingInterrupt() noexcept {
    const bool pending = HasPendingInterrupt();
    if (pending != interrupt_pending_) {
        interrupt_pending_ = pending;
        if (pending_callback_ != nullptr) {
            pending_callback_(pending, pending_callback_user_data_);
        }
    }
}

} // namespace sportscompiled::hw
