#include "hw/dsp_controller.h"
#include "hw/mi_controller.h"
#include "hw/processor_interface.h"

#include <cassert>
#include <cstdint>

namespace {

using sportscompiled::hw::DspController;
using sportscompiled::hw::MiController;
using sportscompiled::hw::ProcessorInterface;

void TestDspBootSequenceAndAramDma() {
    ProcessorInterface pi;
    DspController dsp(pi);

    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntDsp));

    // Halted reset as performed by __OSInitAudioSystem.
    assert(dsp.Write16(DspController::kRegArSize, 0x0043u));
    const uint16_t init_csr = DspController::kCsrHalt | DspController::kCsrAidInt |
                              DspController::kCsrArInt | DspController::kCsrDspInt |
                              DspController::kCsrRes;
    assert(dsp.Write16(DspController::kRegCsr, init_csr));
    assert(dsp.Write16(DspController::kRegCsr, init_csr | DspController::kCsrReset));

    uint16_t csr = 0;
    assert(dsp.Read16(DspController::kRegCsr, csr));
    assert((csr & DspController::kCsrReset) == 0u);

    // Clear DSP->CPU mailbox check and trigger ARAM DMA.
    uint16_t mbox_hi = 0;
    uint16_t mbox_lo = 0;
    assert(dsp.Read16(DspController::kRegCpuMboxHi, mbox_hi));
    assert((mbox_hi & DspController::kCpuMboxStatusBit) == 0u);

    assert(dsp.Write32(DspController::kRegArDmaMmAddrHi, 0x01000000u));
    assert(dsp.Write32(DspController::kRegArDmaArAddrHi, 0x00000000u));
    assert(dsp.Write32(DspController::kRegArDmaCntHi, 32u));

    assert(dsp.Read16(DspController::kRegCsr, csr));
    assert((csr & DspController::kCsrArInt) != 0u);

    // Mask ARINT in -> raises PI DSP interrupt, then W1C clears it.
    assert(dsp.Write16(DspController::kRegCsr,
                       static_cast<uint16_t>((csr & ~DspController::kCsrW1cBits) |
                                             DspController::kCsrArIntMask)));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
    assert(dsp.Write16(DspController::kRegCsr, csr));
    assert(!pi.HasPendingInterrupt());

    // Release RES and HALT -> DSP boot ROM sends 0xDCD10000 mail.
    assert(dsp.Write16(DspController::kRegCsr, DspController::kCsrHalt));
    assert(dsp.Write16(DspController::kRegCsr, 0u));

    assert(dsp.Read16(DspController::kRegCpuMboxHi, mbox_hi));
    assert((mbox_hi & DspController::kCpuMboxStatusBit) != 0u);
    assert(mbox_hi == static_cast<uint16_t>(DspController::kDspInitDoneMail >> 16));
    assert(dsp.Read16(DspController::kRegCpuMboxLo, mbox_lo));
    assert(mbox_lo == 0u);
    assert(dsp.Read16(DspController::kRegCpuMboxHi, mbox_hi));
    assert((mbox_hi & DspController::kCpuMboxStatusBit) == 0u);
}

void TestMiProtectionAndInterrupts() {
    ProcessorInterface pi;
    MiController mi(pi);

    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntMem));

    assert(mi.Write16(0xCC004020u, 0x0000u));
    assert(mi.Write16(0xCC004010u, 0x00FFu));
    uint16_t prot = 0;
    assert(mi.Read16(0xCC004010u, prot));
    assert(prot == 0x00FFu);

    mi.RaiseInterrupt(0x0010u);
    assert(!pi.HasPendingInterrupt());
    assert(mi.Write16(MiController::kRegIntMask, 0x0010u));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntMem);
    assert(mi.Write16(MiController::kRegIntCause, 0x0010u));
    assert(!pi.HasPendingInterrupt());
}

} // namespace

int main() {
    TestDspBootSequenceAndAramDma();
    TestMiProtectionAndInterrupts();
    return 0;
}
