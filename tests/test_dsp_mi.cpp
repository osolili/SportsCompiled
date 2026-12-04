#include "hw/audio_interface.h"
#include "hw/dsp_controller.h"
#include "hw/mi_controller.h"
#include "hw/processor_interface.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <vector>

namespace {

using sportscompiled::hw::AudioInterface;
using sportscompiled::hw::DspController;
using sportscompiled::hw::MiController;
using sportscompiled::hw::ProcessorInterface;

uint16_t ReadDsp16(DspController& dsp, uint32_t address) {
    uint16_t value = 0;
    assert(dsp.Read16(address, value));
    return value;
}

void ProgramAudioDma(DspController& dsp, uint32_t address, uint16_t blocks, bool play = true) {
    assert(dsp.Write32(DspController::kRegAiDmaStartHi, address));
    assert(dsp.Write16(DspController::kRegAiDmaCsr,
                       blocks | (play ? DspController::kAiDmaPlay : 0u)));
}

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
    assert((mbox_hi & DspController::kMboxStatusBit) == 0u);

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

    // Release RES and HALT -> the OS boot program sends its polled 0x80544348.
    assert(dsp.Write16(DspController::kRegCsr, DspController::kCsrHalt));
    assert(dsp.Write16(DspController::kRegCsr, 0u));

    assert(dsp.Read16(DspController::kRegCpuMboxHi, mbox_hi));
    assert(mbox_hi == 0x8054u);
    assert(dsp.Read16(DspController::kRegCpuMboxLo, mbox_lo));
    assert(mbox_lo == 0x4348u);
    assert(dsp.Read16(DspController::kRegCpuMboxHi, mbox_hi));
    assert((mbox_hi & DspController::kMboxStatusBit) == 0u);
    assert((ReadDsp16(dsp, DspController::kRegCsr) & DspController::kCsrDspInt) == 0u);
}

void SendDspMail(DspController& dsp, uint32_t mail) {
    // The guest writes two halves, then checks the to-DSP busy bit.
    assert(dsp.Write16(0xCD005000u, static_cast<uint16_t>(mail >> 16)));
    assert((ReadDsp16(dsp, DspController::kRegDspMboxHi) &
            DspController::kMboxStatusBit) == 0u);
    assert(dsp.Write16(DspController::kRegDspMboxLo, static_cast<uint16_t>(mail)));
    assert((ReadDsp16(dsp, DspController::kRegDspMboxHi) &
            DspController::kMboxStatusBit) == 0u);
}

bool CpuMailboxFull(DspController& dsp) {
    return (ReadDsp16(dsp, DspController::kRegCpuMboxHi) & DspController::kMboxStatusBit) != 0u;
}

uint32_t ReadCpuMail(DspController& dsp) {
    uint32_t word = 0;
    assert(CpuMailboxFull(dsp));
    assert(dsp.Read32(0xCD005004u, word));
    return word;
}

void StartDspBootRom(DspController& dsp, uint16_t masks) {
    // DSPInit sets RES, then clears HALT. __DSP_boot_task polls for this mail.
    assert(dsp.Write16(DspController::kRegCsr, DspController::kCsrRes | masks));
    assert(!CpuMailboxFull(dsp));
    assert(dsp.Write16(DspController::kRegCsr, masks));
    assert(ReadCpuMail(dsp) == 0x8071FEEDu);
    assert(!CpuMailboxFull(dsp));
    assert((ReadDsp16(dsp, DspController::kRegCsr) & DspController::kCsrDspInt) == 0u);
}

constexpr std::array<uint32_t, 10> kAxBootMails{
    0x80F3A001u, 0x803AC840u, 0x80F3C002u, 0u, 0x80F3A002u,
    0x2000u, 0x80F3B002u, 0u, 0x80F3D001u, 0x0010u,
};

void LoadAxTask(DspController& dsp) {
    for (std::size_t i = 0; i + 1u < kAxBootMails.size(); ++i) {
        SendDspMail(dsp, kAxBootMails[i]);
        assert(!CpuMailboxFull(dsp));
    }
    SendDspMail(dsp, kAxBootMails.back());
}

void TestAxBootTask() {
    ProcessorInterface pi;
    DspController dsp(pi);
    constexpr uint16_t mask = DspController::kCsrDspIntMask;
    constexpr uint16_t ack = mask | DspController::kCsrDspInt;
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntDsp));

    StartDspBootRom(dsp, 0u);
    // A start-vector pair alone is not enough; nor is a different IRAM image.
    SendDspMail(dsp, 0x80F3D001u);
    SendDspMail(dsp, 0x0010u);
    for (uint32_t mail : kAxBootMails) {
        SendDspMail(dsp, mail == 0x803AC840u ? 0x803AC880u : mail);
    }
    assert(!CpuMailboxFull(dsp));
    assert(!pi.HasPendingInterrupt());

    LoadAxTask(dsp);
    assert(!pi.HasPendingInterrupt());
    assert((ReadDsp16(dsp, DspController::kRegCsr) & DspController::kCsrDspInt) != 0u);
    assert(dsp.Write16(DspController::kRegCsr, mask));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
    assert(ReadCpuMail(dsp) == 0xDCD10000u);
    assert(!CpuMailboxFull(dsp));
    // Mailbox consumption is independent of interrupt acknowledgment.
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
    assert(dsp.Write16(DspController::kRegCsr, ack));
    assert(!pi.HasPendingInterrupt());
}

struct AxSubmission {
    uint32_t address;
    uint16_t size;
    bool operator==(const AxSubmission&) const = default;
};

void TestAxFrameMailboxHandshake() {
    ProcessorInterface pi;
    DspController dsp(pi);
    constexpr uint16_t mask = DspController::kCsrDspIntMask;
    constexpr uint16_t ack = mask | DspController::kCsrDspInt;
    std::vector<AxSubmission> submissions;
    dsp.SetAxCommandListCallback([](uint32_t address, uint16_t bytes, void* opaque) {
        static_cast<std::vector<AxSubmission>*>(opaque)->push_back({address, bytes});
    }, &submissions);
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntDsp));
    StartDspBootRom(dsp, mask);
    LoadAxTask(dsp);
    assert(dsp.Write16(DspController::kRegCsr, ack));
    assert(ReadCpuMail(dsp) == 0xDCD10000u);

    SendDspMail(dsp, 0xBABE0040u); // 64 words is the wrong unit for the size mail.
    SendDspMail(dsp, 0x8042E280u);
    assert(submissions.empty());
    assert(!CpuMailboxFull(dsp));
    assert(!pi.HasPendingInterrupt());

    const auto submit_and_drain = [&](uint32_t address) {
        SendDspMail(dsp, 0xBABE0080u);
        assert(!CpuMailboxFull(dsp));
        SendDspMail(dsp, address);
        assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
        // The guest handler acks before reading the mailbox. Reading high is
        // non-destructive; only the low read makes space for YIELD.
        assert(dsp.Write16(DspController::kRegCsr, ack));
        assert(!pi.HasPendingInterrupt());
        assert(CpuMailboxFull(dsp));
        assert(CpuMailboxFull(dsp));
        assert(ReadCpuMail(dsp) == 0xDCD10004u);
        assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
        assert(dsp.Write16(DspController::kRegCsr, ack));
        assert(ReadCpuMail(dsp) == 0xDCD10002u);
        assert(!CpuMailboxFull(dsp));
        assert(!pi.HasPendingInterrupt());
    };

    submit_and_drain(0x8042E280u);
    assert((submissions == std::vector<AxSubmission>{{0x0042E280u, 128u}}));
    SendDspMail(dsp, 0xCDD10003u); // Single-task __DSPHandler answers CONTINUE.
    assert(!CpuMailboxFull(dsp));
    assert(!pi.HasPendingInterrupt());
    submit_and_drain(0xD0001080u);
    assert((submissions == std::vector<AxSubmission>{{0x0042E280u, 128u},
                                                      {0x10001080u, 128u}}));

    SendDspMail(dsp, 0xCDD10000u); // Explicit RESUME, unlike CONTINUE, sends an IRQ.
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
    assert(dsp.Write16(DspController::kRegCsr, ack));
    assert(ReadCpuMail(dsp) == 0xDCD10001u);
    assert(!pi.HasPendingInterrupt());

    submit_and_drain(0x8042E300u);
    SendDspMail(dsp, 0xCDD10002u); // RESET returns us to the boot ROM.
    assert(ReadCpuMail(dsp) == 0x8071FEEDu);
    assert(!CpuMailboxFull(dsp));
    assert(!pi.HasPendingInterrupt());
}

void TestAxMailboxHaltAndReset() {
    ProcessorInterface pi;
    DspController dsp(pi);
    constexpr uint16_t mask = DspController::kCsrDspIntMask;
    constexpr uint16_t ack = mask | DspController::kCsrDspInt;
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntDsp));
    StartDspBootRom(dsp, mask);
    LoadAxTask(dsp);
    assert(dsp.Write16(DspController::kRegCsr, ack));
    assert(ReadCpuMail(dsp) == 0xDCD10000u);

    assert(dsp.Write16(DspController::kRegCsr, mask | DspController::kCsrHalt));
    assert(dsp.Write32(DspController::kRegDspMboxHi, 0xBABE0080u));
    assert(ReadDsp16(dsp, DspController::kRegDspMboxHi) == 0xBABEu);
    assert(!CpuMailboxFull(dsp));
    assert(dsp.Write16(DspController::kRegCsr, mask));
    assert(ReadDsp16(dsp, DspController::kRegDspMboxHi) == 0x3ABEu);
    SendDspMail(dsp, 0x8042E280u);
    assert(CpuMailboxFull(dsp));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);

    // A reset cancels the unread SYNC and the queued YIELD without touching AID.
    dsp.RaiseInterrupt(DspController::kCsrAidInt);
    StartDspBootRom(dsp, mask);
    assert(!pi.HasPendingInterrupt());
    assert((ReadDsp16(dsp, DspController::kRegCsr) & DspController::kCsrAidInt) != 0u);
    SendDspMail(dsp, 0xBABE0080u);
    SendDspMail(dsp, 0x8042E280u);
    assert(!CpuMailboxFull(dsp));
}

void TestAxImmediateInterruptDispatch() {
    ProcessorInterface pi;
    DspController dsp(pi);
    constexpr uint16_t mask = DspController::kCsrDspIntMask;
    constexpr uint16_t ack = mask | DspController::kCsrDspInt;
    struct Context {
        ProcessorInterface& pi;
        DspController& dsp;
        std::vector<uint32_t> mails{};
        bool handling = false;
    } ctx{pi, dsp};
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntDsp));
    pi.SetPendingInterruptCallback([](bool pending, void* opaque) {
        auto& ctx = *static_cast<Context*>(opaque);
        if (!pending || ctx.handling) {
            return;
        }
        ctx.handling = true;
        while (ctx.pi.HasPendingInterrupt()) {
            assert(ctx.dsp.Write16(DspController::kRegCsr, ack));
            const uint32_t mail = ReadCpuMail(ctx.dsp);
            ctx.mails.push_back(mail);
            if (mail == 0xDCD10002u) {
                SendDspMail(ctx.dsp, 0xCDD10003u);
            }
        }
        ctx.handling = false;
    }, &ctx);

    StartDspBootRom(dsp, mask);
    LoadAxTask(dsp);
    for (uint32_t address : {0x8042E280u, 0x8042E300u}) {
        SendDspMail(dsp, 0xBABE0080u);
        SendDspMail(dsp, address);
    }

    assert((ctx.mails == std::vector<uint32_t>{0xDCD10000u, 0xDCD10004u, 0xDCD10002u,
                                              0xDCD10004u, 0xDCD10002u}));
    assert(!pi.HasPendingInterrupt());
    assert(!CpuMailboxFull(dsp));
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

void TestAudioInterface() {
    ProcessorInterface pi;
    AudioInterface ai(pi);

    // PSTAT enables AISCNT increment on reads; SCRESET resets counter.
    assert(ai.Write32(0xCD006C00u, AudioInterface::kAicrPstat));
    uint32_t s0 = 0;
    uint32_t s1 = 0;
    assert(ai.Read32(0xCD006C08u, s0));
    assert(ai.Read32(0xCD806C08u, s1));
    assert(s1 == s0 + 1u);

    assert(ai.Write32(0xCD006C00u, AudioInterface::kAicrScReset | AudioInterface::kAicrPstat));
    uint32_t aicr = 0;
    assert(ai.Read32(0xCC006C00u, aicr));
    assert((aicr & AudioInterface::kAicrScReset) != 0u);
}

void TestDspAudioDmaCadenceAndInterrupts() {
    ProcessorInterface pi;
    DspController dsp(pi);
    constexpr uint16_t ax_blocks = 384u / 32u;
    constexpr uint32_t ax_period_ns = 3'000'000u;
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask,
                      ProcessorInterface::kIntDsp | ProcessorInterface::kIntAi));

    // Both Hollywood aliases address the same registers. Reads alone do not consume DMA.
    assert(dsp.Write32(0xCD005030u, 0x01234560u));
    assert(dsp.Write16(0xCD005036u, DspController::kAiDmaPlay | ax_blocks));
    assert(ReadDsp16(dsp, 0xCD00503Au) == ax_blocks);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == ax_blocks);

    dsp.AdvanceAudioDma(249'999u);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == ax_blocks);
    dsp.AdvanceAudioDma(1u);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == ax_blocks - 1u);
    dsp.AdvanceAudioDma(ax_period_ns - 250'001u);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 1u);
    assert((ReadDsp16(dsp, DspController::kRegCsr) & DspController::kCsrAidInt) == 0u);

    dsp.AdvanceAudioDma(1u);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == ax_blocks);
    assert(ReadDsp16(dsp, DspController::kRegCsr) == DspController::kCsrAidInt);
    assert(!pi.HasPendingInterrupt());

    // Unmasking a latched AID interrupt raises PI DSP, not the separate PI AI line.
    assert(dsp.Write16(DspController::kRegCsr, DspController::kCsrAidIntMask));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
    dsp.RaiseInterrupt(DspController::kCsrArInt);
    const uint16_t ack = DspController::kCsrAidIntMask | DspController::kCsrAidInt;
    assert(dsp.Write16(DspController::kRegCsr, ack));
    assert(!pi.HasPendingInterrupt());
    assert(ReadDsp16(dsp, DspController::kRegCsr) ==
           (DspController::kCsrAidIntMask | DspController::kCsrArInt));

    dsp.AdvanceAudioDma(ax_period_ns);
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntDsp);
    assert(dsp.Write16(DspController::kRegCsr, ack));
    assert(!pi.HasPendingInterrupt());
}

struct AudioCapture {
    static constexpr uint32_t kBase = 0x10000100u;
    std::array<uint8_t, 64> ram{};
    std::vector<uint32_t> reads;
    std::vector<uint8_t> captured;

    static bool Read(uint32_t address, uint8_t* dst, std::size_t length, void* opaque) {
        auto& self = *static_cast<AudioCapture*>(opaque);
        assert(length == DspController::kAiDmaBlockBytes);
        self.reads.push_back(address);
        if (address < kBase || address - kBase > self.ram.size() - length) {
            return false;
        }
        std::copy_n(self.ram.data() + (address - kBase), length, dst);
        return true;
    }

    static void Capture(std::span<const uint8_t> pcm, void* opaque) {
        auto& self = *static_cast<AudioCapture*>(opaque);
        assert(pcm.size() == DspController::kAiDmaBlockBytes);
        self.captured.insert(self.captured.end(), pcm.begin(), pcm.end());
    }
};

void TestDspAudioDmaCaptureAndReload() {
    ProcessorInterface pi;
    DspController dsp(pi);
    AudioCapture capture;
    for (std::size_t i = 0; i < capture.ram.size(); ++i) {
        capture.ram[i] = static_cast<uint8_t>(0x80u + i);
    }
    dsp.SetAudioDmaCallbacks({AudioCapture::Read, AudioCapture::Capture, &capture});

    constexpr uint32_t block = DspController::kAiDmaBlockBytes;
    constexpr uint32_t period = DspController::kAiDmaBlockPeriodNs;
    constexpr uint32_t base = AudioCapture::kBase;
    // Cached, misaligned MEM2 address resolves to an aligned physical address.
    ProgramAudioDma(dsp, 0x9000013Fu, 2u);
    dsp.AdvanceAudioDma(period);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 1u);
    assert(capture.reads == std::vector<uint32_t>{base + block});
    assert(capture.captured == std::vector<uint8_t>(capture.ram.begin() + block,
                                                    capture.ram.end()));

    // Changing the programmed source/length with PLAY still set affects the next reload.
    ProgramAudioDma(dsp, base, 1u);
    dsp.AdvanceAudioDma(period);
    assert((capture.reads == std::vector<uint32_t>{base + block, base + 2u * block}));
    assert(capture.captured.size() == block); // Second read was outside synthetic RAM.
    assert(ReadDsp16(dsp, DspController::kRegCsr) == DspController::kCsrAidInt);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 1u);

    dsp.AdvanceAudioDma(period);
    assert((capture.reads == std::vector<uint32_t>{base + block, base + 2u * block, base}));
    assert(capture.captured.size() == 2u * block);
    assert(std::equal(capture.ram.begin(), capture.ram.begin() + block,
                      capture.captured.begin() + block));
}

void TestDspAudioDmaStopAndZeroLength() {
    ProcessorInterface pi;
    DspController dsp(pi);
    constexpr uint32_t period = DspController::kAiDmaBlockPeriodNs;

    ProgramAudioDma(dsp, 0x20u, 2u, false);
    dsp.AdvanceAudioDma(3u * period);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 0u);

    ProgramAudioDma(dsp, 0x20u, 0u);
    dsp.AdvanceAudioDma(3u * period);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 0u);
    assert(ReadDsp16(dsp, DspController::kRegCsr) == 0u);

    ProgramAudioDma(dsp, 0x20u, 2u);
    dsp.AdvanceAudioDma(period - 1u);
    assert(dsp.Write16(DspController::kRegAiDmaCsr, 2u));
    dsp.AdvanceAudioDma(period);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 0u);
    assert(dsp.Write16(DspController::kRegAiDmaCsr, DspController::kAiDmaPlay | 2u));
    dsp.AdvanceAudioDma(period - 1u);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 2u);
    dsp.AdvanceAudioDma(1u);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 1u);
    assert(ReadDsp16(dsp, DspController::kRegCsr) == 0u);
}

void TestDspAudioDmaReentrantInterrupt() {
    ProcessorInterface pi;
    DspController dsp(pi);
    constexpr uint32_t period = DspController::kAiDmaBlockPeriodNs;
    struct Context {
        DspController& dsp;
        unsigned interrupts = 0;
    } ctx{dsp};

    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntDsp));
    pi.SetPendingInterruptCallback([](bool pending, void* opaque) {
        if (!pending) {
            return;
        }
        auto& state = *static_cast<Context*>(opaque);
        auto& dsp = state.dsp;
        assert((ReadDsp16(dsp, DspController::kRegCsr) & DspController::kCsrAidInt) != 0u);
        if (++state.interrupts == 1u) {
            assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 1u);
            ProgramAudioDma(dsp, 0x200u, 2u);
            assert(dsp.Write16(DspController::kRegCsr,
                               DspController::kCsrAidIntMask | DspController::kCsrAidInt));
            dsp.AdvanceAudioDma(period); // Nested clock service must not consume this buffer.
        } else {
            assert(state.interrupts == 2u);
            assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 2u);
            dsp.Reset();
        }
    }, &ctx);
    assert(dsp.Write16(DspController::kRegCsr, DspController::kCsrAidIntMask));
    ProgramAudioDma(dsp, 0x20u, 1u);

    dsp.AdvanceAudioDma(period);
    assert(ctx.interrupts == 1u);
    assert(!pi.HasPendingInterrupt());
    dsp.AdvanceAudioDma(2u * period);
    assert(ctx.interrupts == 2u);
    assert(!pi.HasPendingInterrupt());
    assert(ReadDsp16(dsp, DspController::kRegAiDmaCsr) == 0u);
    assert(ReadDsp16(dsp, DspController::kRegAiDmaBytesLeft) == 0u);
}

} // namespace

int main() {
    TestDspBootSequenceAndAramDma();
    TestAxBootTask();
    TestAxFrameMailboxHandshake();
    TestAxMailboxHaltAndReset();
    TestAxImmediateInterruptDispatch();
    TestMiProtectionAndInterrupts();
    TestAudioInterface();
    TestDspAudioDmaCadenceAndInterrupts();
    TestDspAudioDmaCaptureAndReload();
    TestDspAudioDmaStopAndZeroLength();
    TestDspAudioDmaReentrantInterrupt();
    return 0;
}
