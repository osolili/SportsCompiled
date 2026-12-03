#include "hw/exi_controller.h"

#include <algorithm>

namespace sportscompiled::hw {

namespace {

constexpr uint32_t kRegOffsetCpr = 0x00u;
constexpr uint32_t kRegOffsetMar = 0x04u;
constexpr uint32_t kRegOffsetLength = 0x08u;
constexpr uint32_t kRegOffsetCr = 0x0Cu;
constexpr uint32_t kRegOffsetData = 0x10u;

// IPL EXI SRAM base command address (bits 6..29 = 0x20000100 for read, 0xA0000100 for write).
constexpr uint32_t kIplSramAddrMask = 0x7FFFFFC0u;
constexpr uint32_t kIplSramBaseAddr = 0x20000100u;
constexpr uint32_t kIplSramMaxAddr = kIplSramBaseAddr + (ExiController::kSramSize * 0x40u);

void InitializeDefaultSram(std::array<uint8_t, ExiController::kSramSize>& sram) noexcept {
    sram.fill(0);
    // Compute OSSram checksums over big-endian u16 words [0x0C, 0x14).
    uint16_t checksum = 0;
    uint16_t inv_checksum = 0;
    for (size_t offset = 0x0C; offset < 0x14; offset += 2) {
        const uint16_t word = static_cast<uint16_t>(
            (static_cast<uint16_t>(sram[offset]) << 8) | sram[offset + 1]);
        checksum = static_cast<uint16_t>(checksum + word);
        inv_checksum = static_cast<uint16_t>(inv_checksum + static_cast<uint16_t>(~word));
    }
    sram[0] = static_cast<uint8_t>(checksum >> 8);
    sram[1] = static_cast<uint8_t>(checksum & 0xFFu);
    sram[2] = static_cast<uint8_t>(inv_checksum >> 8);
    sram[3] = static_cast<uint8_t>(inv_checksum & 0xFFu);
}

} // namespace

void ExiController::Reset() noexcept {
    for (auto& ch : channels_) {
        ch = Channel{};
    }
    InitializeDefaultSram(sram_);
    sram_cmd_active_ = false;
    sram_cmd_write_ = false;
    sram_cursor_ = 0;
    SyncInterrupt();
}

bool ExiController::DecodeAddress(uint32_t address, unsigned& channel, uint32_t& reg_offset) noexcept {
    if (address < kBaseAddress || address >= kEndAddress || (address & 3u) != 0) {
        return false;
    }
    const uint32_t rel = address - kBaseAddress;
    channel = rel / kChannelStride;
    reg_offset = rel % kChannelStride;
    return channel < kChannelCount;
}

bool ExiController::Read32(uint32_t address, uint32_t& out_value) const noexcept {
    unsigned channel = 0;
    uint32_t reg_offset = 0;
    if (!DecodeAddress(address, channel, reg_offset)) {
        return false;
    }
    const Channel& ch = channels_[channel];
    switch (reg_offset) {
    case kRegOffsetCpr:
        out_value = ch.cpr;
        return true;
    case kRegOffsetMar:
        out_value = ch.mar;
        return true;
    case kRegOffsetLength:
        out_value = ch.length;
        return true;
    case kRegOffsetCr:
        out_value = ch.cr;
        return true;
    case kRegOffsetData:
        out_value = ch.data;
        return true;
    default:
        return false;
    }
}

bool ExiController::Write32(uint32_t address, uint32_t value) noexcept {
    unsigned channel = 0;
    uint32_t reg_offset = 0;
    if (!DecodeAddress(address, channel, reg_offset)) {
        return false;
    }
    Channel& ch = channels_[channel];
    switch (reg_offset) {
    case kRegOffsetCpr: {
        const uint32_t remaining_irqs =
            (ch.cpr & kCprW1cBits) & ~(value & kCprW1cBits);
        const uint32_t readonly_status = ch.cpr & kCprExt;
        ch.cpr = remaining_irqs | readonly_status | (value & kCprWritableBits);
        if (channel == 0 && (ch.cpr & kCprCs1B) == 0) {
            sram_cmd_active_ = false;
        }
        SyncInterrupt();
        return true;
    }
    case kRegOffsetMar:
        ch.mar = value & 0x03FFFFE0u;
        return true;
    case kRegOffsetLength:
        ch.length = value & 0x03FFFFE0u;
        return true;
    case kRegOffsetCr:
        ch.cr = value & 0x3Fu;
        if ((ch.cr & kCrTstart) != 0) {
            ExecuteTransfer(channel);
        }
        return true;
    case kRegOffsetData:
        ch.data = value;
        return true;
    default:
        return false;
    }
}

void ExiController::ExecuteTransfer(unsigned channel) noexcept {
    Channel& ch = channels_[channel];
    const uint32_t rw = (ch.cr & kCrRwMask) >> kCrRwShift;
    const uint32_t len = ((ch.cr & kCrTlenMask) >> kCrTlenShift) + 1u;
    const bool is_dma = (ch.cr & kCrDma) != 0;

    if (channel == 0 && (ch.cpr & kCprCsMask) == kCprCs1B) {
        if (is_dma) {
            HandleChannel0InternalDma(rw);
        } else {
            HandleChannel0InternalImm(rw, len);
        }
    } else if (!is_dma && rw != kTransferWrite) {
        // No external device is attached on other chip-select lines: open bus reads 0xFF bytes.
        ch.data = 0xFFFFFFFFu;
    }

    ch.cr &= ~kCrTstart;
    ch.cpr |= kCprTcInt;
    SyncInterrupt();
}

void ExiController::HandleChannel0InternalImm(uint32_t rw, uint32_t len) noexcept {
    Channel& ch = channels_[0];
    if (!sram_cmd_active_) {
        if (rw == kTransferWrite && len == 4) {
            const uint32_t masked = ch.data & kIplSramAddrMask;
            if (masked >= kIplSramBaseAddr && masked < kIplSramMaxAddr) {
                sram_cmd_active_ = true;
                sram_cmd_write_ = (ch.data & 0x80000000u) != 0;
                sram_cursor_ = (masked - kIplSramBaseAddr) >> 6;
            }
        }
        return;
    }

    if (rw == kTransferRead && !sram_cmd_write_) {
        uint32_t word = 0;
        for (uint32_t i = 0; i < len; ++i) {
            const uint8_t byte =
                sram_cursor_ < kSramSize ? sram_[sram_cursor_++] : 0xFFu;
            word |= static_cast<uint32_t>(byte) << ((3u - i) * 8u);
        }
        ch.data = word;
    } else if (rw == kTransferWrite && sram_cmd_write_) {
        for (uint32_t i = 0; i < len; ++i) {
            const uint8_t byte =
                static_cast<uint8_t>((ch.data >> ((3u - i) * 8u)) & 0xFFu);
            if (sram_cursor_ < kSramSize) {
                sram_[sram_cursor_++] = byte;
            }
        }
    }
}

void ExiController::HandleChannel0InternalDma(uint32_t rw) noexcept {
    Channel& ch = channels_[0];
    if (!sram_cmd_active_ || ch.length == 0) {
        return;
    }
    const size_t available = sram_cursor_ < kSramSize ? (kSramSize - sram_cursor_) : 0;
    const size_t count = std::min<size_t>(ch.length, available);
    if (count == 0) {
        return;
    }

    if (rw == kTransferRead && !sram_cmd_write_ && memory_.write != nullptr) {
        memory_.write(ch.mar, sram_.data() + sram_cursor_, count, memory_.user_data);
        sram_cursor_ += count;
    } else if (rw == kTransferWrite && sram_cmd_write_ && memory_.read != nullptr) {
        memory_.read(ch.mar, sram_.data() + sram_cursor_, count, memory_.user_data);
        sram_cursor_ += count;
    }
}

void ExiController::RaiseInterrupt(unsigned channel, uint32_t flags) noexcept {
    if (channel >= kChannelCount) {
        return;
    }
    channels_[channel].cpr |= (flags & kCprW1cBits);
    SyncInterrupt();
}

uint32_t ExiController::ChannelCpr(unsigned channel) const noexcept {
    return channel < kChannelCount ? channels_[channel].cpr : 0u;
}

void ExiController::SyncInterrupt() noexcept {
    bool pending = false;
    for (const Channel& ch : channels_) {
        if ((ch.cpr & (ch.cpr << 1) & kCprW1cBits) != 0) {
            pending = true;
            break;
        }
    }
    pi_.SetInterrupt(ProcessorInterface::kIntExi, pending);
}

} // namespace sportscompiled::hw
