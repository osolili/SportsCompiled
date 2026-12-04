#include "hw/gx_interface.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace sportscompiled::hw {

namespace {

constexpr size_t kInvalidPacket = SIZE_MAX;
constexpr unsigned kMaxDisplayListDepth = 8;
constexpr size_t kDisplayListBudget = 16u * 1024u * 1024u;

uint32_t Bits(uint32_t value, unsigned shift, uint32_t mask) noexcept {
    return (value >> shift) & mask;
}

uint32_t ReadBe32(const uint8_t* src) noexcept {
    return (static_cast<uint32_t>(src[0]) << 24) |
           (static_cast<uint32_t>(src[1]) << 16) |
           (static_cast<uint32_t>(src[2]) << 8) |
           static_cast<uint32_t>(src[3]);
}

} // namespace

void GxInterface::SetMirrorWriteCallback(MirrorWriteCallback callback, void* user_data) noexcept {
    mirror_callback_ = callback;
    mirror_user_data_ = user_data;
    for (size_t i = 0; i < kCpRegCount; ++i) {
        SyncMirror(kCpBase + static_cast<uint32_t>(i * 2u), cp_regs_[i]);
    }
    for (size_t i = 0; i < kPeRegCount; ++i) {
        SyncMirror(kPeBase + static_cast<uint32_t>(i * 2u), pe_regs_[i]);
    }
}

void GxInterface::Reset() noexcept {
    cp_regs_.fill(0u);
    cp_regs_[kCpStatus / 2u] = kCpSrReadIdle | kCpSrCmdIdle;
    pe_regs_.fill(0u);
    bp_regs_.fill(0u);
    cp_pipeline_regs_.fill(0u);
    fifo_buffer_.clear();
    deferred_fifo_.clear();
    ResetWriteGatherPipe();
    fifo_bytes_written_ = 0;
    bp_write_count_ = 0;
    cp_write_count_ = 0;
    xf_write_count_ = 0;
    draw_count_ = 0;
    invalid_packet_count_ = 0;

    for (size_t i = 0; i < kCpRegCount; ++i) {
        SyncMirror(kCpBase + static_cast<uint32_t>(i * 2u), cp_regs_[i]);
    }
    for (size_t i = 0; i < kPeRegCount; ++i) {
        SyncMirror(kPeBase + static_cast<uint32_t>(i * 2u), pe_regs_[i]);
    }
    SyncPeInterrupts();
}

void GxInterface::SetPacketCallback(PacketCallback callback, void* user_data) noexcept {
    packet_callback_ = callback;
    packet_user_data_ = user_data;
}

void GxInterface::SetDisplayListReader(DisplayListReader reader, void* user_data) noexcept {
    display_list_reader_ = reader;
    display_list_user_data_ = user_data;
}

void GxInterface::SetFifoMemoryWriter(FifoMemoryWriter writer, void* user_data) noexcept {
    fifo_memory_writer_ = writer;
    fifo_memory_user_data_ = user_data;
}

bool GxInterface::DecodeCpOffset(uint32_t address, uint32_t& out_offset) noexcept {
    if (address < kCpBase || address >= kCpEnd || (address & 1u) != 0u) {
        return false;
    }
    const uint32_t offset = address - kCpBase;
    if (offset / 2u >= kCpRegCount) {
        return false;
    }
    out_offset = offset;
    return true;
}

bool GxInterface::DecodePeOffset(uint32_t address, uint32_t& out_offset) noexcept {
    if (address < kPeBase || address >= kPeEnd || (address & 1u) != 0u) {
        return false;
    }
    const uint32_t offset = address - kPeBase;
    if (offset / 2u >= kPeRegCount) {
        return false;
    }
    out_offset = offset;
    return true;
}

bool GxInterface::Read16(uint32_t address, uint16_t& out_value) const noexcept {
    uint32_t offset = 0;
    if (DecodeCpOffset(address, offset)) {
        out_value = cp_regs_[offset / 2u];
        return true;
    }
    if (DecodePeOffset(address, offset)) {
        out_value = pe_regs_[offset / 2u];
        return true;
    }
    return false;
}

bool GxInterface::Write16(uint32_t address, uint16_t value) noexcept {
    uint32_t offset = 0;
    if (DecodeCpOffset(address, offset)) {
        if (offset == kCpClear) {
            cp_regs_[kCpClear / 2u] = value;
            uint16_t status = cp_regs_[kCpStatus / 2u];
            if ((value & 1u) != 0u) {
                status = static_cast<uint16_t>(status & ~kCpSrOverflow);
            }
            if ((value & 2u) != 0u) {
                status = static_cast<uint16_t>(status & ~kCpSrUnderflow);
            }
            cp_regs_[kCpStatus / 2u] = status;
            SyncMirror(kCpBase + kCpStatus, status);
            SyncMirror(kCpBase + kCpClear, value);
            return true;
        }
        cp_regs_[offset / 2u] = value;
        SyncMirror(address, value);
        // Keep read pointer aligned with write pointer when CPU FIFO resets/syncs.
        if (offset == kCpFifoWrPtrLo) {
            cp_regs_[kCpFifoRdPtrLo / 2u] = value;
            cp_regs_[kCpFifoRwDistLo / 2u] = 0u;
            SyncMirror(kCpBase + kCpFifoRdPtrLo, value);
            SyncMirror(kCpBase + kCpFifoRwDistLo, 0u);
        } else if (offset == kCpFifoWrPtrHi) {
            cp_regs_[kCpFifoRdPtrHi / 2u] = value;
            cp_regs_[kCpFifoRwDistHi / 2u] = 0u;
            SyncMirror(kCpBase + kCpFifoRdPtrHi, value);
            SyncMirror(kCpBase + kCpFifoRwDistHi, 0u);
        }
        return true;
    }
    if (DecodePeOffset(address, offset)) {
        if (offset == kPeStatus) {
            const uint16_t remaining =
                static_cast<uint16_t>((pe_regs_[kPeStatus / 2u] & kPeSrW1cBits) & ~(value & kPeSrW1cBits));
            const uint16_t masks = static_cast<uint16_t>(value & (kPeSrTokenMask | kPeSrFinishMask));
            pe_regs_[kPeStatus / 2u] = static_cast<uint16_t>(remaining | masks);
            SyncMirror(address, pe_regs_[kPeStatus / 2u]);
            SyncPeInterrupts();
            return true;
        }
        pe_regs_[offset / 2u] = value;
        SyncMirror(address, value);
        return true;
    }
    return false;
}

void GxInterface::WriteFifo8(uint8_t value) {
    WriteFifoBurst(&value, 1);
}

void GxInterface::WriteFifo16(uint16_t value) {
    const uint8_t bytes[2] = {
        static_cast<uint8_t>((value >> 8) & 0xFFu),
        static_cast<uint8_t>(value & 0xFFu),
    };
    WriteFifoBurst(bytes, sizeof(bytes));
}

void GxInterface::WriteFifo32(uint32_t value) {
    const uint8_t bytes[4] = {
        static_cast<uint8_t>((value >> 24) & 0xFFu),
        static_cast<uint8_t>((value >> 16) & 0xFFu),
        static_cast<uint8_t>((value >> 8) & 0xFFu),
        static_cast<uint8_t>(value & 0xFFu),
    };
    WriteFifoBurst(bytes, sizeof(bytes));
}

void GxInterface::WriteFifoFloat(float value) {
    WriteFifo32(std::bit_cast<uint32_t>(value));
}

void GxInterface::WriteFifoBurst(const uint8_t* data, size_t size_bytes) {
    if (size_bytes == 0u) {
        return;
    }
    fifo_bytes_written_ += size_bytes;
    if (fifo_memory_writer_ != nullptr && (cp_regs_[kCpControl / 2u] & kCpCtrlLink) == 0) {
        uint32_t base = 0, end = 0;
        pi_.Read32(ProcessorInterface::kRegCpFifoBase, base);
        pi_.Read32(ProcessorInterface::kRegCpFifoEnd, end);
        if (end != 0 && end >= base) {
            WriteDetachedFifo(data, size_bytes);
            return;
        }
    }
    auto& buffer = processing_fifo_ ? deferred_fifo_ : fifo_buffer_;
    buffer.insert(buffer.end(), data, data + size_bytes);
    if (!processing_fifo_) {
        ProcessFifoBuffer();
    }
}

void GxInterface::WriteDetachedFifo(const uint8_t* data, size_t size) {
    // The guest SDK reads the write pointer back to determine the display list
    // length. Only full 32-byte gather lines advance it.
    constexpr uint32_t kAddressMask = 0x1FFFFFE0u;
    constexpr uint32_t kWrap = 0x20000000u;
    while (size != 0) {
        const size_t remaining = gather_.size() - gather_size_;
        const size_t count = size < remaining ? size : remaining;
        std::memcpy(gather_.data() + gather_size_, data, count);
        gather_size_ += count;
        data += count;
        size -= count;
        if (gather_size_ != gather_.size()) {
            continue;
        }
        gather_size_ = 0;
        uint32_t base = 0, end = 0, write = 0;
        pi_.Read32(ProcessorInterface::kRegCpFifoBase, base);
        pi_.Read32(ProcessorInterface::kRegCpFifoEnd, end);
        pi_.Read32(ProcessorInterface::kRegCpFifoWrite, write);
        base &= kAddressMask;
        end &= kAddressMask;
        const uint32_t address = write & kAddressMask;
        if (address < base || address > end ||
            !fifo_memory_writer_(address, gather_, fifo_memory_user_data_)) {
            ++invalid_packet_count_;
            continue;
        }
        const uint32_t next = address == end ? base | kWrap : address + 32;
        pi_.Write32(ProcessorInterface::kRegCpFifoWrite, next | (write & kWrap));
    }
}

size_t GxInterface::VertexSize(uint8_t format, std::array<VertexAttribute, 12>* layout) const noexcept {
    const uint32_t lo = cp_pipeline_regs_[0x50];
    const uint32_t hi = cp_pipeline_regs_[0x60];
    const uint32_t a = cp_pipeline_regs_[0x70 + format];
    const uint32_t b = cp_pipeline_regs_[0x80 + format];
    const uint32_t c = cp_pipeline_regs_[0x90 + format];
    constexpr size_t component_bytes[] = {1, 1, 2, 2, 4, 4, 4, 4};
    constexpr size_t color_bytes[] = {2, 3, 4, 2, 3, 4, 0, 0};
    size_t stride = std::popcount(lo & 0x1FFu); // matrix index bytes
    const auto add = [&](size_t attr, uint32_t descriptor, size_t direct, size_t indices = 1) {
        if (descriptor == 1) {
            if (direct == 0) {
                return false;
            }
            stride += direct;
        } else if (descriptor >= 2) {
            if (layout != nullptr) {
                (*layout)[attr] = {stride, direct, descriptor - 1, indices};
            }
            stride += (descriptor - 1) * indices; // u8 or u16 index
        }
        return true;
    };
    const bool nbt = Bits(a, 9, 1) != 0;
    if (!add(0, Bits(lo, 9, 3), (2 + Bits(a, 0, 1)) * component_bytes[Bits(a, 1, 7)]) ||
        !add(1, Bits(lo, 11, 3), (nbt ? 9 : 3) * component_bytes[Bits(a, 10, 7)],
             nbt && Bits(a, 31, 1) ? 3 : 1) ||
        !add(2, Bits(lo, 13, 3), color_bytes[Bits(a, 14, 7)]) ||
        !add(3, Bits(lo, 15, 3), color_bytes[Bits(a, 18, 7)])) {
        return kInvalidPacket;
    }
    const uint32_t texture_formats[] = {a >> 21, b, b >> 9, b >> 18, b >> 27,
                                        c >> 5, c >> 14, c >> 23};
    for (unsigned i = 0; i < 8; ++i) {
        const uint32_t tex = texture_formats[i];
        add(4 + i, Bits(hi, i * 2, 3),
            (1 + Bits(tex, 0, 1)) * component_bytes[Bits(tex, 1, 7)]);
    }
    return stride;
}

std::array<uint32_t, 12> GxInterface::IndexedArraySpans(std::span<const uint8_t> draw) const noexcept {
    std::array<uint32_t, 12> spans{};
    if (draw.size() < 3 || draw[0] < 0x80 || draw[0] >= 0xC0) {
        return spans;
    }
    std::array<VertexAttribute, 12> layout{};
    const size_t stride = VertexSize(draw[0] & 7, &layout);
    const uint16_t count = (uint16_t{draw[1]} << 8) | draw[2];
    if (stride == kInvalidPacket || stride * count != draw.size() - 3) {
        return spans;
    }
    for (size_t attr = 0; attr < layout.size(); ++attr) {
        const auto [offset, element_bytes, index_bytes, index_count] = layout[attr];
        if (index_bytes == 0) {
            continue;
        }
        const uint32_t array_stride = cp_pipeline_regs_[0xB0 + attr] & 0xFF;
        for (size_t i = 0; i < count; ++i) {
            const auto* indices = draw.data() + 3 + i * stride + offset;
            for (size_t j = 0; j < index_count; ++j, indices += index_bytes) {
                const uint32_t index = index_bytes == 1 ? indices[0] :
                                       (uint32_t{indices[0]} << 8) | indices[1];
                // Position's all-ones index skips the vertex on GX. Other
                // attributes may legitimately reference their largest index.
                if (attr == 0 && index == (index_bytes == 1 ? 0xFFu : 0xFFFFu)) {
                    continue;
                }
                // NBT3 stores three indices, each into a separate vector
                // within the NBT entry. Cover all three potential accesses.
                spans[attr] = std::max(spans[attr], index * array_stride +
                                      static_cast<uint32_t>(element_bytes));
            }
        }
    }
    return spans;
}

size_t GxInterface::PacketSize(std::span<const uint8_t> data) const noexcept {
    switch (data.front() & 0xF8u) {
    case 0x00: // NOP
    case 0x48: // invalidate vertex cache
        return 1;
    case 0x08: // LOAD_CP_REG
        return 6;
    case 0x10: // LOAD_XF_REG
        return data.size() < 5 ? 0 : 5 + ((ReadBe32(data.data() + 1) >> 16) + 1) * 4;
    case 0x20:
    case 0x28:
    case 0x30:
    case 0x38: // indexed XF load
    case 0x60: // LOAD_BP_REG (0x61)
        return 5;
    case 0x40: // CALL_DL
        return 9;
    case 0x80: // QUADS
    case 0x88: // alternate QUADS opcode
    case 0x90: // TRIANGLES
    case 0x98: // TRIANGLE_STRIP
    case 0xA0: // TRIANGLE_FAN
    case 0xA8: // LINES
    case 0xB0: // LINE_STRIP
    case 0xB8: { // POINTS
        if (data.size() < 3) {
            return 0;
        }
        const size_t stride = VertexSize(data.front() & 7);
        const uint16_t count = (uint16_t{data[1]} << 8) | data[2];
        return stride == kInvalidPacket ? kInvalidPacket : 3 + stride * count;
    }
    default:
        return kInvalidPacket;
    }
}

size_t GxInterface::ProcessPackets(std::span<const uint8_t> data, unsigned depth, size_t& dl_budget,
                                   std::vector<PeEvent>& events) {
    size_t offset = 0;
    while (offset < data.size()) {
        const size_t size = PacketSize(data.subspan(offset));
        if (size == kInvalidPacket) {
            ++invalid_packet_count_;
            return data.size();
        }
        if (size == 0 || size > data.size() - offset) {
            break;
        }
        const auto packet = data.subspan(offset, size);
        const uint8_t opcode = packet.front() & 0xF8u;
        offset += size;
        if (opcode == 0x40 && display_list_reader_ != nullptr) {
            const uint32_t address = ReadBe32(packet.data() + 1);
            const uint32_t length = ReadBe32(packet.data() + 5);
            if (depth >= kMaxDisplayListDepth || length > dl_budget) {
                ++invalid_packet_count_;
                continue;
            }
            dl_budget -= length;
            const auto list = display_list_reader_(address, length, display_list_user_data_);
            if (list.size() != length ||
                ProcessPackets(list, depth + 1, dl_budget, events) != length) {
                ++invalid_packet_count_;
            }
            continue;
        }
        if (packet_callback_ != nullptr) {
            packet_callback_(packet, packet_user_data_);
        }

        if (opcode == 0x08) {
            cp_pipeline_regs_[packet[1]] = ReadBe32(packet.data() + 2);
            ++cp_write_count_;
        } else if (opcode == 0x10) {
            xf_write_count_ += (size - 5) / 4;
        } else if (opcode == 0x60) {
            const uint32_t word = ReadBe32(packet.data() + 1);
            const uint8_t reg = static_cast<uint8_t>(word >> 24);
            bp_regs_[reg] = word & 0x00FFFFFFu;
            ++bp_write_count_;
            if (reg == 0x45u) { // PE_DONE
                events.push_back({kPeSrFinish, 0});
            } else if (reg == 0x47u || reg == 0x48u) { // PE_TOKEN / PE_TOKEN_INT
                const uint16_t tok = static_cast<uint16_t>(word & 0xFFFFu);
                events.push_back({static_cast<uint16_t>(reg == 0x48u ? kPeSrToken : 0u), tok});
            }
        } else if (opcode >= 0x80) {
            ++draw_count_;
        }
    }
    return offset;
}

void GxInterface::ProcessFifoBuffer() {
    // Keep spans stable if an output callback writes another FIFO packet.
    // Dispatch IRQs only once parsing is done; an ISR can switch guest fibers.
    std::vector<PeEvent> events;
    size_t dl_budget = kDisplayListBudget;
    processing_fifo_ = true;
    do {
        const size_t consumed = ProcessPackets(fifo_buffer_, 0, dl_budget, events);
        fifo_buffer_.erase(fifo_buffer_.begin(), fifo_buffer_.begin() + consumed);
        if (deferred_fifo_.empty()) {
            break;
        }
        fifo_buffer_.insert(fifo_buffer_.end(), deferred_fifo_.begin(), deferred_fifo_.end());
        deferred_fifo_.clear();
    } while (true);
    processing_fifo_ = false;
    for (const auto& event : events) {
        RaisePeEvent(event.status_bits, event.status_bits == kPeSrFinish ? PeToken() : event.token);
    }
}

void GxInterface::RaisePeEvent(uint16_t status_bits, uint16_t token) noexcept {
    pe_regs_[kPeToken / 2u] = token;
    SyncMirror(kPeBase + kPeToken, token);
    if (status_bits != 0u) {
        pe_regs_[kPeStatus / 2u] |= status_bits;
        SyncMirror(kPeBase + kPeStatus, pe_regs_[kPeStatus / 2u]);
        SyncPeInterrupts();
    }
}

void GxInterface::SyncPeInterrupts() noexcept {
    const uint16_t sr = pe_regs_[kPeStatus / 2u];
    pi_.SetInterrupt(ProcessorInterface::kIntPeToken,
                     (sr & kPeSrToken) != 0u && (sr & kPeSrTokenMask) != 0u);
    pi_.SetInterrupt(ProcessorInterface::kIntPeFinish,
                     (sr & kPeSrFinish) != 0u && (sr & kPeSrFinishMask) != 0u);
}

void GxInterface::SyncMirror(uint32_t address, uint16_t value) const noexcept {
    if (mirror_callback_ != nullptr) {
        mirror_callback_(address, value, mirror_user_data_);
    }
}

} // namespace sportscompiled::hw
