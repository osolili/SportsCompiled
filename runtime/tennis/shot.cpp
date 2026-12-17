#include "tennis/shot.h"

#include "guest_abi/guest_abi.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace sportscompiled::tennis {
namespace {

using MemoryInline::FlatRead32;
using MemoryInline::FlatReadFloat32;
using MemoryInline::FlatWrite32;
using MemoryInline::FlatWriteFloat32KnownSingle;

constexpr uint32_t kCosIndex = 0x8002F904;
constexpr uint32_t kSinIndex = 0x8002F898;
constexpr uint32_t kNormalize = 0x801BE1A8;
constexpr uint32_t kCrossProduct = 0x800E85BC;
constexpr uint32_t kSkillStride = 56;

double Round(double value) { return PpcForceSingleValueInline(value); }

struct Speed {
    float horizontal;
    float vertical;
};

float Blend(float low, float high, float weight) {
    // The game rounds the difference first, then performs one fused step.
    return static_cast<float>(PPC_Fmadds(weight, high - low, low));
}

Speed Blend(Speed low, Speed high, float weight) {
    return {Blend(low.horizontal, high.horizontal, weight),
            Blend(low.vertical, high.vertical, weight)};
}

void ApplySkill(CpuContext* cpu, bool human) {
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto player = r[3];
    const double one = FlatReadFloat32(r[2] - 21724);
    const double level = human ? one : f[1].d;
    // Three records, centered on the setting used by a human player.
    // Round the contribution of the higher record before the fused add.
    const auto upper = level >= one ? Round(level - one) : level;
    const auto lower = Round(one - upper);
    if (level >= one) r[4] = kSkillTable;
    r[6] = kSkillTable + (level >= one ? kSkillStride : 0);
    r[5] = r[6] + kSkillStride;
    const auto contribution = [&](unsigned offset) {
        return PpcFmulsInline(FlatReadFloat32(r[5] + offset), upper);
    };
    const auto value = [&](unsigned offset) {
        return PPC_Fmadds(FlatReadFloat32(r[6] + offset), lower, contribution(offset));
    };

    r[0] = human ? 1 : FlatRead32(player + 48);
    const bool computer = !r[0];
    if (computer) {
        const auto scene = FlatRead32(r[13] - 23576);
        const auto manager = FlatRead32(scene + 36);
        r[4] = FlatRead32(manager + 416) + 4 * FlatRead32(player + 64);
        r[0] = FlatRead32(r[4] + 24) & 2;
    }
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(r[0]), 0);
    // The CPU net player has a narrower lift range than the baseline.
    const unsigned lift = computer && r[0] ? 40 : 20;
    MemoryInline::FlatWriteFloat32(player + 132, level);
    for (unsigned offset : {4u, 8u, 12u, 16u})
        FlatWriteFloat32KnownSingle(player + 132 + offset, value(offset));
    FlatWriteFloat32KnownSingle(player + 152, value(lift));
    FlatWriteFloat32KnownSingle(player + 156, value(lift + 4));
    for (unsigned offset : {28u, 32u, 36u, 48u, 52u})
        FlatWriteFloat32KnownSingle(player + 132 + offset, value(offset));

    f[0].d = value(52);
    f[1].d = FlatReadFloat32(r[6] + 52);
    f[2].d = contribution(52);
    f[3].d = FlatReadFloat32(r[5] + 52);
    f[4].d = value(48);
    for (unsigned i = 0; i < 3; ++i) {
        f[9 - 2 * i].d = value(28 + 4 * i);
        f[10 - 2 * i].d = contribution(28 + 4 * i);
    }
}

} // namespace

void SetPlayerSkill(CpuContext* cpu) { ApplySkill(cpu, false); }
void SetHumanSkill(CpuContext* cpu) { ApplySkill(cpu, true); }

bool HasHumanSkill(uint32_t player) {
    // Offsets 40 and 44 hold an alternate lift range for CPU net players.
    for (unsigned offset : {0u, 4u, 8u, 12u, 16u, 20u, 24u, 28u, 32u, 36u, 48u, 52u})
        if (FlatRead32(player + 132 + offset) != FlatRead32(kSkillTable + kSkillStride + offset)) return false;
    return true;
}

void ReturnDirection(CpuContext* cpu) {
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto output = r[4], contact = r[6], constants = r[2];
    const bool reverse = r[5] == 0;
    const double face = f[1].d, tilt = f[2].d;
    const auto lr = cpu->lr;
    FlatWrite32(r[1] - 64, r[1]);
    r[1] -= 64;
    FlatWrite32(r[1] + 68, lr);

    // The game uses interpolated sine and cosine tables with 256 units
    // per turn. Keep the same rounding near a flat or reversed racket.
    const auto angle_scale = FlatReadFloat32(constants - 21960);
    const auto angle = PpcFmulsInline(angle_scale, face);
    const bool flipped = tilt < FlatReadFloat32(constants - 21968) ||
                         tilt > FlatReadFloat32(constants - 21964);
    const double zero = FlatReadFloat32(constants - 21984);
    const double one = FlatReadFloat32(constants - 21972);
    FlatWriteFloat32KnownSingle(output + 4, zero);
    f[1].d = angle;
    InvokeDirectCpu<kCosIndex>(cpu);
    const auto across = reverse != flipped ? -f[1].d : f[1].d;
    FlatWriteFloat32KnownSingle(output, across);
    f[1].d = angle;
    InvokeDirectCpu<kSinIndex>(cpu);
    const auto along = reverse ? -f[1].d : f[1].d;

    // Deeper contact and a raised racket pull the aim toward the net.
    // The bias saturates before normalizing the horizontal direction.
    const auto base = FlatReadFloat32(constants - 21952);
    double bias = Round(std::abs(FlatReadFloat32(contact + 8)) / double(FlatReadFloat32(constants - 21956)));
    const double raised = reverse ? tilt : -tilt;
    if (raised > zero) {
        f[1].d = PpcFmulsInline(angle_scale, raised);
        InvokeDirectCpu<kCosIndex>(cpu);
        bias = PPC_Fmadds(base, Round(one - f[1].d), bias);
    }
    f[2].d = FlatReadFloat32(constants - 21948);
    f[1].d = PPC_Fmadds(f[2].d, std::clamp(bias, zero, one), base);
    f[0].d = Round(along - f[1].d);
    FlatWriteFloat32KnownSingle(output + 8, f[0].d);
    r[3] = r[4] = output;
    cpu->lr = 0x80219AB4;
    InvokeDirectCpu<kNormalize>(cpu);
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(r[3]), 0);
    if (!r[3]) {
        f[1].d = zero;
        f[0].d = FlatReadFloat32(constants - 21944);
        FlatWriteFloat32KnownSingle(output, zero);
        FlatWriteFloat32KnownSingle(output + 4, zero);
        FlatWriteFloat32KnownSingle(output + 8, f[0].d);
    }
    r[1] += 64;
    cpu->lr = r[0] = lr;
}

void LaunchReturn(CpuContext* cpu) {
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto constants = r[2], input = r[3], ball = r[4], direction = r[5];
    const auto player = FlatRead32(input + 4);
    const auto lr = cpu->lr;
    FlatWrite32(r[1] - 48, r[1]);
    r[1] -= 48;
    FlatWrite32(r[1] + 52, lr);

    // Translate controller power and lift into this player's ranges.
    // Depth can extrapolate beyond the last speed table entry on a lob.
    const double zero = FlatReadFloat32(constants - 21984);
    const double one = FlatReadFloat32(constants - 21972);
    const double depth = Round(std::abs(double(FlatReadFloat32(ball + 16))) - FlatReadFloat32(constants - 21992));
    const double height = Round(double(FlatReadFloat32(ball + 12)) / FlatReadFloat32(constants - 21976));
    const double reach = std::clamp(Round(depth / FlatReadFloat32(constants - 21988)), zero,
                                    double(FlatReadFloat32(constants - 21980)));
    const double power_high = FlatReadFloat32(player + 144), power_low = FlatReadFloat32(player + 148);
    const double lift_high = FlatReadFloat32(player + 152), lift_low = FlatReadFloat32(player + 156);
    f[3].d = PPC_Fmadds(f[1].d, Round(power_high - power_low), power_low);
    f[2].d = PPC_Fmadds(f[2].d, Round(lift_high - lift_low), lift_low);
    f[4].d = std::clamp(height, zero, one);
    f[1].d = reach;
    cpu->lr = 0x80219900;
    ReturnVelocity(cpu);
    const auto horizontal = std::bit_cast<float>(r[3]);
    FlatWrite32(r[1] + 8, r[3]);
    FlatWrite32(r[1] + 12, r[4]);

    // Opposite ends of the court invert both horizontal axes. Look up
    // the actor's side, independent of their controller number or role.
    r[6] = FlatRead32(r[13] - 23576);
    const auto sides = FlatRead32(FlatRead32(r[6] + 36) + 416);
    const bool far = FlatRead32(sides + 24 + 4 * FlatRead32(player + 64)) & 1;
    const auto x = PpcFmulsSingleMultiplierInline(FlatReadFloat32(direction), horizontal);
    const auto z = PpcFmulsSingleMultiplierInline(FlatReadFloat32(direction + 8), horizontal);
    const auto velocity = r[1] + 16;
    FlatWriteFloat32KnownSingle(velocity, far ? -x : x);
    FlatWrite32(velocity + 4, r[4]);
    FlatWriteFloat32KnownSingle(velocity + 8, far ? -z : z);
    r[3] = ball;
    r[4] = velocity;
    r[5] = player;
    f[3].d = horizontal;
    cpu->lr = 0x8021994C;
    SetBallVelocity(cpu);
    f[5].d = lift_low;
    f[6].d = power_low;
    f[7].d = power_high;
    f[8].d = reach;
    r[1] += 48;
    cpu->lr = r[0] = lr;
}

void SetBallVelocity(CpuContext* cpu) {
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto constants = r[2], ball = r[3], velocity = r[4], hitter = r[5];
    FlatWrite32(r[1] - 16, r[1]);
    FlatWrite32(r[1] + 4, cpu->lr);
    FlatWrite32(r[1] - 4, r[31]);
    const auto x = FlatReadFloat32(velocity);
    const auto y = FlatReadFloat32(velocity + 4);
    const auto z = FlatReadFloat32(velocity + 8);
    r[3] = ball + 440;
    MemoryInline::FlatWriteFloat32(r[3], x);
    MemoryInline::FlatWriteFloat32(r[3] + 4, y);
    MemoryInline::FlatWriteFloat32(r[3] + 8, z);
    FlatWrite32(ball + 460, 0);
    FlatWrite32(ball + 476, hitter);
    FlatWrite32(ball + 464, 0);

    // The magnitude uses (x² + z²) + y² in paired single precision.
    // Preserve the game's reciprocal-square-root refinement and rounding
    // near both limits of the speed-dependent scale.
    const auto xy = PPC_PsqLGqrInline<0, 0>(cpu, cpu->gqr[0], r[3]);
    const auto xy2 = PPC_PsMulInline(xy, xy);
    const auto zz = PPC_PsFromScalarInline(FlatReadFloat32(r[3] + 8));
    const auto xz2 = PPC_PsMaddInline(zz, zz, xy2);
    const auto squared = PPC_PsToScalarInline(PPC_PsSum0Inline(xz2, xy2, xy2));
    f[4].d = FlatReadFloat32(constants - 26664);
    double speed = squared;
    if (squared != 0) {
        const auto estimate = PPC_Frsqrte(squared);
        f[3].d = FlatReadFloat32(constants - 26660);
        const auto correction = PPC_Fnmsubs(PpcFmulsInline(estimate, estimate), squared, f[3].d);
        const auto inverse = PpcFmulsKnownSingleInline(correction, PpcFmulsSingleMultiplierInline(estimate, f[4].d));
        speed = PpcFmulsSingleMultiplierInline(squared, inverse);
    }
    f[2].d = FlatReadFloat32(constants - 21376);
    f[1].d = Round(speed / f[2].d);
    const auto upper = FlatReadFloat32(constants - 21512);
    const auto lower = FlatReadFloat32(constants - 21516);
    f[0].d = f[1].d > upper ? upper : lower;
    FlatWriteFloat32KnownSingle(ball + 472, std::clamp(f[1].d, double(lower), double(upper)));

    const auto phase = FlatRead32(ball + 452);
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(phase), 4);
    if (phase != 4) FlatWrite32(ball + 452, 3);
    FlatWrite32(ball + 456, FlatRead32(ball + 456) & ~4u);
    r[0] = cpu->lr;
}

void SetBallSpin(CpuContext* cpu) {
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto ball = r[3], constants = r[2], lr = cpu->lr;
    const double spin = f[1].d;
    FlatWrite32(r[1] - 64, r[1]);
    r[1] -= 64;
    FlatWrite32(r[1] + 68, lr);
    const auto flight = r[1] + 8, axis = r[1] + 20;
    const auto normalize = [&](uint32_t out, uint32_t in, uint32_t next) {
        r[3] = out;
        r[4] = in;
        cpu->lr = next;
        InvokeDirectCpu<kNormalize>(cpu);
        SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(r[3]), 0);
        return r[3] != 0;
    };

    // A stationary ball or a flight parallel to the reference direction
    // has no transverse axis. In either case the original leaves spin alone.
    if (normalize(flight, ball + 440, 0x8022331C)) {
        r[3] = kSpinReference;
        r[4] = r[5] = flight;
        InvokeDirectCpu<kCrossProduct>(cpu);
        if (normalize(axis, flight, 0x80223344)) {
            const double zero = FlatReadFloat32(constants - 21516);
            f[2].d = zero;
            SetCRFloatResident(cpu->cr, 0, zero, spin);
            double curve = zero;
            if (spin > zero) {
                SetCRFloatResident(cpu->cr, 0, spin, zero);
                f[1].d = FlatReadFloat32(constants - 21456);
                f[0].d = FlatReadFloat32(constants - 21460);
                f[2].d = PPC_Fmadds(f[1].d, spin, f[0].d);
            } else if (spin != zero) {
                // The negative branch also assigns a signed deviation.
                const auto side = FlatRead32(ball + 492);
                SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(side), 0);
                f[1].d = FlatReadFloat32(constants - 21460);
                f[0].d = FlatReadFloat32(constants - 21452);
                f[2].d = PPC_Fmadds(f[1].d, spin, f[0].d);
                curve = side ? spin : -spin;
            }
            MemoryInline::FlatWriteFloat32(ball + 536, curve);
            const auto scale = PPC_PsFromScalarInline(f[2].d);
            const auto xy = PPC_PsqLStackInline<0, 0>(cpu, axis);
            const auto z = PPC_PsqLStackInline<1, 0>(cpu, axis + 8);
            PpcSetPairedFprInline(f[0], PPC_PsMuls0Inline(xy, scale));
            PPC_PsqStGqrInline<0, 0>(cpu, cpu->gqr[0], ball + 524, f[0].d);
            PpcSetPairedFprInline(f[0], PPC_PsMuls0Inline(z, scale));
            PPC_PsqStGqrInline<1, 0>(cpu, cpu->gqr[0], ball + 532, f[0].d);
        }
    }
    r[1] += 64;
    cpu->lr = r[0] = lr;
}

void ReturnVelocity(CpuContext* cpu) {
    // Each of the four axes has a low, middle and high entry. A very deep
    // return can go beyond 1.0, extrapolating along the last depth segment.
    auto& f = cpu->fpr;
    const std::array<float, 4> inputs{static_cast<float>(f[1].d), static_cast<float>(f[2].d),
                                      static_cast<float>(f[3].d), static_cast<float>(f[4].d)};
    constexpr std::array<uint32_t, 4> stride{216, 72, 24, 8};
    uint32_t first = kReturnTable;
    std::array<float, 4> weight;
    for (unsigned i = 0; i < inputs.size(); ++i) {
        const bool upper = inputs[i] > 0.5f;
        if (upper) first += stride[i];
        weight[i] = (inputs[i] - (upper ? 0.5f : 0.f)) * 2;
    }

    std::array<Speed, 16> corners;
    for (unsigned i = 0; i < corners.size(); ++i) {
        auto address = first;
        for (unsigned axis = 0; axis < inputs.size(); ++axis) {
            if (i & (8 >> axis)) address += stride[axis];
        }
        corners[i] = {static_cast<float>(MemoryInline::FlatReadFloat32(address)),
                      static_cast<float>(MemoryInline::FlatReadFloat32(address + 4))};
    }
    // Interpolate height first, then power, lift and finally depth.
    unsigned count = corners.size();
    for (unsigned axis = 3; axis > 0; --axis) {
        count /= 2;
        for (unsigned i = 0; i < count; ++i)
            corners[i] = Blend(corners[i * 2], corners[i * 2 + 1], weight[axis]);
    }
    const auto speed = Blend(corners[0], corners[1], weight[0]);
    auto& r = cpu->gpr;
    r[3] = std::bit_cast<uint32_t>(speed.horizontal);
    r[4] = std::bit_cast<uint32_t>(speed.vertical);

    // Match the translated routine's scratch registers without writing
    // temporary interpolation data to the guest stack.
    r[0] = cpu->lr;
    r[5] = r[10] = r[1] - 168;
    r[6] = r[7] = r[8] = r[9] = ~0u;
    r[11] = r[1];
    r[12] = r[1] - 232;
    f[0].d = speed.vertical;
    f[1].d = corners[0].vertical;
    f[2].d = speed.horizontal;
    f[3].d = weight[0];
    f[4].d = corners[0].horizontal;
    cpu->xer &= ~0x20000000u;
    SetCRResident(cpu->cr, cpu->xer, 0, -1, 0);
}

} // namespace sportscompiled::tennis
