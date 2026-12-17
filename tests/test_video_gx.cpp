#include "hw/gx_interface.h"
#include "hw/processor_interface.h"
#include "hw/video_interface.h"
#include "renderer/gx_array_upload.hpp"
#include "renderer/gx_vertex_input.hpp"
#include "renderer/gx_registers.h"
#include "renderer/gx_light_layout.hpp"
#include "renderer/gx_matrix_layout.hpp"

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

void TestGxPartialPacketWaits() {
    ProcessorInterface pi;
    GxInterface gx(pi);
    // The first byte of the next command can arrive in the same burst.
    const uint8_t prefix[] = {0x61, 0x47, 0, 0, 1, 0x10, 0, 1};
    gx.WriteFifoBurst(prefix, sizeof(prefix));
    assert(gx.PeToken() == 1 && gx.XfWriteCount() == 0);
    gx.WriteFifo16(0);
    gx.WriteFifo32(42);
    assert(gx.XfWriteCount() == 0);
    gx.WriteFifo32(43);
    assert(gx.XfWriteCount() == 2);

    gx.WriteFifo8(0x10);
    gx.WriteFifo32(999u << 16);
    gx.Reset();
    gx.WriteFifo8(0x61);
    gx.WriteFifo32(0x47000002);
    assert(gx.PeToken() == 2 && gx.XfWriteCount() == 0);

    const uint8_t truncated[] = {0x10, 0, 24, 0, 0};
    std::span<const uint8_t> list{truncated};
    gx.SetDisplayListReader([](uint32_t, uint32_t, void* user) {
        return *static_cast<std::span<const uint8_t>*>(user);
    }, &list);
    gx.WriteFifo8(0x40);
    gx.WriteFifo32(0x2000);
    gx.WriteFifo32(sizeof(truncated));
    gx.WriteFifo8(0x61);
    gx.WriteFifo32(0x47000003);
    assert(gx.InvalidPacketCount() == 1 && gx.PeToken() == 3);

    // A callback may append the beginning of a command while parsing.
    gx.SetPacketCallback([](std::span<const uint8_t> packet, void* user) {
        if (packet[0] == 0x48) static_cast<GxInterface*>(user)->WriteFifo8(0x61);
    }, &gx);
    gx.WriteFifo8(0x48);
    gx.WriteFifo32(0x47000004);
    assert(gx.PeToken() == 4);
}

void TestGxImmediateMatrix() {
    ProcessorInterface pi;
    GxInterface gx(pi);
    // A nested write must wait for the current callback and leave an
    // incomplete command pending until the next scalar store arrives.
    const uint8_t matrix[] = {0x10, 0, 1, 4, 0, 0x3F, 0x80, 0, 0, 0x61, 0x47, 0, 0};
    gx.SetPacketCallback([](std::span<const uint8_t> packet, void* ptr) {
        if (packet[0] != 0x10) return;
        auto& stream = *static_cast<GxInterface*>(ptr);
        stream.WriteFifoBurst(packet.data() + 9, 4);
        assert(stream.BpWriteCount() == 0 && packet[0] == 0x10);
    }, &gx);
    gx.WriteFifoBurst(matrix, sizeof(matrix));
    assert(gx.XfWriteCount() == 2 && gx.BpWriteCount() == 0);
    gx.WriteFifo8(0x15);
    assert(gx.PeToken() == 0x15 && gx.BpWriteCount() == 1);
    assert(gx.FifoBytesWritten() == sizeof(matrix) + 5);

    // A matching XF header in another command's body is payload.
    gx.SetPacketCallback(nullptr, nullptr);
    gx.WriteFifo8(0x10);
    gx.WriteFifo32(3u << 16);
    gx.WriteFifoBurst(matrix, sizeof(matrix));
    assert(gx.XfWriteCount() == 2);
    gx.WriteFifo16(0);
    gx.WriteFifo8(0);
    assert(gx.XfWriteCount() == 6 && gx.InvalidPacketCount() == 0);
}

void TestGxBurstSizes() {
    // Reuse a large scratch allocation for tiny commands. A retained tail
    // from the XF payload would spuriously finish a partial PE token.
    ProcessorInterface pi;
    GxInterface gx(pi);
    std::vector<uint8_t> stream{0x10, 0x03, 0xFF, 0, 0};
    stream.resize(5 + 4096, 0x61);
    stream.insert(stream.end(), {0x61, 0x47, 0x00, 0x12, 0x34, 0x48, 0x61, 0x47, 0x00});
    std::vector<uint8_t> received;
    gx.SetPacketCallback([](std::span<const uint8_t> packet, void* user) {
        auto& out = *static_cast<std::vector<uint8_t>*>(user);
        out.insert(out.end(), packet.begin(), packet.end());
    }, &received);
    for (size_t chunk : {1u, 2u, 4u, 8u, 15u, 32u, 67u, 4100u, 8192u}) {
        gx.Reset();
        received.clear();
        for (size_t i = 0; i < stream.size(); i += chunk)
            gx.WriteFifoBurst(stream.data() + i, std::min(chunk, stream.size() - i));
        assert(gx.XfWriteCount() == 1024 && gx.BpWriteCount() == 1);
        assert(gx.PeToken() == 0x1234 && received.size() == stream.size() - 3);
        gx.WriteFifo16(0xABCD);
        assert(gx.PeToken() == 0xABCD && gx.InvalidPacketCount() == 0);
        assert(gx.FifoBytesWritten() == stream.size() + 2 && received.size() == stream.size() + 2);
        assert(std::equal(stream.begin(), stream.end(), received.begin()));
    }
}

void TestGxMixedStoreBoundaries() {
    // Compare the single-packet fast path against a single burst, including
    // exactly sized draw/XF headers and a display list re-entering the FIFO.
    const std::vector<uint8_t> stream{
        0, 0x08, 0x50, 0, 0, 4, 0, // position indices, one byte each
        0x90, 0, 0, 0x90, 0, 3, 0x61, 0x08, 0x10,
        0x10, 0, 1, 0, 2, 0x61, 0, 0, 0, 0x48, 0, 0, 0,
        0x20, 0, 0, 0, 0, 0x28, 0, 0, 0, 0,
        0x30, 0, 0, 0, 0, 0x38, 0, 0, 0, 0,
        0x61, 0x47, 0, 0, 1, 0x40, 0, 0, 1, 0, 0, 0, 0, 6};
    struct Capture {
        GxInterface& gx;
        std::vector<std::vector<uint8_t>> packets;
    };
    const auto replay = [&](unsigned pattern) {
        ProcessorInterface pi;
        GxInterface gx(pi);
        Capture capture{gx, {}};
        gx.SetDisplayListReader([](uint32_t address, uint32_t size, void*) {
            assert(address == 0x100 && size == 6);
            static const uint8_t list[]{0x48, 0x61, 0x47, 0, 0, 2};
            return std::span<const uint8_t>(list);
        }, nullptr);
        gx.SetPacketCallback([](std::span<const uint8_t> packet, void* user) {
            auto& c = *static_cast<Capture*>(user);
            c.packets.emplace_back(packet.begin(), packet.end());
            if (packet[0] == 0x48) {
                c.gx.WriteFifo8(0x61);
                c.gx.WriteFifo32(0x47000003);
            }
        }, &capture);
        if (!pattern) gx.WriteFifoBurst(stream.data(), stream.size());
        else for (size_t i = 0; i < stream.size();) {
            const unsigned width = 1u << (pattern % 3);
            pattern = pattern * 1664525u + 1013904223u;
            if (width > stream.size() - i || width == 1) gx.WriteFifo8(stream[i++]);
            else if (width == 2) {
                gx.WriteFifo16((stream[i] << 8) | stream[i + 1]);
                i += 2;
            } else {
                gx.WriteFifo32((uint32_t{stream[i]} << 24) | (stream[i + 1] << 16) |
                               (stream[i + 2] << 8) | stream[i + 3]);
                i += 4;
            }
        }
        assert(gx.InvalidPacketCount() == 0 && gx.PeToken() == 3);
        assert(gx.DrawCount() == 2 && gx.XfWriteCount() == 2 && gx.BpWriteCount() == 3);
        return capture.packets;
    };
    const auto expected = replay(0);
    for (unsigned seed = 1; seed <= 256; ++seed) assert(replay(seed) == expected);
}

void TestGxPaddingAndPeEvents() {
    for (bool skip : {false, true}) {
        ProcessorInterface pi;
        GxInterface gx(pi);
        struct Receiver {
            GxInterface& gx;
            unsigned nops = 0, packets = 0;
        } receiver{gx};
        gx.SetPacketCallback([](std::span<const uint8_t> bytes, void* user) {
            auto& r = *static_cast<Receiver*>(user);
            if (bytes[0] < 8) {
                ++r.nops;
                return;
            }
            ++r.packets;
            if (bytes[0] == 0x08) {
                // A scalar CP write generated a PE token during its callback.
                // Drain the queue once, without invalidating the CP bytes.
                r.gx.WriteFifo8(0x61);
                r.gx.WriteFifo32(0x47000022u);
                assert(r.gx.PeToken() == 0 && bytes[5] == 3);
            }
        }, &receiver, nullptr, skip);
        gx.WriteFifo8(0);
        gx.WriteFifo8(0x08);
        gx.WriteFifo8(0x50);
        gx.WriteFifo32(3);
        assert(gx.CpReg(0x50) == 3 && gx.PeToken() == 0x22);
        // Padding only applies between packets. Payload bytes may look
        // identical, including data split across two calls to the FIFO.
        const uint8_t stream[] = {1,2,3,4,5,6,7,0,0,0,0,0,0,0,0,0, 0x10,0,0,0,0,0,0};
        gx.WriteFifoBurst(stream, sizeof(stream));
        gx.WriteFifo16(0);
        assert(gx.XfWriteCount() == 1);
        gx.WriteFifo8(0x61);
        gx.WriteFifo32(0x48000003);
        assert(gx.PeToken() == 3 && gx.InvalidPacketCount() == 0);
        assert(receiver.nops == (skip ? 0u : 17u) && receiver.packets == 4);
    }
}

void TestGxComponentUpload() {
    std::array<uint8_t, 272> source{}, result{};
    for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i * 73 + 7);
    for (unsigned width : {2, 4}) {
        for (unsigned offset = 0; offset < 8; ++offset) {
            for (size_t size = 0; size <= 257; ++size) {
                result.fill(0xA5);
                sportscompiled::renderer::SwapComponents(result.data() + 1, source.data() + offset, size, width);
                for (size_t i = 0; i < size; ++i) {
                    const size_t index = i < size - size % width ? i ^ (width - 1) : i;
                    assert(result[1 + i] == source[offset + index]);
                }
                assert(result[0] == 0xA5 && result[size + 1] == 0xA5);
            }
        }
    }
}

void TestVertexBytes() {
    using namespace sportscompiled::renderer;
    static_assert(!UseVertexBytes(0, false) && !UseVertexBytes(17, false));
    std::array<uint8_t, 800> source{}, output{};
    for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i * 41 + 27);
    for (size_t stride = 1; stride <= 16; ++stride) {
        assert(UseVertexBytes(stride, false) && !UseVertexBytes(stride, true));
        const size_t padded = VertexByteStride(stride);
        assert(padded % 4 == 0 && padded >= stride && padded - stride < 4);
        for (size_t offset = 0; offset < 8; ++offset) {
            for (size_t count = 0; count <= 37; ++count) {
                output.fill(0xCC);
                // Adjacent ranges merge into a single draw. No gap is
                // permitted between the last and first padded record.
                const size_t split = count / 2;
                CopyVertexBytes(output.data() + 4, source.data() + offset, split, stride);
                CopyVertexBytes(output.data() + 4 + split * padded,
                                source.data() + offset + split * stride, count - split, stride);
                assert(output[3] == 0xCC && output[4 + count * padded] == 0xCC);
                for (size_t i = 0; i < count * padded; ++i) {
                    const auto byte = i % padded;
                    const auto at = offset + (i / padded) * stride + byte;
                    assert(output[4 + i] == (byte < stride ? source[at] : 0));
                }
            }
        }
    }
}

void TestGxRendererRegisters() {
    sportscompiled::renderer::GxRegisters state;
    assert(state.WriteBp(0x41000000) == 0);
    assert(!state.WriteBp(0x41000000));
    assert(state.WriteBp(0x41123456) == 0x123456);
    assert(!state.WriteBp(0xFE0000FF));
    assert(!state.WriteBp(0x41000056)); // unchanged but consumes mask
    assert(state.WriteBp(0x41AABBCC) == 0xAABBCC);
    assert(!state.WriteBp(0xFE00FF00));
    state.BeginBatch();
    assert(state.WriteBp(0x41001200) == 0xAA12CC);
    assert(state.Bp(0x41) == 0xAA12CC);
    assert(!state.WriteBp(0x41AA12CC));
    for (unsigned id : {0x00, 0x45, 0x47, 0x48, 0x52, 0x65, 0x66, 0x94, 0x98, 0xB7, 0xBB}) {
        for (int i = 0; i < 2; ++i) assert(state.WriteBp(id << 24) == 0);
    }
    for (unsigned id : {0x50, 0x60, 0x70, 0x87, 0x97, 0xBF}) {
        assert(state.WriteCp(id, 0));
        assert(!state.WriteCp(id, 0));
        assert(state.WriteCp(id, 2));
        state.BeginBatch();
        assert(state.WriteCp(id, 2));
    }
    for (unsigned id : {0x30, 0x40, 0xA0, 0xAF}) {
        assert(state.WriteCp(id, 0));
        assert(state.WriteCp(id, 0));
    }
    assert(state.WriteBp(0x41AA12CC) == 0xAA12CC);

    const uint8_t zero[]{0, 0, 0, 0};
    const uint8_t index[]{0, 0, 0, 3};
    const uint8_t pair[]{0, 0, 0, 0, 0, 0, 0, 3};
    assert(state.WriteXf(0x1018, pair));
    assert(!state.WriteXf(0x1018, pair));
    assert(!state.WriteXf(0x1019, index));
    assert(state.WriteXf(0x1019, zero));
    assert(state.WriteXf(0x1018, pair));
    assert(state.WriteCp(0x30, 0));
    assert(!state.WriteXf(0x1019, index));
    assert(state.WriteXf(0x1018, zero));
    assert(state.WriteCp(0x40, 0));
    assert(state.WriteXf(0x1018, pair));
    for (unsigned address : {0x1009, 0x103F}) {
        assert(state.WriteXf(address, zero));
        assert(!state.WriteXf(address, zero));
        assert(state.WriteBp(0x00000001) == 1);
        assert(state.WriteXf(address, zero));
    }
    for (unsigned address : {0x100A, 0x1011, 0x1040, 0x1057}) {
        assert(state.WriteXf(address, zero));
        assert(!state.WriteXf(address, zero));
        assert(state.WriteXf(address, index));
        state.BeginBatch();
        assert(state.WriteXf(address, index));
    }
    for (unsigned address : {0, 0x400, 0x500, 0x600, 0x101A, 0x1020, 0x1057, 0x1058, 0xFFFF}) {
        for (int i = 0; i < 2; ++i) assert(state.WriteXf(address, pair));
    }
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

    // Reusing a layout must still see array changes. VCD updates invalidate
    // all eight layouts, while a VAT update changes just one of them.
    cp(0xB0, 20);
    assert(gx.IndexedArraySpans(draw)[0] == 112);
    const uint8_t alternate[]{0xB9, 0, 1, 0, 0, 3, 0xff};
    assert(gx.IndexedArraySpans(alternate)[0] == 62); // XY u8
    cp(0x71, 9);
    assert(gx.IndexedArraySpans(alternate)[0] == 72);
    assert(gx.IndexedArraySpans(draw)[0] == 112);
    cp(0x70, 0);
    assert(gx.IndexedArraySpans(draw)[0] == 102);
    cp(0x50, (2 << 9) | (2 << 13));
    const uint8_t skip[]{0xB8, 0, 1, 0xff, 0xff};
    const auto sentinel = gx.IndexedArraySpans(skip);
    assert(sentinel[0] == 0 && sentinel[2] == 255 * 4 + 2);
    assert(gx.IndexedArraySpans(alternate)[0] == 0);
    cp(0x50, 3 << 9);
    const uint8_t skip16[]{0xB8, 0, 2, 0xff, 0xff, 0, 0};
    assert(gx.IndexedArraySpans(skip16)[0] == 2);

    cp(0x50, 3 << 11); // NBT3, three u16 normal indices
    cp(0x70, (1u << 31) | (1u << 9) | (4u << 10));
    cp(0xB1, 36);
    const uint8_t nbt[]{0xB8, 0, 1, 0, 5, 1, 0, 0, 7};
    assert(gx.IndexedArraySpans(nbt)[1] == 257 * 36);
    const uint8_t empty[]{0xB8, 0, 0};
    assert(gx.IndexedArraySpans(empty)[1] == 0);

    cp(0x50, 0);
    cp(0x60, (2 << 2) | (2 << 14)); // TEX1 and TEX7 use VAT B and C
    const uint8_t tex[]{0xB8, 0, 1, 0, 0};
    assert(gx.IndexedArraySpans(tex)[5] == 1 && gx.IndexedArraySpans(tex)[11] == 1);
    cp(0x80, 9);
    cp(0x90, 9 << 23);
    assert(gx.IndexedArraySpans(tex)[5] == 8 && gx.IndexedArraySpans(tex)[11] == 8);
    gx.Reset();
    assert(gx.IndexedArraySpans(tex)[5] == 0);
}

void TestGxGeometryBatches() {
    ProcessorInterface pi;
    GxInterface gx(pi);
    struct Capture {
        std::vector<uint8_t> list;
        GxInterface::ArraySpans spans{};
        bool accept = true;
        unsigned batches = 0;
        unsigned singles = 0;
    } capture;
    gx.SetDisplayListReader([](uint32_t, uint32_t, void* ptr) {
        return std::span<const uint8_t>(static_cast<Capture*>(ptr)->list);
    }, &capture);
    gx.SetPacketCallback([](std::span<const uint8_t>, void* ptr) {
        ++static_cast<Capture*>(ptr)->singles;
    }, &capture, [](std::span<const uint8_t> bytes, const GxInterface::ArraySpans& spans, void* ptr) {
        auto& c = *static_cast<Capture*>(ptr);
        assert(bytes.data() == c.list.data() && bytes.size() == c.list.size());
        ++c.batches;
        c.spans = spans;
        return c.accept;
    });
    const auto cp = [&](uint8_t reg, uint32_t value) {
        gx.WriteFifo8(0x08);
        gx.WriteFifo8(reg);
        gx.WriteFifo32(value);
    };
    const auto call = [&] {
        gx.WriteFifo8(0x40);
        gx.WriteFifo32(0x1020u);
        gx.WriteFifo32(static_cast<uint32_t>(capture.list.size()));
    };
    cp(0x50, 2 << 9); // indexed positions
    cp(0xB0, 8);
    cp(0xBC, 16);
    capture.list = {0xB8, 0, 2, 3, 5, 0x20, 0, 2, 0x20, 0x00, 0xB8, 0, 1, 7, 0, 0};
    call();
    call();
    assert(capture.batches == 2 && gx.DrawCount() == 4);
    assert(capture.spans[0] == 58 && capture.spans[12] == 44);
    capture.list[13] = 4;
    call();
    assert(capture.spans[0] == 42);
    cp(0xB0, 12);
    cp(0xBC, 32);
    call();
    assert(capture.spans[0] == 62 && capture.spans[12] == 76);
    cp(0x70, 9); // XYZ f32
    cp(0xA0, 0x2000);
    call();
    assert(capture.spans[0] == 72 && gx.CpReg(0xA0) == 0x2000);
    cp(0x50, 2 << 13); // the same bytes now index a color
    cp(0xB2, 4);
    call();
    assert(capture.spans[0] == 0 && capture.spans[2] == 22);
    // Falling back must replay every packet exactly once, including NOPs.
    capture.accept = false;
    capture.singles = 0;
    call();
    assert(capture.singles == 5 && gx.DrawCount() == 14 && capture.batches == 7);
    capture.accept = true;
    capture.list = {0xB8, 0, 1, 7, 0x61, 0x45, 0, 0, 2};
    call();
    assert(gx.BpWriteCount() == 1 && capture.batches == 7 && gx.DrawCount() == 15);
    capture.list = {0xB8, 0, 1, 7, 0xB9, 0, 1, 4};
    call();
    assert(capture.batches == 7 && gx.DrawCount() == 17);
    capture.list = {0xB8, 0, 2, 7}; // incomplete vertex payload
    call();
    assert(capture.batches == 7 && gx.DrawCount() == 17 && gx.InvalidPacketCount() == 1);
    gx.Reset();
    capture.list = {0xB8, 0, 1};
    call();
    assert(gx.DrawCount() == 1 && capture.spans[2] == 0);
}

void TestGxLightLayout() {
    using sportscompiled::renderer::LightLayout;
    // Exhaust every RGB/alpha pair, including disabled, overlapping and
    // sparse channels. A texture generator can select another light.
    for (unsigned rgb = 0; rgb < 256; ++rgb) {
        for (unsigned alpha = 0; alpha < 256; ++alpha) {
            LightLayout layout;
            layout.Include(rgb);
            layout.Include(alpha);
            const auto check = [&](unsigned mask) {
                unsigned packed = 0, seen = 0;
                layout.ForEach([&](unsigned slot) {
                    assert(slot < LightLayout::slots && (1u << slot) > seen);
                    assert(layout.Index(slot) == packed++);
                    seen |= 1u << slot;
                });
                assert(seen == mask && packed == layout.Count());
            };
            check(rgb | alpha);
            layout.Include(1u << 6);
            check(rgb | alpha | (1u << 6));
        }
    }
}

void TestGxMatrixLayout() {
    using sportscompiled::renderer::MatrixLayout;
    MatrixLayout layout;
    assert(layout.SinglePosition());
    assert(layout.NormalCount() == 1 && layout.PositionTextureCount() == 1);
    // Matrix 0 can also be a fixed texture transform. A change to the
    // current position slot must not change how that texture is mapped.
    for (unsigned index : {19u, 3u, 0u, 14u, 10u, 10u}) layout.UseTexture(index);
    assert(layout.PositionTextureCount() == 6);
    std::vector<unsigned> indices;
    layout.ForEachTexture([&](unsigned slot) {
        indices.push_back(slot);
        assert(layout.TextureIndex(slot) == indices.size());
    });
    assert((indices == std::vector<unsigned>{0, 3, 10, 14, 19}));
    layout.UseVertexIndices();
    assert(!layout.SinglePosition());
    assert(layout.NormalCount() == 10 && layout.PositionTextureCount() == 20);
    indices.clear();
    layout.ForEachTexture([&](unsigned slot) {
        assert(layout.TextureIndex(slot) == indices.size());
        indices.push_back(slot);
    });
    assert(indices.size() == 20);
}

} // namespace

int main() {
    TestVideoInterfaceRegistersAndRetraceIrq();
    TestGxCpPeAndFifoStream();
    TestGxPacketBoundariesAndDisplayLists();
    TestGxDetachedFifoRecordsInGatherLines();
    TestGxPartialPacketWaits();
    TestGxImmediateMatrix();
    TestGxBurstSizes();
    TestGxMixedStoreBoundaries();
    TestGxPaddingAndPeEvents();
    TestGxComponentUpload();
    TestVertexBytes();
    TestGxRendererRegisters();
    TestGxLightLayout();
    TestGxMatrixLayout();
    TestGxIndexedArraySpans();
    TestGxGeometryBatches();
    return 0;
}
