#include "hw/gx_interface.h"
#include "hw/processor_interface.h"
#include "hw/video_interface.h"

#include <algorithm>
#include <array>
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

void TestGxPacketBoundariesAndDisplayLists() {
    ProcessorInterface pi;
    GxInterface gx(pi);
    std::vector<std::vector<uint8_t>> packets;
    gx.SetPacketCallback([](std::span<const uint8_t> bytes, void* user) {
        static_cast<decltype(packets)*>(user)->emplace_back(bytes.begin(), bytes.end());
    }, &packets);
    const uint8_t list[] = {
        0x08, 0x50, 0x00, 0x00, 0x22, 0x00, // direct position and color 0
        0x08, 0x71, 0x00, 0x01, 0x40, 0x09, // format 1: XYZ f32, RGBA8
    };
    std::span<const uint8_t> display_list{list};
    gx.SetDisplayListReader([](uint32_t address, uint32_t size, void* user) {
        const auto data = *static_cast<const std::span<const uint8_t>*>(user);
        return address == 0x1234 && size == data.size() ? data : std::span<const uint8_t>{};
    }, &display_list);
    gx.WriteFifo8(0x40);
    gx.WriteFifo32(0x1234);
    gx.WriteFifo32(sizeof(list));
    assert(packets.size() == 2 && gx.CpWriteCount() == 2);

    // The first four vertex bytes resemble a BP command. Stream the draw
    // one byte at a time; it must not be interpreted until all 16 arrive.
    const uint8_t draw[] = {0xB9, 0, 1, 0x61, 0x45, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (size_t i = 0; i + 1 < sizeof(draw); ++i) {
        gx.WriteFifo8(draw[i]);
    }
    assert(packets.size() == 2 && gx.DrawCount() == 0);
    const uint8_t last_and_bp[]{draw[sizeof(draw) - 1], 0x61, 0x45, 0, 0, 2};
    gx.WriteFifoBurst(last_and_bp, sizeof(last_and_bp));
    assert(gx.DrawCount() == 1 && gx.BpWriteCount() == 1 && packets.size() == 4);
    assert(packets[2] == std::vector<uint8_t>(std::begin(draw), std::end(draw)));
    assert(packets[3].size() == 5 && packets[3][0] == 0x61);

    gx.WriteFifo8(0x10);
    gx.WriteFifo32(16u << 16);
    for (int i = 0; i != 16; ++i) {
        gx.WriteFifo32(0);
    }
    assert(gx.XfWriteCount() == 0);
    gx.WriteFifo32(0);
    assert(gx.XfWriteCount() == 17 && packets.back().size() == 73);
    assert(gx.InvalidPacketCount() == 0);

    gx.WriteFifo8(0x40);
    gx.WriteFifo32(0x5678);
    gx.WriteFifo32(sizeof(list));
    assert(gx.InvalidPacketCount() == 1);
}

void TestGxDetachedFifoRecordsInGatherLines() {
    ProcessorInterface pi;
    GxInterface gx(pi);
    constexpr uint32_t base = 0x1000;
    std::array<uint8_t, 64> ram{};
    gx.SetFifoMemoryWriter([](uint32_t address, std::span<const uint8_t> bytes, void* user) {
        auto& dst = *static_cast<std::array<uint8_t, 64>*>(user);
        assert(bytes.size() == 32 && (address == base || address == base + 32));
        std::copy(bytes.begin(), bytes.end(), dst.begin() + address - base);
        return true;
    }, &ram);
    gx.SetDisplayListReader([](uint32_t address, uint32_t length, void* user) {
        const auto& src = *static_cast<const std::array<uint8_t, 64>*>(user);
        return address == base && length <= src.size() ? std::span(src).first(length)
                                                       : std::span<const uint8_t>{};
    }, &ram);
    pi.Write32(ProcessorInterface::kRegCpFifoBase, base);
    pi.Write32(ProcessorInterface::kRegCpFifoEnd, base + 60);
    pi.Write32(ProcessorInterface::kRegCpFifoWrite, base);

    uint32_t write = 0;
    gx.WriteFifo8(0x61);
    gx.WriteFifo32(0x45000002);
    pi.Read32(ProcessorInterface::kRegCpFifoWrite, write);
    assert(write == base && ram.front() == 0 && gx.BpWriteCount() == 0);
    gx.ResetWriteGatherPipe();
    gx.WriteFifo8(0x61);
    gx.WriteFifo32(0x47001234);
    const uint8_t padding[27]{};
    gx.WriteFifoBurst(padding, sizeof(padding));
    pi.Read32(ProcessorInterface::kRegCpFifoWrite, write);
    assert(write == base + 32 && ram[1] == 0x47 && gx.BpWriteCount() == 0);

    const uint8_t nops[32]{};
    gx.WriteFifoBurst(nops, sizeof(nops));
    pi.Read32(ProcessorInterface::kRegCpFifoWrite, write);
    assert(write == (base | 0x20000000u));

    gx.Write16(GxInterface::kCpBase + GxInterface::kCpControl, GxInterface::kCpCtrlLink);
    gx.WriteFifo8(0x40);
    gx.WriteFifo32(base);
    gx.WriteFifo32(32);
    assert(gx.BpWriteCount() == 1 && gx.PeToken() == 0x1234 && gx.InvalidPacketCount() == 0);
}

void TestGxIndexedArraySpans() {
    ProcessorInterface pi;
    GxInterface gx(pi);
    const auto cp = [&](uint8_t reg, uint32_t value) {
        gx.WriteFifo8(0x08);
        gx.WriteFifo8(reg);
        gx.WriteFifo32(value);
    };
    cp(0x50, 1 | (3 << 9) | (2 << 13)); // matrix index, index16 position, index8 color
    cp(0x70, 9); // XYZ F32 and RGB565
    cp(0xB0, 12);
    cp(0xB2, 4);
    const uint8_t draw[]{0xB8, 0, 2, 0, 0, 5, 1, 0, 0, 2, 7};
    const auto spans = gx.IndexedArraySpans(draw);
    assert(spans[0] == 72 && spans[1] == 0 && spans[2] == 30);
    assert(gx.IndexedArraySpans(std::span(draw).first(10))[0] == 0);
    gx.WriteFifoBurst(draw, sizeof(draw));
    assert(gx.DrawCount() == 1 && gx.InvalidPacketCount() == 0);
}

} // namespace

int main() {
    TestVideoInterfaceRegistersAndRetraceIrq();
    TestGxCpPeAndFifoStream();
    TestGxPacketBoundariesAndDisplayLists();
    TestGxDetachedFifoRecordsInGatherLines();
    TestGxIndexedArraySpans();
    return 0;
}
