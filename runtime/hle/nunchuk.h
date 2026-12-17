#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace sportscompiled::hle {

// The first six extension bytes contain the stick, acceleration, C/Z
// and low accelerometer bits. Keep them together with the core sample.
class Nunchuk {
public:
    using Sample = std::array<uint8_t, 6>;
    static constexpr Sample kRest{128, 128, 128, 128, 154, 3};
    using Tables = std::array<uint8_t, 16>;

    bool attached = false;
    Sample sample = kRest;

    void ResetLink() {
        sample = kRest;
        enabled_ = false;
        tables_ = {};
    }

    void SetTables(const Tables& tables) { tables_ = tables; }

    bool Write(unsigned address, std::span<const uint8_t> bytes) {
        if (!attached || bytes.empty() || address >= 256 || bytes.size() > 256 - address) return false;
        if (address == 0xF0) enabled_ = bytes.front() == 0xAA;
        // WPAD generates the two lookup tables before uploading the key in
        // three pieces. The host already has the tables for this channel.
        return address == 0xF0 || address == 0xFB ||
               (address >= 0x40 && address + bytes.size() <= 0x50);
    }

    bool Read(unsigned address, std::span<uint8_t> bytes, const Sample& input) const {
        if (!attached || address >= 256 || bytes.size() > 256 - address) return false;
        constexpr std::array<uint8_t, 6> id{0, 0, 0xA4, 0x20, 0, 0};
        for (unsigned i = 0; i < bytes.size(); ++i) {
            const auto at = address + i;
            uint8_t value = 0;
            if (at < input.size()) value = input[at];
            if (at >= 0x20 && at < 0x40) value = Calibration()[at & 15];
            if (at >= 0xFA) value = id[at - 0xFA];
            const auto index = at & 7;
            bytes[i] = enabled_ ? static_cast<uint8_t>((value - tables_[index]) ^ tables_[8 + index]) : value;
        }
        return true;
    }

private:
    bool enabled_ = false;
    Tables tables_{};

    static constexpr auto Calibration() -> std::array<uint8_t, 16> {
        // Same 0 g and 1 g accelerometer reference as the core remote,
        // followed by max, min and centre for each stick axis.
        std::array<uint8_t, 16> bytes{128, 128, 128, 0, 154, 154, 154, 0,
                                      226, 30, 128, 226, 30, 128};
        uint8_t sum = 0x55;
        for (unsigned i = 0; i < 14; ++i) sum += bytes[i];
        bytes[14] = sum;
        bytes[15] = sum + 0x55;
        return bytes;
    }
};

// A remote reporting both IR and an extension uses the ten-byte basic
// format. Each pair of dots shares one byte of high coordinate bits.
inline std::array<uint8_t, 10> PackBasicIr(const std::array<uint8_t, 12>& ir) {
    std::array<uint8_t, 10> basic;
    for (unsigned pair = 0; pair < 2; ++pair) {
        const auto* in = ir.data() + 6 * pair;
        auto* out = basic.data() + 5 * pair;
        out[0] = in[0];
        out[1] = in[1];
        out[2] = (in[2] & 0xF0) | (in[5] >> 4);
        out[3] = in[3];
        out[4] = in[4];
    }
    return basic;
}

} // namespace sportscompiled::hle
