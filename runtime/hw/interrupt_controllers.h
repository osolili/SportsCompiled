#pragma once

#include <array>
#include <cstdint>

#include "hw/dsp_controller.h"
#include "hw/exi_controller.h"
#include "hw/mi_controller.h"
#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Interrupt-control MMIO registers configured during OS interrupt setup
// (__OSInterruptInit / SetInterruptMask) and aggregated into ProcessorInterface.
class InterruptControllers {
public:
    // Hollywood PPC interrupt controller.
    static constexpr uint32_t kRegIpcPpcMsg = 0xCD000000u;
    static constexpr uint32_t kRegIpcPpcCtrl = 0xCD000004u;
    static constexpr uint32_t kRegIpcArmMsg = 0xCD000008u;
    static constexpr uint32_t kRegIpcArmCtrl = 0xCD00000Cu;
    static constexpr uint32_t kIpcPpcCtrlX1 = 1u << 0;
    static constexpr uint32_t kIpcPpcCtrlY2 = 1u << 1;
    static constexpr uint32_t kIpcPpcCtrlY1 = 1u << 2;
    static constexpr uint32_t kIpcPpcCtrlIy1 = 1u << 3;
    static constexpr uint32_t kIpcPpcCtrlIy2 = 1u << 4;
    static constexpr uint32_t kIpcPpcCtrlX2 = 1u << 5;
    static constexpr uint32_t kIpcPpcCtrlW1cBits = kIpcPpcCtrlY2 | kIpcPpcCtrlY1;
    static constexpr uint32_t kIpcPpcCtrlWritableBits =
        kIpcPpcCtrlX1 | kIpcPpcCtrlIy1 | kIpcPpcCtrlIy2 | kIpcPpcCtrlX2;

    static constexpr uint32_t kRegHollywoodPpcIrqFlag = 0xCD000030u;
    static constexpr uint32_t kRegHollywoodPpcIrqMask = 0xCD000034u;
    static constexpr uint32_t kRegHollywoodGpio1Base = 0xCD0000C0u;
    static constexpr uint32_t kRegHollywoodGpio1End = 0xCD000100u;
    static constexpr uint32_t kRegHollywoodGpio1AliasBase = 0xCD8000C0u;
    static constexpr uint32_t kRegHollywoodGpio1AliasEnd = 0xCD800100u;
    static constexpr uint32_t kRegHollywoodDiFlags = 0xCD800180u;
    static constexpr uint32_t kRegHollywoodGpio2Dir = 0xCD8001CCu;
    static constexpr uint32_t kRegHollywoodGpio2In = 0xCD8001D0u;

    // Memory Interface interrupt registers (16-bit).
    static constexpr uint32_t kRegMiIntMask = 0xCC00401Cu;
    static constexpr uint32_t kRegMiIntCause = 0xCC00401Eu;
    static constexpr uint16_t kMiInterruptBitsMask = 0x001Fu;

    // DSP Control/Status register (16-bit).
    static constexpr uint32_t kRegDspCsr = 0xCC00500Au;
    static constexpr uint16_t kDspCsrPiInt = 1u << 1;
    static constexpr uint16_t kDspCsrHalt = 1u << 2;
    static constexpr uint16_t kDspCsrAidInt = 1u << 3;
    static constexpr uint16_t kDspCsrAidIntMask = 1u << 4;
    static constexpr uint16_t kDspCsrArInt = 1u << 5;
    static constexpr uint16_t kDspCsrArIntMask = 1u << 6;
    static constexpr uint16_t kDspCsrDspInt = 1u << 7;
    static constexpr uint16_t kDspCsrDspIntMask = 1u << 8;
    static constexpr uint16_t kDspCsrW1cBits =
        kDspCsrAidInt | kDspCsrArInt | kDspCsrDspInt;
    static constexpr uint16_t kDspCsrWritableBits =
        kDspCsrPiInt | kDspCsrHalt | kDspCsrAidIntMask | kDspCsrArIntMask |
        kDspCsrDspIntMask;

    // Audio Interface Control register (32-bit).
    static constexpr uint32_t kRegAiControl = 0xCD006C00u;
    static constexpr uint32_t kAiPstat = 1u << 0;
    static constexpr uint32_t kAiAfr = 1u << 1;
    static constexpr uint32_t kAiIntMask = 1u << 2;
    static constexpr uint32_t kAiInt = 1u << 3;
    static constexpr uint32_t kAiIntValid = 1u << 4;
    static constexpr uint32_t kAiSampleCounterReset = 1u << 5;
    static constexpr uint32_t kAiSampleRate = 1u << 6;
    static constexpr uint32_t kAiWritableBits =
        kAiPstat | kAiAfr | kAiIntMask | kAiIntValid | kAiSampleRate;

    // External Interface channel parameter registers (32-bit, channels 0..2).
    static constexpr uint32_t kRegExi0Cpr = 0xCD006800u;
    static constexpr uint32_t kRegExi1Cpr = 0xCD006814u;
    static constexpr uint32_t kRegExi2Cpr = 0xCD006828u;
    static constexpr uint32_t kExiCprExiIntMask = 1u << 0;
    static constexpr uint32_t kExiCprExiInt = 1u << 1;
    static constexpr uint32_t kExiCprTcIntMask = 1u << 2;
    static constexpr uint32_t kExiCprTcInt = 1u << 3;
    static constexpr uint32_t kExiCprExtIntMask = 1u << 10;
    static constexpr uint32_t kExiCprExtInt = 1u << 11;
    static constexpr uint32_t kExiCprExt = 1u << 12;
    static constexpr uint32_t kExiCprRomDis = 1u << 13;
    static constexpr uint32_t kExiCprW1cBits =
        kExiCprExiInt | kExiCprTcInt | kExiCprExtInt;
    static constexpr uint32_t kExiCprWritableBits =
        kExiCprExiIntMask | kExiCprTcIntMask | 0x03F0u | kExiCprExtIntMask |
        kExiCprRomDis;

    explicit InterruptControllers(ProcessorInterface& pi) noexcept
        : pi_(pi), dsp_(pi), mi_(pi), exi_(pi) {}

    DspController& Dsp() noexcept { return dsp_; }
    const DspController& Dsp() const noexcept { return dsp_; }
    MiController& Mi() noexcept { return mi_; }
    const MiController& Mi() const noexcept { return mi_; }
    ExiController& Exi() noexcept { return exi_; }
    const ExiController& Exi() const noexcept { return exi_; }

    void Reset() noexcept;

    bool Read16(uint32_t address, uint16_t& out_value) noexcept;
    bool Write16(uint32_t address, uint16_t value) noexcept;

    bool Read32(uint32_t address, uint32_t& out_value) noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

    void RaiseHollywoodIrq(uint32_t flags) noexcept;
    void RaiseMiInterrupt(uint16_t flags) noexcept;
    void RaiseDspInterrupt(uint16_t flags) noexcept;
    void RaiseAiInterrupt() noexcept;
    void RaiseExiInterrupt(unsigned channel, uint32_t flags) noexcept;

private:
    void SyncHollywoodIrq() noexcept;
    void SyncAiInterrupt() noexcept;

    ProcessorInterface& pi_;
    DspController dsp_;
    MiController mi_;
    ExiController exi_;
    uint32_t ipc_ppc_msg_ = 0;
    uint32_t ipc_ppc_ctrl_ = 0;
    uint32_t ipc_arm_msg_ = 0;
    uint32_t ipc_arm_ctrl_ = 0;
    uint32_t hollywood_irq_flag_ = 0;
    uint32_t hollywood_irq_mask_ = 0;
    uint32_t hollywood_di_flags_ = 0;
    uint32_t hollywood_gpio2_dir_ = 0;
    uint32_t hollywood_gpio2_in_ = 0;
    std::array<uint32_t, 16> hollywood_gpio1_{};
    uint32_t ai_control_ = 0;
};

} // namespace sportscompiled::hw
