#include "hw/interrupt_controllers.h"
#include "hw/processor_interface.h"

#include <cassert>
#include <cstdint>
#include <vector>

namespace {

using sportscompiled::hw::InterruptControllers;
using sportscompiled::hw::ProcessorInterface;

struct CallbackTrace {
    std::vector<bool> states;
};

void OnPendingChanged(bool pending, void* user_data) {
    auto* trace = static_cast<CallbackTrace*>(user_data);
    trace->states.push_back(pending);
}

void TestInitialStateAndUnimplementedOffsets() {
    ProcessorInterface pi;
    uint32_t value = 0xDEADBEEFu;

    assert(pi.Read32(ProcessorInterface::kRegInterruptCause, value));
    assert(value == ProcessorInterface::kResetSwitchState);

    assert(pi.Read32(ProcessorInterface::kRegInterruptMask, value));
    assert(value == 0u);

    assert(pi.Read32(ProcessorInterface::kRegResetCode, value));
    assert(value == 0u);

    assert(!pi.HasPendingInterrupt());
    assert(pi.PendingInterrupts() == 0u);

    assert(!pi.Read32(0xCC003008u, value));
    assert(!pi.Write32(0xCC003008u, 0x1234u));
    assert(!pi.Write32(ProcessorInterface::kRegResetCode, 0u));
}

void TestMaskWritesAndPendingInterrupts() {
    ProcessorInterface pi;
    CallbackTrace trace;
    pi.SetPendingInterruptCallback(OnPendingChanged, &trace);

    // Mask out all interrupts except nothing: writing reserved upper bits is ignored.
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, 0xFFFF00F0u));
    uint32_t mask = 0;
    assert(pi.Read32(ProcessorInterface::kRegInterruptMask, mask));
    assert(mask == (ProcessorInterface::kIntExi | ProcessorInterface::kIntAi |
                    ProcessorInterface::kIntDsp | ProcessorInterface::kIntMem));
    assert(!pi.HasPendingInterrupt());
    assert(trace.states.empty());

    // Raising a masked interrupt does not make it pending.
    pi.SetInterrupt(ProcessorInterface::kIntVi, true);
    assert(!pi.HasPendingInterrupt());
    assert(pi.PendingInterrupts() == 0u);
    assert(trace.states.empty());

    // Unmasking VI immediately raises a pending interrupt transition.
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask,
                      mask | ProcessorInterface::kIntVi));
    assert(pi.HasPendingInterrupt());
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntVi);
    assert(trace.states == std::vector<bool>({true}));

    // Re-masking VI clears pending status without clearing the cause latch.
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, mask));
    assert(!pi.HasPendingInterrupt());
    assert((pi.InterruptCause() & ProcessorInterface::kIntVi) != 0u);
    assert(trace.states == std::vector<bool>({true, false}));

    // Unmasking again re-asserts pending interrupt; W1C on PI_INTSR clears it.
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask,
                      mask | ProcessorInterface::kIntVi));
    assert(pi.HasPendingInterrupt());
    assert(trace.states == std::vector<bool>({true, false, true}));

    pi.SetInterrupt(ProcessorInterface::kIntDi, true);
    // Writing 0xFFFFFFFF clears all interrupt cause bits, leaving RSWST intact.
    assert(pi.Write32(ProcessorInterface::kRegInterruptCause, 0xFFFFFFFFu));
    assert(!pi.HasPendingInterrupt());
    assert(pi.InterruptCause() == ProcessorInterface::kResetSwitchState);
    assert(trace.states == std::vector<bool>({true, false, true, false}));
}

void TestResetSwitchAndResetCode() {
    ProcessorInterface pi;
    pi.SetResetSwitchPressed(true);
    assert((pi.InterruptCause() & ProcessorInterface::kResetSwitchState) == 0u);
    pi.SetResetSwitchPressed(false);
    assert((pi.InterruptCause() & ProcessorInterface::kResetSwitchState) != 0u);

    pi.SetResetCode(0x80000018u);
    uint32_t reset_code = 0;
    assert(pi.Read32(ProcessorInterface::kRegResetCode, reset_code));
    assert(reset_code == 0x80000018u);
}

void TestInterruptControllerAggregation() {
    ProcessorInterface pi;
    InterruptControllers controllers(pi);

    // Enable the four sub-controller summary lines + ACR as __OSInterruptInit does.
    assert(controllers.Write32(
        ProcessorInterface::kRegInterruptMask,
        ProcessorInterface::kIntExi | ProcessorInterface::kIntAi |
            ProcessorInterface::kIntDsp | ProcessorInterface::kIntMem |
            ProcessorInterface::kIntAcr));

    // Hollywood PPC IRQ -> PI ACR
    controllers.RaiseHollywoodIrq(0x40000000u);
    assert(!pi.HasPendingInterrupt());
    assert(controllers.Write32(InterruptControllers::kRegHollywoodPpcIrqMask,
                               0x40000000u));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntAcr);
    assert(controllers.Write32(InterruptControllers::kRegHollywoodPpcIrqFlag,
                               0x40000000u));
    assert(!pi.HasPendingInterrupt());

    // MI IRQ -> PI MEM
    controllers.RaiseMiInterrupt(0x0001u);
    assert(controllers.Write16(InterruptControllers::kRegMiIntMask, 0x0001u));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntMem);
    assert(controllers.Write16(InterruptControllers::kRegMiIntCause, 0x0001u));
    assert(!pi.HasPendingInterrupt());

    // DSP CSR -> PI DSP (W1C preserves unacknowledged bits)
    controllers.RaiseDspInterrupt(InterruptControllers::kDspCsrAidInt |
                                  InterruptControllers::kDspCsrDspInt);
    assert(controllers.Write16(InterruptControllers::kRegDspCsr,
                               InterruptControllers::kDspCsrAidIntMask));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
    // Writing without W1C bits keeps AIDINT and DSPINT pending, while clearing mask drops PI_DSP.
    assert(controllers.Write16(InterruptControllers::kRegDspCsr, 0u));
    assert(!pi.HasPendingInterrupt());
    uint16_t dsp_csr = 0;
    assert(controllers.Read16(InterruptControllers::kRegDspCsr, dsp_csr));
    assert(dsp_csr == (InterruptControllers::kDspCsrAidInt |
                       InterruptControllers::kDspCsrDspInt));
    assert(controllers.Write16(InterruptControllers::kRegDspCsr,
                               InterruptControllers::kDspCsrW1cBits));
    assert(controllers.Read16(InterruptControllers::kRegDspCsr, dsp_csr));
    assert(dsp_csr == 0u);

    // AI Control -> PI AI
    controllers.RaiseAiInterrupt();
    assert(controllers.Write32(InterruptControllers::kRegAiControl,
                               InterruptControllers::kAiIntMask));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntAi);
    assert(controllers.Write32(InterruptControllers::kRegAiControl,
                               InterruptControllers::kAiInt));
    assert(!pi.HasPendingInterrupt());

    // EXI Channel 1 CPR -> PI EXI
    controllers.RaiseExiInterrupt(1u, InterruptControllers::kExiCprTcInt);
    assert(controllers.Write32(InterruptControllers::kRegExi1Cpr,
                               InterruptControllers::kExiCprTcIntMask));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntExi);
    assert(controllers.Write32(InterruptControllers::kRegExi1Cpr,
                               InterruptControllers::kExiCprTcInt));
    assert(!pi.HasPendingInterrupt());

    // IPC mailbox & control registers (IPCCltInit writes 56 = X2 | IY2 | IY1).
    uint32_t ipc_val = 0;
    assert(controllers.Write32(InterruptControllers::kRegIpcPpcMsg, 0x10203040u));
    assert(controllers.Read32(InterruptControllers::kRegIpcPpcMsg, ipc_val));
    assert(ipc_val == 0x10203040u);
    assert(controllers.Write32(InterruptControllers::kRegIpcPpcCtrl, 56u));
    assert(controllers.Read32(InterruptControllers::kRegIpcPpcCtrl, ipc_val));
    assert(ipc_val == 56u);

    // Hollywood GPIO1BOUT (WPAD sensor bar bit 8 = 0x100) + ACR 0xCD8000xx alias.
    uint32_t gpio1 = 0;
    assert(controllers.Write32(0xCD0000C0u, 0x100u));
    assert(controllers.Read32(0xCD0000C0u, gpio1));
    assert(gpio1 == 0x100u);
    assert(controllers.Write32(0xCD8000C4u, 0x4000u));
    assert(controllers.Read32(0xCD0000C4u, gpio1));
    assert(gpio1 == 0x4000u);

    uint32_t cp_val = 0;
    assert(pi.Write32(ProcessorInterface::kRegCpFifoWrite, 0x01234560u));
    assert(pi.Read32(ProcessorInterface::kRegCpFifoWrite, cp_val));
    assert(cp_val == 0x01234560u);
}

} // namespace

int main() {
    TestInitialStateAndUnimplementedOffsets();
    TestMaskWritesAndPendingInterrupts();
    TestResetSwitchAndResetCode();
    TestInterruptControllerAggregation();
    return 0;
}
