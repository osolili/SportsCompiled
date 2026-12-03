#include "hw/gx_interface.h"

#include <bit>
#include <cstring>

namespace sportscompiled::hw {

namespace {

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
    fifo_bytes_written_ = 0;
    bp_write_count_ = 0;
    cp_write_count_ = 0;
    xf_write_count_ = 0;

    for (size_t i = 0; i < kCpRegCount; ++i) {
        SyncMirror(kCpBase + static_cast<uint32_t>(i * 2u), cp_regs_[i]);
    }
    for (size_t i = 0; i < kPeRegCount; ++i) {
        SyncMirror(kPeBase + static_cast<uint32_t>(i * 2u), pe_regs_[i]);
    }
    SyncPeInterrupts();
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
    fifo_buffer_.push_back(value);
    fifo_bytes_written_ += 1u;
    ProcessFifoBuffer();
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
    fifo_buffer_.insert(fifo_buffer_.end(), data, data + size_bytes);
    fifo_bytes_written_ += size_bytes;
    ProcessFifoBuffer();
}

void GxInterface::ProcessFifoBuffer() {
    size_t offset = 0;
    while (offset < fifo_buffer_.size()) {
        const uint8_t cmd = fifo_buffer_[offset];
        if (cmd == 0x00u || cmd == 0x48u) {
            offset += 1u;
            continue;
        }
        if (cmd == 0x08u) { // LOAD_CP_REG: 1 byte cmd + 1 byte reg + 4 bytes val
            if (fifo_buffer_.size() - offset < 6u) {
                break;
            }
            const uint8_t reg = fifo_buffer_[offset + 1u];
            const uint32_t val = ReadBe32(&fifo_buffer_[offset + 2u]);
            cp_pipeline_regs_[reg] = val;
            ++cp_write_count_;
            offset += 6u;
            continue;
        }
        if (cmd == 0x10u) { // LOAD_XF_REG: 1 byte cmd + 4 bytes (count_minus_1<<16 | addr)
            if (fifo_buffer_.size() - offset < 5u) {
                break;
            }
            const uint32_t header = ReadBe32(&fifo_buffer_[offset + 1u]);
            const uint32_t count = ((header >> 16) & 0x0Fu) + 1u;
            const size_t total = 5u + static_cast<size_t>(count) * 4u;
            if (fifo_buffer_.size() - offset < total) {
                break;
            }
            xf_write_count_ += count;
            offset += total;
            continue;
        }
        if (cmd == 0x20u || cmd == 0x28u || cmd == 0x30u || cmd == 0x38u) {
            if (fifo_buffer_.size() - offset < 5u) {
                break;
            }
            offset += 5u;
            continue;
        }
        if (cmd == 0x40u) { // CALL_DL
            if (fifo_buffer_.size() - offset < 9u) {
                break;
            }
            offset += 9u;
            continue;
        }
        if (cmd == 0x61u) { // LOAD_BP_REG: 1 byte cmd + 4 bytes BE (reg<<24 | data)
            if (fifo_buffer_.size() - offset < 5u) {
                break;
            }
            const uint32_t word = ReadBe32(&fifo_buffer_[offset + 1u]);
            const uint8_t reg = static_cast<uint8_t>(word >> 24);
            bp_regs_[reg] = word & 0x00FFFFFFu;
            ++bp_write_count_;
            if (reg == 0x45u) { // PE_DONE
                RaisePeEvent(kPeSrFinish, pe_regs_[kPeToken / 2u]);
            } else if (reg == 0x47u || reg == 0x48u) { // PE_TOKEN / PE_TOKEN_INT
                const uint16_t tok = static_cast<uint16_t>(word & 0xFFFFu);
                RaisePeEvent(reg == 0x48u ? kPeSrToken : 0u, tok);
            }
            offset += 5u;
            continue;
        }
        // Unknown or variable-length draw opcode: clear pending buffer once past header.
        offset = fifo_buffer_.size();
    }
    if (offset > 0) {
        fifo_buffer_.erase(fifo_buffer_.begin(),
                           fifo_buffer_.begin() + static_cast<std::ptrdiff_t>(offset));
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
