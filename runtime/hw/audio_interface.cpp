#include "hw/audio_interface.h"

namespace sportscompiled::hw {

bool AudioInterface::DecodeOffset(uint32_t address, uint32_t& out_offset) noexcept {
    if ((address >= 0xCD006C00u && address < 0xCD006C40u) ||
        (address >= 0xCD806C00u && address < 0xCD806C40u) ||
        (address >= 0xCC006C00u && address < 0xCC006C40u)) {
        out_offset = address & 0x3Fu;
        return true;
    }
    return false;
}

void AudioInterface::Reset() noexcept {
    aicr_ = 0;
    aivr_ = 0;
    aiscnt_ = 0;
    aiit_ = 0;
    SyncInterrupt();
}

bool AudioInterface::ReadReg32(uint32_t offset, uint32_t& out_value) noexcept {
    switch (offset) {
    case kOffsetAicr:
        out_value = aicr_;
        return true;
    case kOffsetAivr:
        out_value = aivr_;
        return true;
    case kOffsetAiscnt:
        if ((aicr_ & kAicrPstat) != 0) {
            aiscnt_ = (aiscnt_ + 1u) & 0x7FFFFFFFu;
        }
        out_value = aiscnt_;
        return true;
    case kOffsetAiit:
        out_value = aiit_;
        return true;
    default:
        return false;
    }
}

bool AudioInterface::WriteReg32(uint32_t offset, uint32_t value) noexcept {
    switch (offset) {
    case kOffsetAicr: {
        const uint32_t remaining_irq =
            (value & kAicrAiInt) != 0 ? 0u : (aicr_ & kAicrAiInt);
        aicr_ = remaining_irq | (value & kAicrWritableMask);
        if ((value & kAicrScReset) != 0) {
            aiscnt_ = 0;
        }
        SyncInterrupt();
        return true;
    }
    case kOffsetAivr:
        aivr_ = value;
        return true;
    case kOffsetAiscnt:
        return true;
    case kOffsetAiit:
        aiit_ = value;
        return true;
    default:
        return false;
    }
}

bool AudioInterface::Read32(uint32_t address, uint32_t& out_value) noexcept {
    uint32_t offset = 0;
    if ((address & 3u) != 0 || !DecodeOffset(address, offset)) {
        return false;
    }
    return ReadReg32(offset, out_value);
}

bool AudioInterface::Write32(uint32_t address, uint32_t value) noexcept {
    uint32_t offset = 0;
    if ((address & 3u) != 0 || !DecodeOffset(address, offset)) {
        return false;
    }
    return WriteReg32(offset, value);
}

bool AudioInterface::Read16(uint32_t address, uint16_t& out_value) noexcept {
    uint32_t offset = 0;
    if ((address & 1u) != 0 || !DecodeOffset(address, offset)) {
        return false;
    }
    uint32_t reg = 0;
    if (!ReadReg32(offset & ~3u, reg)) {
        return false;
    }
    out_value = static_cast<uint16_t>((offset & 2u) == 0 ? (reg >> 16) : (reg & 0xFFFFu));
    return true;
}

bool AudioInterface::Write16(uint32_t address, uint16_t value) noexcept {
    uint32_t offset = 0;
    if ((address & 1u) != 0 || !DecodeOffset(address, offset)) {
        return false;
    }
    const uint32_t aligned = offset & ~3u;
    uint32_t cur = 0;
    if (!ReadReg32(aligned, cur)) {
        return false;
    }
    const uint32_t next = (offset & 2u) == 0
                              ? ((cur & 0x0000FFFFu) | (static_cast<uint32_t>(value) << 16))
                              : ((cur & 0xFFFF0000u) | value);
    return WriteReg32(aligned, next);
}

void AudioInterface::SyncInterrupt() noexcept {
    const bool pending = (aicr_ & kAicrAiInt) != 0 && (aicr_ & kAicrAiIntMsk) != 0;
    pi_.SetInterrupt(ProcessorInterface::kIntAi, pending);
}

} // namespace sportscompiled::hw
