#include "hw/video_interface.h"

namespace sportscompiled::hw {

void VideoInterface::SetMirrorWriteCallback(MirrorWriteCallback callback, void* user_data) noexcept {
    mirror_callback_ = callback;
    mirror_user_data_ = user_data;
    for (std::size_t i = 0; i < kRegCount; ++i) {
        SyncMirror(static_cast<uint32_t>(i * 2u));
    }
}

void VideoInterface::Reset() noexcept {
    regs_.fill(0u);
    for (std::size_t i = 0; i < kRegCount; ++i) {
        SyncMirror(static_cast<uint32_t>(i * 2u));
    }
    SyncViInterrupt();
}

bool VideoInterface::DecodeOffset(uint32_t address, uint32_t& out_offset) noexcept {
    if (address < kBaseAddress || address >= kEndAddress || (address & 1u) != 0u) {
        return false;
    }
    const uint32_t offset = address - kBaseAddress;
    if (offset / 2u >= kRegCount) {
        return false;
    }
    out_offset = offset;
    return true;
}

bool VideoInterface::Read16(uint32_t address, uint16_t& out_value) const noexcept {
    uint32_t offset = 0;
    if (!DecodeOffset(address, offset)) {
        return false;
    }
    out_value = regs_[offset / 2u];
    return true;
}

bool VideoInterface::Write16(uint32_t address, uint16_t value) noexcept {
    uint32_t offset = 0;
    if (!DecodeOffset(address, offset)) {
        return false;
    }
    WriteRegOffset(offset, value);
    return true;
}

bool VideoInterface::Read32(uint32_t address, uint32_t& out_value) const noexcept {
    uint32_t offset = 0;
    if ((address & 3u) != 0u || !DecodeOffset(address, offset) || (offset / 2u + 1u) >= kRegCount) {
        return false;
    }
    const uint32_t hi = regs_[offset / 2u];
    const uint32_t lo = regs_[offset / 2u + 1u];
    out_value = (hi << 16) | lo;
    return true;
}

bool VideoInterface::Write32(uint32_t address, uint32_t value) noexcept {
    uint32_t offset = 0;
    if ((address & 3u) != 0u || !DecodeOffset(address, offset) || (offset / 2u + 1u) >= kRegCount) {
        return false;
    }
    WriteRegOffset(offset, static_cast<uint16_t>(value >> 16));
    WriteRegOffset(offset + 2u, static_cast<uint16_t>(value & 0xFFFFu));
    return true;
}

void VideoInterface::TriggerDisplayInterrupt(unsigned index) noexcept {
    if (index >= 4u) {
        return;
    }
    const uint32_t reg_idx = (kDi0HighOffset + index * 4u) / 2u;
    if ((regs_[reg_idx] & kDiEnable) != 0u) {
        regs_[reg_idx] |= kDiInt;
        SyncMirror(reg_idx * 2u);
        SyncViInterrupt();
    }
}

void VideoInterface::SetBeamPosition(uint16_t dpv, uint16_t dph) noexcept {
    WriteRegOffset(kDpvOffset, dpv);
    WriteRegOffset(kDphOffset, dph);
}

uint16_t VideoInterface::ReadRegByOffset(uint32_t offset) const noexcept {
    if (offset / 2u >= kRegCount) {
        return 0u;
    }
    return regs_[offset / 2u];
}

void VideoInterface::WriteRegOffset(uint32_t offset, uint16_t value) noexcept {
    if (offset == kDcrOffset && (value & kDcrReset) != 0u) {
        value = static_cast<uint16_t>(value & ~kDcrReset);
    }
    regs_[offset / 2u] = value;
    SyncMirror(offset);
    if (offset >= kDi0HighOffset && offset <= kDi3HighOffset && ((offset - kDi0HighOffset) % 4u) == 0u) {
        SyncViInterrupt();
    }
}

void VideoInterface::SyncViInterrupt() noexcept {
    bool pending = false;
    for (unsigned i = 0; i < 4u; ++i) {
        const uint16_t di_hi = regs_[(kDi0HighOffset + i * 4u) / 2u];
        if ((di_hi & kDiEnable) != 0u && (di_hi & kDiInt) != 0u) {
            pending = true;
            break;
        }
    }
    pi_.SetInterrupt(ProcessorInterface::kIntVi, pending);
}

void VideoInterface::SyncMirror(uint32_t offset) const noexcept {
    if (mirror_callback_ != nullptr) {
        mirror_callback_(kBaseAddress + offset, regs_[offset / 2u], mirror_user_data_);
    }
}

} // namespace sportscompiled::hw
