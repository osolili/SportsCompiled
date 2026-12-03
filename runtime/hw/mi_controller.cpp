#include "hw/mi_controller.h"

namespace sportscompiled::hw {

namespace {

constexpr std::size_t kIdxIntMask = (MiController::kRegIntMask - MiController::kBaseAddress) / 2u;
constexpr std::size_t kIdxIntCause = (MiController::kRegIntCause - MiController::kBaseAddress) / 2u;

} // namespace

void MiController::Reset() noexcept {
    regs_.fill(0);
    SyncInterrupt();
}

bool MiController::Read16(uint32_t address, uint16_t& out_value) const noexcept {
    if (address < kBaseAddress || address >= kEndAddress || (address & 1u) != 0) {
        return false;
    }
    out_value = regs_[(address - kBaseAddress) / 2u];
    return true;
}

bool MiController::Write16(uint32_t address, uint16_t value) noexcept {
    if (address < kBaseAddress || address >= kEndAddress || (address & 1u) != 0) {
        return false;
    }
    const std::size_t idx = (address - kBaseAddress) / 2u;
    if (address == kRegIntMask) {
        regs_[kIdxIntMask] = value & kInterruptBitsMask;
        SyncInterrupt();
        return true;
    }
    if (address == kRegIntCause) {
        regs_[kIdxIntCause] &= static_cast<uint16_t>(~(value & kInterruptBitsMask));
        SyncInterrupt();
        return true;
    }
    regs_[idx] = value;
    return true;
}

void MiController::RaiseInterrupt(uint16_t flags) noexcept {
    regs_[kIdxIntCause] |= (flags & kInterruptBitsMask);
    SyncInterrupt();
}

void MiController::SyncInterrupt() noexcept {
    pi_.SetInterrupt(ProcessorInterface::kIntMem,
                     (regs_[kIdxIntCause] & regs_[kIdxIntMask]) != 0);
}

} // namespace sportscompiled::hw
