#include "hw/gx_interface.h"
#include "hw/processor_interface.h"
#include "hw/video_interface.h"

#include <cassert>
#include <cstdint>
#include <vector>

namespace {

using sportscompiled::hw::GxInterface;
using sportscompiled::hw::ProcessorInterface;
using sportscompiled::hw::VideoInterface;

struct MirrorLog {
    uint32_t last_addr = 0;
    uint16_t last_val = 0;
};

void OnMirror16(uint32_t address, uint16_t value, void* user_data) {
    auto* log = static_cast<MirrorLog*>(user_data);
    log->last_addr = address;
    log->last_val = value;
}

void TestVideoInterfaceRegistersAndRetraceIrq() {
    ProcessorInterface pi;
    VideoInterface vi(pi);
    MirrorLog mirror;
    vi.SetMirrorWriteCallback(OnMirror16, &mirror);

    // Enable VI interrupt in PI.
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntVi));

    // VI_DCR reset bit clears automatically on write while mode bits stick.
    assert(vi.Write16(VideoInterface::kBaseAddress + VideoInterface::kDcrOffset,
                      static_cast<uint16_t>(VideoInterface::kDcrReset | 0x0001u)));
    uint16_t val16 = 0;
    assert(vi.Read16(VideoInterface::kBaseAddress + VideoInterface::kDcrOffset, val16));
    assert(val16 == 0x0001u);

    // 32-bit write/read on VI_DI0 enables interrupt line cleanly and fires PI_INTSR[VI].
    assert(vi.Write32(0xCC002030u, static_cast<uint32_t>(VideoInterface::kDiEnable) << 16));
    assert(!pi.HasPendingInterrupt());
    vi.TriggerDisplayInterrupt(0u);
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntVi);

    uint32_t val32 = 0;
    assert(vi.Read32(0xCC002030u, val32));
    assert((val32 & (static_cast<uint32_t>(VideoInterface::kDiInt) << 16)) != 0u);
    assert(mirror.last_addr == 0xCC002030u);

    // Clearing bit 15 of VI_DI0 drops PI_INTSR[VI].
    assert(vi.Write16(0xCC002030u, VideoInterface::kDiEnable));
    assert(!pi.HasPendingInterrupt());
}

void TestGxCpPeAndFifoStream() {
    ProcessorInterface pi;
    GxInterface gx(pi);

    // Default CP_SR reports read/cmd idle.
    uint16_t cp_sr = 0;
    assert(gx.Read16(GxInterface::kCpBase + GxInterface::kCpStatus, cp_sr));
    assert((cp_sr & (GxInterface::kCpSrReadIdle | GxInterface::kCpSrCmdIdle)) ==
           (GxInterface::kCpSrReadIdle | GxInterface::kCpSrCmdIdle));

    // Writing CP write pointer mirrors RD_PTR and clears RW_DIST.
    assert(gx.Write16(GxInterface::kCpBase + GxInterface::kCpFifoWrPtrLo, 0x1200u));
    uint16_t rd_lo = 0;
    assert(gx.Read16(GxInterface::kCpBase + GxInterface::kCpFifoRdPtrLo, rd_lo));
    assert(rd_lo == 0x1200u);

    // Enable PE TOKEN and FINISH interrupts in PI + PE_SR.
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask,
                      ProcessorInterface::kIntPeToken | ProcessorInterface::kIntPeFinish));
    assert(gx.Write16(GxInterface::kPeBase + GxInterface::kPeStatus,
                      GxInterface::kPeSrTokenMask | GxInterface::kPeSrFinishMask));

    // Stream BP PE_TOKEN_INT (0x48, token=0x1337) and PE_DONE (0x45) through WGPipe.
    gx.WriteFifo8(0x61u);
    gx.WriteFifo32((0x48u << 24) | 0x1337u);
    assert(gx.BpWriteCount() == 1u);
    assert(gx.PeToken() == 0x1337u);
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntPeToken);

    gx.WriteFifo8(0x61u);
    gx.WriteFifo32(0x45u << 24);
    assert(gx.BpWriteCount() == 2u);
    assert(pi.PendingInterrupts() == (ProcessorInterface::kIntPeToken | ProcessorInterface::kIntPeFinish));

    // W1C clears PE_SR latches.
    assert(gx.Write16(GxInterface::kPeBase + GxInterface::kPeStatus,
                      GxInterface::kPeSrW1cBits | GxInterface::kPeSrTokenMask |
                          GxInterface::kPeSrFinishMask));
    assert(!pi.HasPendingInterrupt());

    // Stream CP reg write (0x08) and XF multi-reg write (0x10).
    gx.WriteFifo8(0x08u);
    gx.WriteFifo8(0x50u);
    gx.WriteFifo32(0xAABBCCDDu);
    assert(gx.CpWriteCount() == 1u);
    assert(gx.CpReg(0x50u) == 0xAABBCCDDu);

    gx.WriteFifo8(0x10u);
    gx.WriteFifo32((1u << 16) | 0x1008u); // 2 XF words
    gx.WriteFifoFloat(1.0f);
    gx.WriteFifoFloat(2.0f);
    assert(gx.XfWriteCount() == 2u);
}

} // namespace

int main() {
    TestVideoInterfaceRegistersAndRetraceIrq();
    TestGxCpPeAndFifoStream();
    return 0;
}
