#include "hw/exi_controller.h"
#include "hw/processor_interface.h"
#include "hw/si_controller.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>

namespace {

using sportscompiled::hw::ExiController;
using sportscompiled::hw::ProcessorInterface;
using sportscompiled::hw::SiController;

struct FakeRam {
    static constexpr uint32_t kBase = 0x00000000u;
    std::array<uint8_t, 4096> bytes{};

    static bool Read(uint32_t guest_address, uint8_t* dst, size_t length, void* user_data) {
        auto* self = static_cast<FakeRam*>(user_data);
        if (guest_address < kBase) return false;
        const size_t offset = guest_address - kBase;
        if (offset > self->bytes.size() || length > self->bytes.size() - offset) return false;
        std::memcpy(dst, self->bytes.data() + offset, length);
        return true;
    }

    static bool Write(uint32_t guest_address, const uint8_t* src, size_t length, void* user_data) {
        auto* self = static_cast<FakeRam*>(user_data);
        if (guest_address < kBase) return false;
        const size_t offset = guest_address - kBase;
        if (offset > self->bytes.size() || length > self->bytes.size() - offset) return false;
        std::memcpy(self->bytes.data() + offset, src, length);
        return true;
    }
};

void TestExiSramDmaAndImmediateOpenBus() {
    ProcessorInterface pi;
    ExiController exi(pi);
    FakeRam ram;
    exi.SetMemoryCallbacks({FakeRam::Read, FakeRam::Write, &ram});

    // Enable EXI interrupts at PI.
    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntExi));

    // Select channel 0 device 1 (internal SRAM) with TC interrupt masked on.
    assert(exi.Write32(0xCD006800u, ExiController::kCprCs1B | ExiController::kCprTcIntMask));
    // Write 4-byte SRAM read command 0x20000100.
    assert(exi.Write32(0xCD006810u, 0x20000100u));
    assert(exi.Write32(0xCD00680Cu,
                       ExiController::kCrTstart |
                           (ExiController::kTransferWrite << ExiController::kCrRwShift) |
                           (3u << ExiController::kCrTlenShift)));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntExi);

    // Clear TCINT.
    assert(exi.Write32(0xCD006800u, ExiController::kCprCs1B | ExiController::kCprTcInt));
    assert(!pi.HasPendingInterrupt());

    // DMA 64 bytes from SRAM into guest RAM 0x80000100.
    assert(exi.Write32(0xCD006804u, 0x80000100u));
    assert(exi.Write32(0xCD006808u, ExiController::kSramSize));
    assert(exi.Write32(0xCD00680Cu,
                       ExiController::kCrTstart | ExiController::kCrDma |
                           (ExiController::kTransferRead << ExiController::kCrRwShift)));

    uint32_t cr = 0;
    assert(exi.Read32(0xCD00680Cu, cr));
    assert((cr & ExiController::kCrTstart) == 0u);
    assert(std::memcmp(ram.bytes.data() + 0x100, exi.Sram().data(), ExiController::kSramSize) == 0);

    // Verify SRAM checksum over [0x0C, 0x14) matches words at 0x00 and 0x02.
    uint16_t sum = 0;
    uint16_t inv_sum = 0;
    for (size_t i = 0x0C; i < 0x14; i += 2) {
        const uint16_t w = static_cast<uint16_t>((ram.bytes[0x100 + i] << 8) | ram.bytes[0x101 + i]);
        sum = static_cast<uint16_t>(sum + w);
        inv_sum = static_cast<uint16_t>(inv_sum + static_cast<uint16_t>(~w));
    }
    const uint16_t got_sum = static_cast<uint16_t>((ram.bytes[0x100] << 8) | ram.bytes[0x101]);
    const uint16_t got_inv = static_cast<uint16_t>((ram.bytes[0x102] << 8) | ram.bytes[0x103]);
    assert(got_sum == sum);
    assert(got_inv == inv_sum);

    // Open-bus read on unattached channel 0 device 2 returns 0xFFFFFFFF.
    assert(exi.Write32(0xCD006800u, ExiController::kCprCs2B));
    assert(exi.Write32(0xCD00680Cu,
                       ExiController::kCrTstart |
                           (ExiController::kTransferRead << ExiController::kCrRwShift) |
                           (3u << ExiController::kCrTlenShift)));
    uint32_t data = 0;
    assert(exi.Read32(0xCD006810u, data));
    assert(data == 0xFFFFFFFFu);
}

void TestSiTransferAndPolling() {
    ProcessorInterface pi;
    SiController si(pi);

    assert(pi.Write32(ProcessorInterface::kRegInterruptMask, ProcessorInterface::kIntSi));

    assert(si.Write32(SiController::kRegPoll, 0x00F00500u));
    uint32_t poll = 0;
    assert(si.Read32(SiController::kRegPoll, poll));
    assert(poll == 0x00F00500u);

    // Trigger a transfer on channel 2 with TCINTMSK enabled; with no pad attached it reports NOREP + COMERR.
    assert(si.Write32(SiController::kRegComCsr,
                      SiController::kComCsrTcIntMask | (2u << SiController::kComCsrChannelShift) |
                          SiController::kComCsrTstart));
    assert(pi.PendingInterrupts() == ProcessorInterface::kIntSi);

    uint32_t csr = 0;
    uint32_t sr = 0;
    assert(si.Read32(SiController::kRegComCsr, csr));
    assert((csr & SiController::kComCsrTstart) == 0u);
    assert((csr & SiController::kComCsrComErr) != 0u);
    assert((csr & SiController::kComCsrTcInt) != 0u);

    assert(si.Read32(SiController::kRegStatus, sr));
    assert((sr & (1u << 11)) != 0u); // NOREP2

    // W1C clears TCINT and drops PI_INTSR_SI.
    assert(si.Write32(SiController::kRegComCsr, SiController::kComCsrTcInt));
    assert(!pi.HasPendingInterrupt());
}

} // namespace

int main() {
    TestExiSramDmaAndImmediateOpenBus();
    TestSiTransferAndPolling();
    return 0;
}
