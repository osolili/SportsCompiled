#include "tennis/intercept.h"

#include "guest_abi/guest_abi.h"
#include "tennis/distance.h"
#include "tennis/player_ball.h"

namespace sportscompiled::tennis {
namespace {

using MemoryInline::FlatRead32;
using MemoryInline::FlatReadFloat32;

double RunDistance(CpuContext* cpu, uint32_t movement, uint32_t prediction) {
    const double dx = PpcForceSingleValueInline(FlatReadFloat32(prediction) - FlatReadFloat32(movement + 8));
    const double dz = PpcForceSingleValueInline(FlatReadFloat32(prediction + 8) - FlatReadFloat32(movement + 16));
    cpu->fpr[2].d = dx;
    double squared;
    return CourtDistance(cpu, dx, dz, squared);
}

} // namespace

void SelectIntercept(CpuContext* cpu) {
    const auto movement = cpu->gpr[3];
    const auto player = FlatRead32(movement + 4);
    const auto context = FlatRead32(cpu->gpr[13] - 23576);
    const auto manager = FlatRead32(context + 0x24);
    const auto formation = FlatRead32(manager + 0x1A0);
    const auto slot = FlatRead32(player + 0x40);
    const auto front = FlatRead32(formation + 0x18 + 4 * slot) & 2u;

    cpu->gpr[0] = cpu->lr;
    cpu->gpr[3] = front;
    cpu->gpr[4] = context;
    SetCRResident(cpu->cr, cpu->xer, 0, front ? 0 : 1, 0);
    if (!front) return; // Preserve the back player's existing target.

    const auto first = movement + kFirstPrediction;
    const auto forced = FlatRead32(movement + kForceFirstPrediction);
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(forced), 0);
    if (forced) {
        MemoryInline::FlatWrite32(movement + kChosenPrediction, first);
        return;
    }

    cpu->gpr[3] = player;
    InvokeDirectCpu<kPlayerBall>(cpu);
    cpu->gpr[0] = cpu->lr;
    const auto ball = cpu->gpr[3];
    const auto elapsed = ball ? static_cast<int32_t>(FlatRead32(ball + 0x1D0)) : 0;
    const auto speed = FlatReadFloat32(cpu->gpr[2] - 22144); // 0.25 court units per tick
    const auto last = movement + kLastFrontPrediction;
    auto target = first;
    for (; target >= last; target -= kPredictionStride) {
        cpu->gpr[3] = target;
        cpu->fpr[0].d = FlatReadFloat32(target + 12);
        cpu->fpr[1].d = static_cast<float>(elapsed);
        const auto remaining = PpcForceSingleValueInline(cpu->fpr[0].d - cpu->fpr[1].d);
        if (remaining <= 0) continue;
        cpu->fpr[1].d = RunDistance(cpu, movement, target);
        cpu->fpr[0].d = PpcFmulsSingleMultiplierInline(speed, remaining);
        if (cpu->fpr[0].d > cpu->fpr[1].d) break;
    }
    SetCRResident(cpu->cr, cpu->xer, 0, target, last);
    // Even when no sample is reachable the player still moves toward the last.
    MemoryInline::FlatWrite32(movement + kChosenPrediction, target < last ? last : target);
}

} // namespace sportscompiled::tennis
