#pragma once

#include <cstdint>

namespace sportscompiled::hw {

// Wii / GameCube Processor Interface (0xCC003000 - 0xCC00303F).
// Implements the interrupt cause/mask registers and reset status needed during
// Revolution OS startup without faking unrelated PI registers.
class ProcessorInterface {
public:
    static constexpr uint32_t kBaseAddress = 0xCC003000u;
    static constexpr uint32_t kEndAddress = 0xCC003040u;

    static constexpr uint32_t kRegInterruptCause = 0xCC003000u;
    static constexpr uint32_t kRegInterruptMask = 0xCC003004u;
    static constexpr uint32_t kRegCpFifoBase = 0xCC00300Cu;
    static constexpr uint32_t kRegCpFifoEnd = 0xCC003010u;
    static constexpr uint32_t kRegCpFifoWrite = 0xCC003014u;
    static constexpr uint32_t kRegResetCode = 0xCC003024u;

    // PI_INTSR / PI_INTMR interrupt bits (0..14).
    static constexpr uint32_t kIntError = 1u << 0;
    static constexpr uint32_t kIntRsw = 1u << 1;
    static constexpr uint32_t kIntDi = 1u << 2;
    static constexpr uint32_t kIntSi = 1u << 3;
    static constexpr uint32_t kIntExi = 1u << 4;
    static constexpr uint32_t kIntAi = 1u << 5;
    static constexpr uint32_t kIntDsp = 1u << 6;
    static constexpr uint32_t kIntMem = 1u << 7;
    static constexpr uint32_t kIntVi = 1u << 8;
    static constexpr uint32_t kIntPeToken = 1u << 9;
    static constexpr uint32_t kIntPeFinish = 1u << 10;
    static constexpr uint32_t kIntCp = 1u << 11;
    static constexpr uint32_t kIntDebug = 1u << 12;
    static constexpr uint32_t kIntHsp = 1u << 13;
    static constexpr uint32_t kIntAcr = 1u << 14;
    static constexpr uint32_t kInterruptBitsMask = 0x00007FFFu;

    // Active-low reset switch state bit in PI_INTSR: 1 = not pressed, 0 = pressed.
    static constexpr uint32_t kResetSwitchState = 1u << 16;

    using PendingInterruptCallback = void (*)(bool pending, void* user_data);
    using MirrorWriteCallback = void (*)(uint32_t address, uint32_t value, void* user_data);

    void Reset() noexcept;

    bool Read32(uint32_t address, uint32_t& out_value) const noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

    void SetInterrupt(uint32_t cause_bits, bool asserted) noexcept;
    void SetResetSwitchPressed(bool pressed) noexcept;
    void SetResetCode(uint32_t reset_code) noexcept;

    uint32_t InterruptCause() const noexcept;
    uint32_t InterruptMask() const noexcept { return interrupt_mask_; }
    uint32_t PendingInterrupts() const noexcept {
        return interrupt_cause_ & interrupt_mask_;
    }
    bool HasPendingInterrupt() const noexcept {
        return PendingInterrupts() != 0;
    }

    void SetPendingInterruptCallback(PendingInterruptCallback callback,
                                     void* user_data = nullptr) noexcept;
    void SetMirrorWriteCallback(MirrorWriteCallback callback, void* user_data = nullptr) noexcept;

private:
    void UpdatePendingInterrupt() noexcept;
    void SyncMirror(uint32_t address, uint32_t value) const noexcept;

    uint32_t interrupt_cause_ = 0;
    uint32_t interrupt_mask_ = 0;
    uint32_t cp_fifo_base_ = 0;
    uint32_t cp_fifo_end_ = 0;
    uint32_t cp_fifo_write_ = 0;
    uint32_t reset_code_ = 0;
    bool reset_switch_pressed_ = false;
    bool interrupt_pending_ = false;
    PendingInterruptCallback pending_callback_ = nullptr;
    void* pending_callback_user_data_ = nullptr;
    MirrorWriteCallback mirror_callback_ = nullptr;
    void* mirror_user_data_ = nullptr;
};

} // namespace sportscompiled::hw
