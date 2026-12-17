#include "hle/affine.h"

#include "guest_abi/guest_abi.h"

#include <array>
#include <bit>

extern "C" void func_800E7658(CpuContext*);
extern "C" void func_800E7724(CpuContext*);
extern "C" void func_800E8260(CpuContext*);

namespace sportscompiled::hle {
namespace {

// Three rows of four floats. Each double holds the bits of a pair of
// single-precision values in guest register order.
using Matrix = std::array<double, 6>;
constexpr uint32_t kBytes = 48;

inline Matrix ReadMatrix(const uint8_t* src) {
    Matrix out;
    for (unsigned i = 0; i < out.size(); ++i)
        out[i] = PpcLoadPairPsqFloatFromHostInline(src + i * 8);
    return out;
}

template<bool Array>
inline Matrix Multiply(const Matrix& a, const Matrix& b, double last_pair) {
    Matrix out;
    for (unsigned i = 0; i < 6; i += 2) {
        for (unsigned j = 0; j < 2; ++j) {
            const double x = PPC_PsMuls0Inline(b[j], a[i]);
            const double xy = PPC_PsMadds1Inline(b[2 + j], a[i], x);
            out[i + j] = PPC_PsMadds0Inline(b[4 + j], a[i + 1], xy);
        }
        // Only the last pair gets a fourth operation. Adding even zero
        // to the first pair can change the sign of a zero result.
        out[i + 1] = Array ? PPC_PsMaddInline(last_pair, a[i + 1], out[i + 1])
                           : PPC_PsMadds1Inline(last_pair, a[i + 1], out[i + 1]);
    }
    return out;
}

#if defined(__aarch64__)
// Keep both pairs of a row in one NEON register. The guest pairs are
// big-endian with the first value in the high half (lanes y,x,w,z).
using Rows = std::array<float32x4_t, 3>;

template<bool Array>
bool MultiplyRows(const Matrix& a, const uint8_t* right, double last_pair,
                  uint8_t* dst, Matrix& b, Matrix& out) {
    const auto lhs = std::bit_cast<Rows>(a);
    Rows rhs, result;
    for (unsigned i = 0; i < 3; ++i)
        rhs[i] = vreinterpretq_f32_u8(vrev64q_u8(vld1q_u8(right + 16 * i)));
    const auto last = PpcPsToM128Inline(last_pair);
    uint32x4_t peak = vdupq_n_u32(0);
    for (unsigned i = 0; i < 3; ++i) {
        auto row = vmulq_laneq_f32(rhs[0], lhs[i], 1);
        row = vfmaq_laneq_f32(row, rhs[1], lhs[i], 0);
        row = vfmaq_laneq_f32(row, rhs[2], lhs[i], 3);
        const auto zw = vget_high_f32(lhs[i]);
        const auto high = vfma_f32(vget_high_f32(row), last, Array ? zw : vdup_lane_f32(zw, 0));
        result[i] = vcombine_f32(vget_low_f32(row), high);
        peak = vmaxq_u32(peak, vreinterpretq_u32_f32(vabsq_f32(result[i])));
    }
    // The paired helpers below also select the guest NaN payload. If
    // needed, redo this one matrix before any in-place stores take effect.
    if (vmaxvq_u32(peak) > 0x7F800000u) [[unlikely]] return false;
    b = std::bit_cast<Matrix>(rhs);
    out = std::bit_cast<Matrix>(result);
    for (unsigned i = 0; i < 3; ++i) {
        // PSQ stores flush subnormals to signed zero. Registers retain
        // the original values even when the memory representation differs.
        const auto bits = vreinterpretq_u32_f32(result[i]);
        const auto mag = vreinterpretq_u32_f32(vabsq_f32(result[i]));
        const auto tiny = vcltq_u32(mag, vdupq_n_u32(0x00800000u));
        const auto stored = vbslq_u32(tiny, vandq_u32(bits, vdupq_n_u32(0x80000000u)), bits);
        vst1q_u8(dst + 16 * i, vrev64q_u8(vreinterpretq_u8_u32(stored)));
    }
    return true;
}
#endif

template<bool Array>
void Concatenate(CpuContext* cpu) {
    auto& r = cpu->gpr;
    const uint32_t count = Array ? r[6] : 1;
    const uint32_t bytes = count * kBytes;
    const uint32_t last = Array ? r[13] - kAffineArrayPairOffset : kAffineLastPair;
    // Resolve each range once. Keep the translation for quantized accesses,
    // nonstandard mappings and overlapping arrays with interleaved loads.
    const auto* left = MemoryInline::ResolveRangeHost(r[3], 0, kBytes, true, false);
    const auto* right = MemoryInline::ResolveRangeHost(r[4], 0, bytes, true, false);
    auto* dst = MemoryInline::ResolveRangeHost(r[5], 0, bytes, false, true);
    if (cpu->gqr[0] || !left || !right || !dst ||
        (Array && (count < 2 || count > MemoryInline::kPageSize / kBytes ||
                   (r[5] != r[4] && (r[5] - r[4] < bytes || r[4] - r[5] < bytes))))) [[unlikely]] {
        return (Array ? func_800E7724 : func_800E7658)(cpu);
    }

    MemoryInline::FlatWriteRam32(r[1] - (Array ? 96 : 64), r[1]);
    const auto a = ReadMatrix(left);
    const auto last_pair = PpcLoadPairPsqFloatFastInline(last);
    Matrix b, out;
    for (unsigned i = 0; i < count; ++i) {
        // Both operands are in registers before storing an in-place result.
#if defined(__aarch64__)
        if (MultiplyRows<Array>(a, right + i * kBytes, last_pair, dst + i * kBytes, b, out)) continue;
#endif
        b = ReadMatrix(right + i * kBytes);
        out = Multiply<Array>(a, b, last_pair);
        for (unsigned j = 0; j < 6; ++j)
            PpcStorePairPsqFloatToHostInline(dst + i * kBytes + j * 8, out[j]);
    }

    // Preserve the volatile state observed by translated callers.
    r[6] = last;
    auto& f = cpu->fpr;
    for (unsigned i = 0; i < 6; ++i) {
        f[i].d = a[i];
        f[6 + i].d = b[i];
    }
    f[12].d = out[0];
    f[13].d = out[1];
    if constexpr (Array) {
        r[0] = count - 1;
        r[4] += bytes - kBytes;
        r[5] += bytes - kBytes;
        cpu->ctr = 0;
    } else {
        f[0].d = out[5];
        f[2].d = out[4];
    }
}

} // namespace

void Concat(CpuContext* cpu) { Concatenate<false>(cpu); }
void ConcatArray(CpuContext* cpu) { Concatenate<true>(cpu); }

void TransformPoint(CpuContext* cpu) {
    const auto& r = cpu->gpr;
    const auto* matrix = MemoryInline::ResolveRangeHost(r[3], 0, kBytes, true, false);
    auto* point = MemoryInline::ResolveRangeHost(r[4], 0, 12, true, false);
    auto* dst = MemoryInline::ResolveRangeHost(r[5], 0, 12, false, true);
    if (cpu->gqr[0] || !matrix || !point || !dst) [[unlikely]] return func_800E8260(cpu);

    // PSMTXMultVec uses two independent sums for each row. Keep their
    // rounding and the unused lanes of the guest's scratch registers.
    auto& f = cpu->fpr;
    f[0].d = PpcLoadPairPsqFloatFromHostInline(point);
    f[1].d = PpcLoadSinglePsqFloatResolvedInline(point, 8, r[4] + 8);
    const auto row = [&](unsigned offset, unsigned reg, double previous) {
        f[reg].d = PpcLoadPairPsqFloatFromHostInline(matrix + offset);
        f[reg + 1].d = PpcLoadPairPsqFloatFromHostInline(matrix + offset + 8);
        f[reg + 2].d = PPC_PsMulInline(f[reg].d, f[0].d);
        const auto pair = PPC_PsMaddInline(f[reg + 1].d, f[1].d, f[reg + 2].d);
        f[reg + 3].d = pair;
        f[reg + 4].d = PPC_PsSum0Inline(pair, pair, previous);
    };
    row(0, 2, PPC_PsFromScalarInline(f[6].d));
    row(16, 8, PPC_PsFromScalarInline(f[12].d));
    // The guest writes X before loading the last row. An in-place
    // destination can overlap the source point or the matrix itself.
    PpcStoreSinglePsqFloatResolvedInline(dst, 0, r[5], f[6].d);
    row(32, 2, f[6].d);
    PpcStoreSinglePsqFloatResolvedInline(dst, 4, r[5] + 4, f[12].d);
    PpcStoreSinglePsqFloatResolvedInline(dst, 8, r[5] + 8, f[6].d);
}

} // namespace sportscompiled::hle
