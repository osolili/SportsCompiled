#include "hle/square_root.h"

#include "guest_abi/guest_abi.h"

#include <bit>
#include <cmath>

extern "C" void func_800C0E84(CpuContext*);

namespace sportscompiled::hle {

void SquareRoot(CpuContext* cpu) {
    const double input = cpu->fpr[1].d;
    const auto bits = std::bit_cast<uint64_t>(input);
    const auto exponent = static_cast<uint32_t>(bits >> 52);
    // Preserve the game's subnormal normalization, signed zero, NaNs and
    // domain-error handling. The sign bit is part of the unsigned test.
    if (exponent - 1u >= 2046u) return func_800C0E84(cpu);

    constexpr uint64_t hidden = uint64_t{1} << 52;
    const double output = std::sqrt(input);
    const auto result = std::bit_cast<uint64_t>(output);
    const auto power = exponent - 1023u;
    // The integer loop builds 53 significand bits plus one rounding bit.
    // Reconstruct its live scratch values from the hardware result. At
    // that scale the rounded answer differs by less than one unit. The
    // exact remainder fits in 56 bits, so unsigned arithmetic modulo 2^64
    // cancels the common high words of the radicand and the square.
    const auto radicand = (hidden | (bits & (hidden - 1))) << (54 + (power & 1));
    const auto rounded = (hidden | (result & (hidden - 1))) << 1;
    const auto residual = radicand - rounded * rounded;
    const auto root = rounded - (residual >> 63);
    const auto remainder = radicand - root * root;

    auto& r = cpu->gpr;
    MemoryInline::FlatWriteRam32(r[1] - 32, r[1]);
    MemoryInline::FlatWriteRamFloat64(r[1] - 24, input);
    MemoryInline::FlatWriteRamFloat64(r[1] - 16, output);
    r[0] = (power >> 1) << 20;
    r[3] = exponent;
    r[4] = result >> 32;
    r[5] = static_cast<uint32_t>(result);
    r[6] = remainder >> 31;
    r[7] = 0;
    r[8] = (static_cast<uint32_t>(root * 2) & ~3u) | 1u;
    r[9] = static_cast<uint32_t>(root * 2);
    r[10] = static_cast<uint32_t>(rounded);
    r[11] = root >> 31;
    r[12] = rounded >> 32;
    cpu->xer &= ~0x20000000u; // srawi of a positive high word clears CA
    SetCRResident(cpu->cr, cpu->xer, 1, static_cast<int32_t>(bits >> 32), 0);
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(r[12] & 1), 1);
    if (remainder) cpu->fpr[0].d = MemoryInline::FlatReadFloat64(r[2] - 27232);
    cpu->fpr[1].d = output;
}

} // namespace sportscompiled::hle
