#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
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

    explicit GxInterface(ProcessorInterface& pi) noexcept : pi_(pi) { Reset(); }

    void SetMirrorWriteCallback(MirrorWriteCallback callback, void* user_data) noexcept;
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

private:
    static bool DecodeCpOffset(uint32_t address, uint32_t& out_offset) noexcept;
    static bool DecodePeOffset(uint32_t address, uint32_t& out_offset) noexcept;
    void ProcessFifoBuffer();
    void RaisePeEvent(uint16_t status_bits, uint16_t token) noexcept;
    void SyncPeInterrupts() noexcept;
    void SyncMirror(uint32_t address, uint16_t value) const noexcept;

    ProcessorInterface& pi_;
    std::array<uint16_t, kCpRegCount> cp_regs_{};
    std::array<uint16_t, kPeRegCount> pe_regs_{};
    std::array<uint32_t, 256> bp_regs_{};
    std::array<uint32_t, 256> cp_pipeline_regs_{};
    std::vector<uint8_t> fifo_buffer_;
    uint64_t fifo_bytes_written_ = 0;
    size_t bp_write_count_ = 0;
    size_t cp_write_count_ = 0;
    size_t xf_write_count_ = 0;
    MirrorWriteCallback mirror_callback_ = nullptr;
    void* mirror_user_data_ = nullptr;
};

} // namespace sportscompiled::hw
