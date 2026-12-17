#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace sportscompiled::renderer {

// Avoid writing identical state into Aurora's second FIFO. The guest CP
// still sees every packet and delivers interrupts. Only suppress writes
// that the downstream register cache would discard in the same batch.
class GxRegisters {
public:
    void BeginBatch() {
        bp_seen_.fill(false);
        cp_seen_.fill(false);
        xf_.fill(0);
    }

    uint32_t Bp(uint8_t id) const { return bp_[id]; }

    std::optional<uint32_t> WriteBp(uint32_t word) {
        const auto id = static_cast<uint8_t>(word >> 24);
        if (id == 0xFE) {
            mask_ = word & 0xFFFFFF;
            return std::nullopt;
        }
        // A masked write consumes the mask even if it changes nothing.
        // Shadow values and the pending mask survive host frame boundaries.
        const auto previous = bp_[id];
        const auto value = (previous & ~mask_) | (word & mask_);
        mask_ = 0xFFFFFF;
        bp_[id] = value;
        if (id == 0) {
            // GEN_MODE owns the channel and texture generator counts too.
            xf_[0x09] = xf_[0x3F] = 0;
        }

        // XF can change GEN_MODE. PE, EFB, TLUT, cache invalidation and
        // texture addresses can trigger work without changing any bits.
        const bool state = (id >= 0x06 && id <= 0x43) || (id >= 0x80 && id <= 0x93) ||
                           (id >= 0xA0 && id <= 0xB3) || (id >= 0xC0 && id <= 0xFD);
        if (state && bp_seen_[id] && previous == value) return std::nullopt;
        bp_seen_[id] = true;
        return value;
    }

    bool WriteCp(uint8_t id, uint32_t value) {
        // CP matrix indices are also written by XF. Array bases are
        // resolved at draw time by the bridge. Only cache VCD, VAT and stride.
        if (id == 0x30) xf_[0x18] = 0;
        if (id == 0x40) xf_[0x19] = 0;
        if (id != 0x50 && id != 0x60 && !(id >= 0x70 && id <= 0x97 && !(id & 8)) &&
            (id & 0xF0) != 0xB0) return true;
        if (cp_seen_[id] && cp_[id] == value) return false;
        cp_[id] = value;
        cp_seen_[id] = true;
        return true;
    }

    bool WriteXf(uint16_t address, std::span<const uint8_t> words) {
        // Indexed loads can replace matrix and light memory inside a
        // display list. Only track registers, which are direct loads.
        if (address < 0x1000 || address >= 0x1000 + xf_.size()) return true;
        bool emit = false;
        for (size_t i = 0; i < words.size() / 4; ++i) {
            const auto reg = address - 0x1000 + i;
            if (reg >= xf_.size()) return true;
            // A viewport write always takes effect. Projection can be
            // overridden by a host command. Preserve these block writes.
            if (reg >= 0x1A && reg <= 0x26) {
                emit = true;
                continue;
            }
            uint32_t bits;
            std::memcpy(&bits, words.data() + 4 * i, 4);
            const uint64_t entry = (uint64_t{1} << 32) | bits;
            emit |= xf_[reg] != entry;
            xf_[reg] = entry;
        }
        return emit;
    }

private:
    std::array<uint32_t, 256> bp_{}, cp_{};
    std::array<bool, 256> bp_seen_{}, cp_seen_{};
    std::array<uint64_t, 0x58> xf_{};
    uint32_t mask_ = 0xFFFFFF;
};

} // namespace sportscompiled::renderer
