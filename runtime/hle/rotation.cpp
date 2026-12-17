#include "hle/rotation.h"

#include "guest_abi/guest_abi.h"

#include <array>
#include <cmath>

extern "C" void func_8002F960(CpuContext*);
extern "C" void func_8002FF94(CpuContext*);

namespace sportscompiled::hle {
namespace {

constexpr uint32_t kSinCosTable = 0x80394AE0;

struct Rotation {
    uint32_t whole, offset;
    double fraction, sin_step, cos_step, sine, cosine;
};

bool StandardIndex(const CpuContext& cpu) {
    // Unsigned halfword, no scale, and the game's normal wrap interval.
    return cpu.gqr[3] == 0x00050005 && MemoryInline::FlatReadFloat32(cpu.gpr[2] - 31576) == 65536.;
}

bool InRange(double angle) {
    return std::fabs(static_cast<float>(angle)) < 65536.f;
}

Rotation Interpolate(double angle, double zero) {
    using namespace MemoryInline;
    const auto magnitude = std::fabs(angle);
    // The paired store converts to single precision before it quantizes.
    const auto whole = static_cast<uint32_t>(static_cast<float>(magnitude));
    const auto offset = (whole & 255) * 16;
    const auto fraction = PpcForceSingleValueInline(magnitude - whole);
    const auto sin_step = PpcFmulsSingleMultiplierInline(fraction, FlatReadFloat32(kSinCosTable + offset + 8));
    const auto cos_step = PpcFmulsSingleMultiplierInline(fraction, FlatReadFloat32(kSinCosTable + offset + 12));
    const auto sine = PpcForceSingleValueInline(FlatReadFloat32(kSinCosTable + offset) + sin_step);
    const auto cosine = PpcForceSingleValueInline(FlatReadFloat32(kSinCosTable + offset + 4) + cos_step);
    return {whole, offset, fraction, sin_step, cos_step, angle < zero ? -sine : sine, cosine};
}

void SaveIndex(CpuContext* cpu, uint32_t sp, const Rotation& result) {
    using namespace MemoryInline;
    FlatWriteRam32(sp - 16, sp);
    FlatWriteRam16(sp - 4, result.whole);
    FlatWriteRam16(sp - 8, result.whole);
    cpu->gpr[5] = kSinCosTable + result.offset;
    cpu->gpr[6] = kSinCosTable;
}

} // namespace

void SinCosIndex(CpuContext* cpu) {
    using namespace MemoryInline;
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    if (!StandardIndex(*cpu) || !InRange(f[1].d)) [[unlikely]] return func_8002F960(cpu);
    const auto zero = FlatReadFloat32(r[2] - 31572);
    const auto result = Interpolate(f[1].d, zero);
    SetCRFloatResident(cpu->cr, 0, f[1].d, zero);
    SaveIndex(cpu, r[1], result);
    FlatWriteFloat32KnownSingle(r[3], result.sine);
    FlatWriteFloat32KnownSingle(r[4], result.cosine);
    r[0] = result.offset;
    f[0].d = result.cosine;
    f[1].d = result.cos_step;
    f[2].d = result.sine;
    f[3].d = result.sin_step;
    f[4].d = result.fraction;
}

void RotateXYZ(CpuContext* cpu) {
    using namespace MemoryInline;
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto dst = r[3], stack = r[1] - 80;
    // The translation reads back the saved angles while writing the matrix.
    // Keep that order if the caller passed an alias of the stack frame.
    if (!StandardIndex(*cpu) || cpu->gqr[0] || !InRange(f[1].d) || !InRange(f[2].d) ||
        !InRange(f[3].d) || ((dst - stack) & 0x1FFFFFFFu) < 88 ||
        ((stack - dst) & 0x1FFFFFFFu) < 48) [[unlikely]]
        return func_8002FF94(cpu);

    const auto zero = FlatReadFloat32(r[2] - 31572);
    const auto x = Interpolate(f[1].d, zero);
    const auto y = Interpolate(f[2].d, zero);
    const auto z = Interpolate(f[3].d, zero);
    SetCRFloatResident(cpu->cr, 0, f[3].d, zero);
    // Only the last of the three sine/cosine calls leaves stack scratch.
    SaveIndex(cpu, stack, z);
    FlatWriteRam32(stack, r[1]);
    FlatWriteRam32(stack + 84, cpu->lr);
    FlatWriteRam32(stack + 44, r[31]);
    FlatWriteRamFloat64(stack + 64, f[31].d);
    FlatWriteRamFloat64(stack + 48, f[30].d);
    PPC_PsqStStackInline<0u, 0u>(cpu, stack + 72, PPC_PsFromScalarInline(f[31].d));
    PPC_PsqStStackInline<0u, 0u>(cpu, stack + 56, PPC_PsFromScalarInline(f[30].d));
    FlatWriteRamFloat32KnownSingle(stack + 28, x.sine);
    FlatWriteRamFloat32KnownSingle(stack + 24, x.cosine);
    FlatWriteRamFloat32KnownSingle(stack + 20, y.sine);
    FlatWriteRamFloat32KnownSingle(stack + 16, y.cosine);
    FlatWriteRamFloat32KnownSingle(stack + 12, z.sine);
    FlatWriteRamFloat32KnownSingle(stack + 8, z.cosine);

    // The game rounds each product separately, including the four
    // intermediates shared by two different matrix elements.
    const auto mul = PpcFmulsKnownSingleInline;
    const auto sxcz = mul(x.sine, z.cosine), cxsz = mul(x.cosine, z.sine);
    const auto cxcz = mul(x.cosine, z.cosine), sxsz = mul(x.sine, z.sine);
    const auto pad = FlatReadFloat32(r[2] - 31536);
    const std::array<double, 12> matrix{
        mul(z.cosine, y.cosine), PpcFsubsKnownSingleInline(mul(sxcz, y.sine), cxsz),
        PpcFaddsKnownSingleInline(sxsz, mul(cxcz, y.sine)), pad,
        mul(z.sine, y.cosine), PpcFaddsKnownSingleInline(cxcz, mul(sxsz, y.sine)),
        PpcFsubsKnownSingleInline(mul(cxsz, y.sine), sxcz), pad,
        -y.sine, mul(y.cosine, x.sine), mul(y.cosine, x.cosine), pad,
    };
    for (unsigned i = 0; i < matrix.size(); ++i) FlatWriteFloat32KnownSingle(dst + 4 * i, matrix[i]);

    r[0] = cpu->lr;
    r[4] = stack + 8;
    f[0].d = pad;
    f[1].d = matrix[5];
    f[2].d = sxsz;
    f[3].d = z.sine;
    f[4].d = x.sine;
    f[5].d = cxcz;
}

} // namespace sportscompiled::hle
