#include "hw/processor_interface.h"

namespace sportscompiled::hw {

void ProcessorInterface::Reset() noexcept {
    interrupt_cause_ = 0;
    interrupt_mask_ = 0;
    cp_fifo_base_ = 0;
    cp_fifo_end_ = 0;
    cp_fifo_write_ = 0;
    reset_code_ = 0;
    reset_switch_pressed_ = false;
    SyncMirror(kRegInterruptCause, InterruptCause());
    SyncMirror(kRegInterruptMask, interrupt_mask_);
    SyncMirror(kRegCpFifoBase, cp_fifo_base_);
    SyncMirror(kRegCpFifoEnd, cp_fifo_end_);
    SyncMirror(kRegCpFifoWrite, cp_fifo_write_);
    SyncMirror(kRegResetCode, reset_code_);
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
    case kRegCpFifoBase:
        out_value = cp_fifo_base_;
        return true;
    case kRegCpFifoEnd:
        out_value = cp_fifo_end_;
        return true;
    case kRegCpFifoWrite:
        out_value = cp_fifo_write_;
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
        SyncMirror(kRegInterruptCause, InterruptCause());
        UpdatePendingInterrupt();
        return true;
    case kRegInterruptMask:
        interrupt_mask_ = value & kInterruptBitsMask;
        SyncMirror(kRegInterruptMask, interrupt_mask_);
        UpdatePendingInterrupt();
        return true;
    case kRegCpFifoBase:
        cp_fifo_base_ = value;
        SyncMirror(kRegCpFifoBase, value);
        return true;
    case kRegCpFifoEnd:
        cp_fifo_end_ = value;
        SyncMirror(kRegCpFifoEnd, value);
        return true;
    case kRegCpFifoWrite:
        cp_fifo_write_ = value;
        SyncMirror(kRegCpFifoWrite, value);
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
    SyncMirror(kRegInterruptCause, InterruptCause());
    UpdatePendingInterrupt();
}

void ProcessorInterface::SetResetSwitchPressed(bool pressed) noexcept {
    reset_switch_pressed_ = pressed;
    SyncMirror(kRegInterruptCause, InterruptCause());
}

void ProcessorInterface::SetResetCode(uint32_t reset_code) noexcept {
    reset_code_ = reset_code;
    SyncMirror(kRegResetCode, reset_code_);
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

void ProcessorInterface::SetMirrorWriteCallback(MirrorWriteCallback callback,
                                                void* user_data) noexcept {
    mirror_callback_ = callback;
    mirror_user_data_ = user_data;
    SyncMirror(kRegInterruptCause, InterruptCause());
    SyncMirror(kRegInterruptMask, interrupt_mask_);
    SyncMirror(kRegCpFifoBase, cp_fifo_base_);
    SyncMirror(kRegCpFifoEnd, cp_fifo_end_);
    SyncMirror(kRegCpFifoWrite, cp_fifo_write_);
    SyncMirror(kRegResetCode, reset_code_);
}

void ProcessorInterface::SyncMirror(uint32_t address, uint32_t value) const noexcept {
    if (mirror_callback_ != nullptr) {
        mirror_callback_(address, value, mirror_user_data_);
    }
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
