#include "hle/frustum.h"

#include "guest_abi/guest_abi.h"

#include <array>
#include <bit>
#include <cmath>

extern "C" void func_801BE574(CpuContext*);

namespace sportscompiled::hle {
namespace {

// Each argument is a widened binary32. A hardware single FMA rounds
// their exact sum once. Use the guest helper at the underflow boundary
// and for special values to preserve its flush and NaN rules.
inline double DotTerm(double a, double b, double c) {
    const auto v = std::fma(static_cast<float>(a), static_cast<float>(b), static_cast<float>(c));
    const auto bits = std::bit_cast<uint32_t>(v) & 0x7FFFFFFFu;
    if ((bits && bits <= 0x00800000u) || bits >= 0x7F800000u) [[unlikely]]
        return PPC_Fmadds(a, b, c);
    return v;
}

} // namespace

void NextOutsidePlane(CpuContext* cpu) {
    using namespace MemoryInline;
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto camera = r[3], normal = r[4], distance = r[5];
    const auto constants = r[2] - 24552;
    auto stage = FlatRead32(camera + 72);
    // The guest writes a candidate normal during each test. Keep that
    // ordering when the output overlaps the inputs, or after exhaustion.
    const auto overlaps = [normal](uint32_t base, uint32_t length) {
        return ((normal - base) & 0x1FFFFFFFu) < length || ((base - normal) & 0x1FFFFFFFu) < 12;
    };
    if (stage >= 3 || (normal && (overlaps(camera, 76) || overlaps(constants, 12)))) [[unlikely]]
        return func_801BE574(cpu);

    const auto z = FlatReadFloat32(camera + 64), radius = FlatReadFloat32(camera + 68);
    const auto zero = FlatReadFloat32(constants);
    const auto finish = [&](unsigned plane) {
        // Each opposite pair advances the cursor once, even on a miss.
        r[0] = stage + 1;
        r[6] = stage;
        FlatWrite32(camera + 72, stage + 1);
        r[3] = plane;
        if (plane) {
            SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(distance), 0);
            if (distance) FlatWriteFloat32(distance, f[5].d);
        } else {
            SetCRFloatResident(cpu->cr, 0, f[5].d, zero);
        }
    };

    if (!stage) {
        // Near and far use the signed Z distance directly.
        for (unsigned plane : {1u, 2u}) {
            const auto depth = plane == 1 ? PpcFaddsKnownSingleInline(FlatReadFloat32(camera), z)
                                          : PpcFsubsKnownSingleInline(-FlatReadFloat32(camera + 4), z);
            const auto gap = PpcFsubsKnownSingleInline(depth, radius);
            if (gap > zero) {
                f[0].d = normal ? FlatReadFloat32(constants + plane * 4) : depth;
                f[1].d = zero;
                f[2].d = radius;
                f[3].d = z;
                f[5].d = gap;
                if (normal) {
                    FlatWriteFloat32(normal, zero);
                    FlatWriteFloat32(normal + 4, zero);
                    FlatWriteFloat32(normal + 8, f[0].d);
                }
                return finish(plane);
            }
        }
        ++stage;
    }

    // Normals are stored in a different order from the plane pairs.
    struct Plane { unsigned offset, id; };
    constexpr std::array<Plane, 4> sides{{{8, 6}, {32, 5}, {20, 3}, {44, 4}}};
    const auto x = FlatReadFloat32(camera + 56), y = FlatReadFloat32(camera + 60);
    for (unsigned i = 2 * (stage - 1); i < sides.size(); ++i) {
        const auto at = camera + sides[i].offset;
        const auto nx = FlatReadFloat32(at), ny = FlatReadFloat32(at + 4), nz = FlatReadFloat32(at + 8);
        const auto xy = DotTerm(x, nx, PpcFmulsKnownSingleInline(y, ny));
        const auto dot = DotTerm(z, nz, xy);
        const auto gap = PpcFsubsKnownSingleInline(dot, radius);
        if (gap > zero || i == sides.size() - 1) {
            stage = 1 + i / 2;
            f[0].d = zero;
            f[1].d = dot;
            f[2].d = z;
            f[3].d = xy;
            f[4].d = nx;
            f[5].d = gap;
            if (normal) {
                FlatWriteFloat32(normal, nx);
                FlatWriteFloat32(normal + 4, ny);
                FlatWriteFloat32(normal + 8, nz);
            }
            return finish(gap > zero ? sides[i].id : 0);
        }
    }
}

} // namespace sportscompiled::hle
