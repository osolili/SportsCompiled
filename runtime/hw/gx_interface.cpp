#include "hw/gx_interface.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace sportscompiled::hw {

namespace {

constexpr size_t kInvalidPacket = SIZE_MAX;
// One entry per opcode group. Zero is invalid. Draw headers (3)
// and direct XF headers (5) are followed by variable-length data.
constexpr uint8_t HeaderSize(uint8_t opcode) {
    constexpr uint8_t lengths[32] = {
        1, 6, 5, 0, 5, 5, 5, 5, // NOP, CP, XF, reserved, four indexed XF loads
        9, 1, 0, 0, 5, 0, 0, 0, // display list, invalidate, BP at 0x60
        3, 3, 3, 3, 3, 3, 3, 3, // primitives
        0, 0, 0, 0, 0, 0, 0, 0,
    };
    return lengths[opcode >> 3];
}

constexpr bool IsPeEvent(uint8_t id) {
    return id == 0x45 || id == 0x47 || id == 0x48; // PE_DONE, PE_TOKEN, PE_TOKEN_INT
}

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

template<unsigned Bytes>
int LargestIndex(const uint8_t* data, size_t stride, unsigned count, unsigned indices,
                 bool position) noexcept {
    const auto read = [](const uint8_t* p) {
        if constexpr (Bytes == 1) return static_cast<int>(p[0]);
        return (p[0] << 8) | p[1];
    };
    const int skip = position ? (Bytes == 1 ? 255 : 65535) : -1;
    int largest = -1;
    if (indices == 1) {
        for (unsigned i = 0; i < count; ++i) {
            const int index = read(data + i * stride);
            if (index != skip) largest = std::max(largest, index);
        }
    } else {
        for (unsigned i = 0; i < count; ++i) {
            const auto* p = data + i * stride;
            largest = std::max({largest, read(p), read(p + Bytes), read(p + 2 * Bytes)});
        }
    }
    return largest;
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
    for (auto& layout : layouts_) layout.ready = false;
    geometry_.clear();
    geometry_bytes_ = 0;
    fifo_used_ = 0;
    deferred_fifo_.clear();
    needed_fifo_bytes_ = 0;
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

void GxInterface::SetPacketCallback(PacketCallback callback, void* user_data,
                                    GeometryCallback geometry, bool skip_padding) noexcept {
    skip_padding_ = !callback || skip_padding;
    packet_callback_ = callback;
    packet_user_data_ = user_data;
    geometry_callback_ = geometry;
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
    WriteFifo(std::span<const uint8_t, 1>(&value, 1));
}

void GxInterface::WriteFifo16(uint16_t value) {
    const uint8_t bytes[2] = {
        static_cast<uint8_t>((value >> 8) & 0xFFu),
        static_cast<uint8_t>(value & 0xFFu),
    };
    WriteFifo(std::span{bytes});
}

void GxInterface::WriteFifo32(uint32_t value) {
    const uint8_t bytes[4] = {
        static_cast<uint8_t>((value >> 24) & 0xFFu),
        static_cast<uint8_t>((value >> 16) & 0xFFu),
        static_cast<uint8_t>((value >> 8) & 0xFFu),
        static_cast<uint8_t>(value & 0xFFu),
    };
    WriteFifo(std::span{bytes});
}

void GxInterface::WriteFifoFloat(float value) {
    WriteFifo32(std::bit_cast<uint32_t>(value));
}

void GxInterface::WriteFifoBurst(const uint8_t* data, size_t size_bytes) {
    WriteFifo(std::span{data, size_bytes});
}

// Keep scalar stores fixed width so the compiler can emit one strb,
// strh or str, even when the final packet is many KiB long.
template<size_t Size>
void GxInterface::WriteFifo(std::span<const uint8_t, Size> data) {
    if (data.empty()) return;
    fifo_bytes_written_ += data.size();
    const bool detached = fifo_memory_writer_ && !(cp_regs_[kCpControl / 2u] & kCpCtrlLink);
    if (processing_fifo_ || detached) [[unlikely]] {
        if (DivertWrite(data, detached)) return;
    }
    if constexpr (Size == std::dynamic_extent) {
        // Immediate matrices arrive as a complete XF command. Consume
        // the caller's packet directly when there is no partial command.
        if (!fifo_used_ && data[0] == 0x10 && data.size() >= 9 && PacketSize(data) == data.size()) {
            processing_fifo_ = true;
            ProcessCommand(data, 0x10);
            processing_fifo_ = false;
            if (!deferred_fifo_.empty()) ProcessFifoBuffer();
            return;
        }
    }
    AppendFifo(data);
    if constexpr (Size == 1 || Size == std::dynamic_extent) {
        if (fifo_used_ == 1) needed_fifo_bytes_ = HeaderSize(data.front());
    }
    if (fifo_used_ < needed_fifo_bytes_) return;
    FinishFifoWrite();
}

// Share packet processing across store widths. Most scalar writes
// only extend a partial packet and can return without entering here.
[[gnu::noinline]] void GxInterface::FinishFifoWrite() {
    const auto opcode = static_cast<uint8_t>(fifo_buffer_[0] & 0xF8u);
    if (fifo_used_ == 5 && opcode == 0x10) {
        needed_fifo_bytes_ = PacketSize({fifo_buffer_.data(), 5});
        return;
    }
    // Handle one completed packet here unless it needs a display-list
    // reader, draw header decoding or a deferred PE interrupt.
    if (fifo_used_ == needed_fifo_bytes_ && fifo_used_ != 3 && opcode != 0x40 &&
        !(opcode == 0x60 && IsPeEvent(fifo_buffer_[1]))) {
        processing_fifo_ = true;
        ProcessCommand({fifo_buffer_.data(), fifo_used_}, opcode);
        processing_fifo_ = false;
        fifo_used_ = needed_fifo_bytes_ = 0;
        if (deferred_fifo_.empty()) return;
        AppendFifo(std::span<const uint8_t>{deferred_fifo_});
        deferred_fifo_.clear();
    }
    ProcessFifoBuffer();
}

template<size_t Size>
void GxInterface::AppendFifo(std::span<const uint8_t, Size> data) {
    // Keep storage at its high-water mark across packets.
    if (data.size() > fifo_buffer_.size() - fifo_used_) [[unlikely]] {
        fifo_buffer_.resize(fifo_used_ + data.size());
    }
    const auto used = fifo_used_;
    std::memcpy(fifo_buffer_.data() + used, data.data(), data.size());
    fifo_used_ = used + data.size();
}

[[gnu::noinline]] bool GxInterface::DivertWrite(std::span<const uint8_t> data, bool detached) {
    if (detached) {
        uint32_t base = 0, end = 0;
        pi_.Read32(ProcessorInterface::kRegCpFifoBase, base);
        pi_.Read32(ProcessorInterface::kRegCpFifoEnd, end);
        if (end != 0 && end >= base) {
            WriteDetachedFifo(data.data(), data.size());
            return true;
        }
    }
    if (processing_fifo_) [[unlikely]] {
        deferred_fifo_.insert(deferred_fifo_.end(), data.begin(), data.end());
        return true;
    }
    return false;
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

// Packet parsing and the renderer consume the same CP vertex description.
// Only the two global descriptors and this format's three VAT words affect
// it. Array addresses and strides can change independently on every draw.
const GxInterface::VertexLayout& GxInterface::Layout(uint8_t format) const noexcept {
    auto& layout = layouts_[format];
    if (!layout.ready) {
        layout.count = 0;
        layout.stride = DecodeLayout(format, layout);
        layout.ready = true;
    }
    return layout;
}

size_t GxInterface::DecodeLayout(uint8_t format, VertexLayout& layout) const noexcept {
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
            layout.indexed[layout.count++] = {
                static_cast<uint32_t>(stride), static_cast<uint32_t>(direct), static_cast<uint8_t>(attr),
                static_cast<uint8_t>(descriptor - 1), static_cast<uint8_t>(indices)};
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
    const auto& layout = Layout(draw[0] & 7);
    const auto stride = layout.stride;
    const uint16_t count = (uint16_t{draw[1]} << 8) | draw[2];
    if (count == 0 || stride == kInvalidPacket || stride * count != draw.size() - 3) {
        return spans;
    }
    for (unsigned attr = 0; attr < layout.count; ++attr) {
        const auto [offset, element_bytes, slot, index_bytes, index_count] = layout.indexed[attr];
        // Scan the indices once, multiply by the array stride once. Only a
        // position can use the all-ones sentinel to skip a vertex. NBT3 has
        // three indices, each into a separate vector within the NBT entry.
        const int index = index_bytes == 1
            ? LargestIndex<1>(draw.data() + 3 + offset, stride, count, index_count, slot == 0)
            : LargestIndex<2>(draw.data() + 3 + offset, stride, count, index_count, slot == 0);
        if (index >= 0) {
            const uint32_t array_stride = cp_pipeline_regs_[0xB0 + slot] & 0xFF;
            spans[slot] = static_cast<uint32_t>(index) * array_stride + element_bytes;
        }
    }
    return spans;
}

size_t GxInterface::PacketSize(std::span<const uint8_t> data) const noexcept {
    const auto header = HeaderSize(data.front());
    if (!header) return kInvalidPacket;
    if (data.size() < header) return header;
    if ((data.front() & 0xF8u) == 0x10)
        return 5 + ((ReadBe32(data.data() + 1) >> 16) + 1) * 4;
    if (header == 3) {
        const size_t stride = Layout(data.front() & 7).stride;
        const uint16_t count = (uint16_t{data[1]} << 8) | data[2];
        return stride == kInvalidPacket ? kInvalidPacket : 3 + stride * count;
    }
    return header;
}

bool GxInterface::ProcessGeometry(uint32_t address, std::span<const uint8_t> list) {
    // Mesh display lists often contain dozens of tiny triangle strips.
    // Reuse their decoding only for identical bytes and CP formats. Guest
    // arrays can move or change between calls, so cache no array contents
    // or pointers. The renderer must bind the current arrays every time.
    constexpr size_t budget = 2 * 1024 * 1024;
    if ((packet_callback_ && !geometry_callback_) || list.empty() || list.size() > 65536) return false;
    const auto first = list.front() & 0xF8u;
    if (first && first < 0x80 && (first < 0x20 || first > 0x38)) return false;
    const auto regs = [&](uint8_t format) {
        return std::array{cp_pipeline_regs_[0x50], cp_pipeline_regs_[0x60],
                          cp_pipeline_regs_[0x70 + format], cp_pipeline_regs_[0x80 + format],
                          cp_pipeline_regs_[0x90 + format]};
    };
    const auto* strides = cp_pipeline_regs_.data() + 0xB0;
    auto it = geometry_.find(address);
    if (it == geometry_.end() || it->second.bytes.size() != list.size() ||
        it->second.format_regs != regs(it->second.format) ||
        !std::equal(it->second.array_strides.begin(), it->second.array_strides.end(), strides) ||
        !std::equal(list.begin(), list.end(), it->second.bytes.begin())) {
        Geometry entry;
        for (size_t pos = 0; pos < list.size();) {
            const auto rest = list.subspan(pos);
            if (!rest.front()) {
                ++pos;
                continue;
            }
            const auto op = rest.front() & 0xF8u;
            if (op >= 0x80 && op <= 0xB8) {
                const uint8_t format = rest.front() & 7;
                if (entry.draws && entry.format != format) return false;
                entry.format = format;
                const size_t size = PacketSize(rest);
                if (size > rest.size()) return false;
                const auto spans = IndexedArraySpans(rest.first(size));
                for (size_t i = 0; i < spans.size(); ++i)
                    entry.spans[i] = std::max(entry.spans[i], spans[i]);
                ++entry.draws;
                pos += size;
            } else if (op >= 0x20 && op <= 0x38 && rest.size() >= 5) {
                const unsigned slot = 12 + (op - 0x20) / 8;
                const uint32_t word = ReadBe32(rest.data() + 1);
                const uint32_t size = (word >> 16) * (strides[slot] & 255) + (((word >> 12) & 15) + 1) * 4;
                entry.spans[slot] = std::max(entry.spans[slot], size);
                pos += 5;
            } else {
                // Commands with side effects and nested calls stay ordered
                // through the packet path, including PE interrupts.
                return false;
            }
        }
        if (!entry.draws) return false;
        entry.format_regs = regs(entry.format);
        std::copy_n(strides, entry.array_strides.size(), entry.array_strides.begin());
        entry.bytes.assign(list.begin(), list.end());
        if (geometry_bytes_ + list.size() > budget || geometry_.size() >= 4096) {
            geometry_.clear();
            geometry_bytes_ = 0;
        } else if (it != geometry_.end()) {
            geometry_bytes_ -= it->second.bytes.size();
        }
        it = geometry_.insert_or_assign(address, std::move(entry)).first;
        geometry_bytes_ += list.size();
    }
    if (geometry_callback_ && !geometry_callback_(list, it->second.spans, packet_user_data_)) return false;
    draw_count_ += it->second.draws;
    return true;
}

size_t GxInterface::ProcessPackets(std::span<const uint8_t> data, unsigned depth, size_t& dl_budget,
                                   std::vector<PeEvent>& events) {
    size_t offset = 0;
    while (offset < data.size()) {
        // Display lists pad the stream to a gather line with one-byte
        // NOPs. Skip the run only at command boundaries.
        if (data[offset] < 8 && skip_padding_) {
            do { ++offset; } while (offset < data.size() && data[offset] < 8);
            continue;
        }
        const size_t size = PacketSize(data.subspan(offset));
        if (size == kInvalidPacket) {
            ++invalid_packet_count_;
            return data.size();
        }
        if (size > data.size() - offset) {
            // A draw can arrive one scalar at a time. Wait for its header
            // or payload once instead of decoding the same VAT on every
            // write. Display lists never continue in the outer FIFO.
            if (depth == 0) needed_fifo_bytes_ = size;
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
            if (list.size() == length && ProcessGeometry(address, list)) continue;
            if (list.size() != length ||
                ProcessPackets(list, depth + 1, dl_budget, events) != length) {
                ++invalid_packet_count_;
            }
            continue;
        }
        ProcessCommand(packet, opcode);
        if (opcode == 0x60 && IsPeEvent(packet[1])) {
            const uint8_t id = packet[1];
            if (id == 0x45u) {
                events.push_back({kPeSrFinish, 0});
            } else {
                const auto token = static_cast<uint16_t>((packet[3] << 8) | packet[4]);
                events.push_back({static_cast<uint16_t>(id == 0x48u ? kPeSrToken : 0u), token});
            }
        }
    }
    return offset;
}

void GxInterface::ProcessCommand(std::span<const uint8_t> packet, uint8_t opcode) {
    if (packet_callback_ && (opcode || !skip_padding_)) {
        packet_callback_(packet, packet_user_data_);
    }

    if (opcode == 0x08) {
        const uint8_t reg = packet[1];
        const auto value = ReadBe32(packet.data() + 2);
        if (cp_pipeline_regs_[reg] != value) {
            if (reg == 0x50 || reg == 0x60) {
                for (auto& layout : layouts_) layout.ready = false;
            } else if (reg >= 0x70 && reg <= 0x97 && (reg & 8) == 0) {
                layouts_[reg & 7].ready = false;
            }
            cp_pipeline_regs_[reg] = value;
        }
        ++cp_write_count_;
    } else if (opcode == 0x10) {
        xf_write_count_ += (packet.size() - 5) / 4;
    } else if (opcode == 0x60) {
        const uint32_t word = ReadBe32(packet.data() + 1);
        const uint8_t reg = static_cast<uint8_t>(word >> 24);
        bp_regs_[reg] = word & 0x00FFFFFFu;
        ++bp_write_count_;
    } else if (opcode >= 0x80) {
        ++draw_count_;
    }
}

void GxInterface::ProcessFifoBuffer() {
    // Keep spans stable if an output callback writes another FIFO packet.
    // Dispatch IRQs only once parsing is done; an ISR can switch guest fibers.
    std::vector<PeEvent> events;
    size_t dl_budget = kDisplayListBudget;
    processing_fifo_ = true;
    do {
        const std::span<const uint8_t> bytes{fifo_buffer_.data(), fifo_used_};
        needed_fifo_bytes_ = 0;
        const size_t consumed = ProcessPackets(bytes, 0, dl_budget, events);
        fifo_used_ -= consumed;
        if (consumed && fifo_used_)
            std::memmove(fifo_buffer_.data(), fifo_buffer_.data() + consumed, fifo_used_);
        if (deferred_fifo_.empty()) {
            break;
        }
        AppendFifo(std::span<const uint8_t>{deferred_fifo_});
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
