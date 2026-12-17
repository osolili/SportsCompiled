#pragma once

#include "guest_abi/guest_abi.h"

namespace sportscompiled::tennis {

// RSPE01 estimates horizontal distance with one reciprocal square root
// refinement. Preserve its rounding at reach and minimum-speed boundaries.
inline double CourtDistance(CpuContext* cpu, double dx, double dz, double& squared) {
    squared = PPC_Fmadds(dx, dx, PpcFmulsKnownSingleInline(dz, dz));
    if (squared <= 0) return 0;
    auto& f = cpu->fpr;
    const double estimate = PPC_Frsqrte(squared);
    f[2].d = MemoryInline::FlatReadFloat32(cpu->gpr[2] - 31588); // 0.5
    f[3].d = MemoryInline::FlatReadFloat32(cpu->gpr[2] - 31584); // 3
    f[4].d = PPC_Fnmsubs(PpcFmulsInline(estimate, estimate), squared, f[3].d);
    const double inverse = PpcFmulsKnownSingleInline(f[4].d, PpcFmulsSingleMultiplierInline(estimate, f[2].d));
    return PpcFmulsKnownSingleInline(squared, inverse);
}

} // namespace sportscompiled::tennis
