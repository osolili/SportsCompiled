#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Command Processor (0xCC000000..0xCC0000FF), Pixel Engine (0xCC001000..0xCC0010FF),
// and WGPipe GX FIFO command stream state.
class GxInterface {
public:
    static constexpr uint32_t kCpBase = 0xCC000000u;
    static constexpr uint32_t kCpEnd = 0xCC000100u;
    static constexpr uint32_t kPeBase = 0xCC001000u;
    static constexpr uint32_t kPeEnd = 0xCC001100u;

    static constexpr size_t kCpRegCount = 32u;
    static constexpr size_t kPeRegCount = 16u;

    // CP 16-bit register byte offsets.
    static constexpr uint32_t kCpStatus = 0x00u;
    static constexpr uint32_t kCpControl = 0x02u;
    static constexpr uint32_t kCpClear = 0x04u;
    static constexpr uint32_t kCpFifoBaseLo = 0x20u;
    static constexpr uint32_t kCpFifoBaseHi = 0x22u;
    static constexpr uint32_t kCpFifoEndLo = 0x24u;
    static constexpr uint32_t kCpFifoEndHi = 0x26u;
    static constexpr uint32_t kCpFifoRwDistLo = 0x30u;
    static constexpr uint32_t kCpFifoRwDistHi = 0x32u;
    static constexpr uint32_t kCpFifoWrPtrLo = 0x34u;
    static constexpr uint32_t kCpFifoWrPtrHi = 0x36u;
    static constexpr uint32_t kCpFifoRdPtrLo = 0x38u;
    static constexpr uint32_t kCpFifoRdPtrHi = 0x3Au;

    static constexpr uint16_t kCpSrOverflow = 1u << 0;
    static constexpr uint16_t kCpSrUnderflow = 1u << 1;
    static constexpr uint16_t kCpSrReadIdle = 1u << 2;
    static constexpr uint16_t kCpSrCmdIdle = 1u << 3;
    static constexpr uint16_t kCpSrBreakpoint = 1u << 4;
    static constexpr uint16_t kCpCtrlLink = 1u << 4;

    // PE 16-bit register byte offsets.
    static constexpr uint32_t kPeZConf = 0x00u;
    static constexpr uint32_t kPeAlphaConf = 0x02u;
    static constexpr uint32_t kPeStatus = 0x0Au;
    static constexpr uint32_t kPeToken = 0x0Eu;

    static constexpr uint16_t kPeSrTokenMask = 1u << 0;
    static constexpr uint16_t kPeSrFinishMask = 1u << 1;
    static constexpr uint16_t kPeSrToken = 1u << 2;
    static constexpr uint16_t kPeSrFinish = 1u << 3;
    static constexpr uint16_t kPeSrW1cBits = kPeSrToken | kPeSrFinish;

    using MirrorWriteCallback = void (*)(uint32_t address, uint16_t value, void* user_data);
    // Called with one complete big-endian FIFO command. The packet view is
    // only valid until the callback returns.
    using PacketCallback = void (*)(std::span<const uint8_t> packet, void* user_data);
    // Optional fast path for a complete, validated sequence of draws, indexed
    // matrix loads and zero padding. Return false for normal packet handling.
    using ArraySpans = std::array<uint32_t, 16>;
    using GeometryCallback = bool (*)(std::span<const uint8_t> commands, const ArraySpans& spans,
                                      void* user_data);
    using DisplayListReader = std::span<const uint8_t> (*)(uint32_t address, uint32_t size,
                                                           void* user_data);
    using FifoMemoryWriter = bool (*)(uint32_t address, std::span<const uint8_t> bytes,
                                      void* user_data);

    explicit GxInterface(ProcessorInterface& pi) noexcept : pi_(pi) { Reset(); }

    void SetMirrorWriteCallback(MirrorWriteCallback callback, void* user_data) noexcept;
    // Tracing includes NOPs by default. The renderer can skip padding.
    void SetPacketCallback(PacketCallback callback, void* user_data,
                           GeometryCallback geometry = nullptr, bool skip_padding = false) noexcept;
    void SetDisplayListReader(DisplayListReader reader, void* user_data) noexcept;
    void SetFifoMemoryWriter(FifoMemoryWriter writer, void* user_data) noexcept;
    void ResetWriteGatherPipe() noexcept { gather_size_ = 0; }
    void Reset() noexcept;

    bool Read16(uint32_t address, uint16_t& out_value) const noexcept;
    bool Write16(uint32_t address, uint16_t value) noexcept;

    void WriteFifo8(uint8_t value);
    void WriteFifo16(uint16_t value);
    void WriteFifo32(uint32_t value);
    void WriteFifoFloat(float value);
    void WriteFifoBurst(const uint8_t* data, size_t size_bytes);

    uint64_t FifoBytesWritten() const noexcept { return fifo_bytes_written_; }
    uint32_t BpReg(uint8_t index) const noexcept { return bp_regs_[index]; }
    uint32_t CpReg(uint8_t index) const noexcept { return cp_pipeline_regs_[index]; }
    uint16_t PeToken() const noexcept { return pe_regs_[kPeToken / 2u]; }
    size_t BpWriteCount() const noexcept { return bp_write_count_; }
    size_t CpWriteCount() const noexcept { return cp_write_count_; }
    size_t XfWriteCount() const noexcept { return xf_write_count_; }
    size_t DrawCount() const noexcept { return draw_count_; }
    size_t InvalidPacketCount() const noexcept { return invalid_packet_count_; }

    // Minimum byte span needed from each draw-indexed array (CP A0..AB).
    // The packet must be a complete draw under the current CP/VAT state.
    std::array<uint32_t, 12> IndexedArraySpans(std::span<const uint8_t> draw) const noexcept;

private:
    struct PeEvent {
        uint16_t status_bits;
        uint16_t token;
    };

    static bool DecodeCpOffset(uint32_t address, uint32_t& out_offset) noexcept;
    static bool DecodePeOffset(uint32_t address, uint32_t& out_offset) noexcept;
    size_t PacketSize(std::span<const uint8_t> data) const noexcept;
    struct VertexAttribute {
        uint32_t offset;
        uint32_t element_bytes;
        uint8_t slot;
        uint8_t index_bytes;
        uint8_t index_count;
    };
    struct VertexLayout {
        std::array<VertexAttribute, 12> indexed{};
        size_t stride = 0;
        unsigned count = 0;
        bool ready = false;
    };
    const VertexLayout& Layout(uint8_t format) const noexcept;
    size_t DecodeLayout(uint8_t format, VertexLayout& layout) const noexcept;
    struct Geometry {
        std::vector<uint8_t> bytes;
        std::array<uint32_t, 5> format_regs;
        std::array<uint32_t, 16> array_strides;
        ArraySpans spans{};
        unsigned draws = 0;
        uint8_t format = 0;
    };
    bool ProcessGeometry(uint32_t address, std::span<const uint8_t> list);
    std::unordered_map<uint32_t, Geometry> geometry_;
    size_t geometry_bytes_ = 0;
    void WriteDetachedFifo(const uint8_t* data, size_t size);
    template<size_t Size>
    [[gnu::always_inline]] inline void WriteFifo(std::span<const uint8_t, Size> data);
    template<size_t Size>
    [[gnu::always_inline]] inline void AppendFifo(std::span<const uint8_t, Size> data);
    void FinishFifoWrite();
    void ProcessFifoBuffer();
    bool DivertWrite(std::span<const uint8_t> data, bool detached);
    [[gnu::always_inline]] inline void ProcessCommand(std::span<const uint8_t> packet, uint8_t opcode);
    size_t ProcessPackets(std::span<const uint8_t> data, unsigned depth, size_t& dl_budget,
                          std::vector<PeEvent>& events);
    void RaisePeEvent(uint16_t status_bits, uint16_t token) noexcept;
    void SyncPeInterrupts() noexcept;
    void SyncMirror(uint32_t address, uint16_t value) const noexcept;

    ProcessorInterface& pi_;
    std::array<uint16_t, kCpRegCount> cp_regs_{};
    std::array<uint16_t, kPeRegCount> pe_regs_{};
    std::array<uint32_t, 256> bp_regs_{};
    std::array<uint32_t, 256> cp_pipeline_regs_{};
    mutable std::array<VertexLayout, 8> layouts_{};
    std::vector<uint8_t> fifo_buffer_;
    size_t fifo_used_ = 0;
    std::vector<uint8_t> deferred_fifo_;
    size_t needed_fifo_bytes_ = 0;
    bool processing_fifo_ = false;
    bool skip_padding_ = true;
    uint64_t fifo_bytes_written_ = 0;
    size_t bp_write_count_ = 0;
    size_t cp_write_count_ = 0;
    size_t xf_write_count_ = 0;
    size_t draw_count_ = 0;
    size_t invalid_packet_count_ = 0;
    MirrorWriteCallback mirror_callback_ = nullptr;
    void* mirror_user_data_ = nullptr;
    PacketCallback packet_callback_ = nullptr;
    GeometryCallback geometry_callback_ = nullptr;
    void* packet_user_data_ = nullptr;
    DisplayListReader display_list_reader_ = nullptr;
    void* display_list_user_data_ = nullptr;
    FifoMemoryWriter fifo_memory_writer_ = nullptr;
    void* fifo_memory_user_data_ = nullptr;
    std::array<uint8_t, 32> gather_{};
    size_t gather_size_ = 0;
};

} // namespace sportscompiled::hw
