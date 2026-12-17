#include "tennis/movement.h"

#include "tennis/distance.h"
#include "tennis/intercept.h"
#include "tennis/player_ball.h"

#include <algorithm>

extern "C" void func_800E8558(CpuContext*);

namespace sportscompiled::tennis {
namespace {

using MemoryInline::FlatRead32;
using MemoryInline::FlatReadFloat32;
using MemoryInline::FlatWrite32;
using MemoryInline::FlatWriteFloat32KnownSingle;

struct Vec {
    double x, y, z;
};

Vec ReadVec(uint32_t at) {
    return {FlatReadFloat32(at), FlatReadFloat32(at + 4), FlatReadFloat32(at + 8)};
}

void WriteVec(uint32_t at, Vec v) {
    FlatWriteFloat32KnownSingle(at, v.x);
    FlatWriteFloat32KnownSingle(at + 4, v.y);
    FlatWriteFloat32KnownSingle(at + 8, v.z);
}

double Round(double n) { return PpcForceSingleValueInline(n); }
double Mul(double a, double b) { return PpcFmulsSingleMultiplierInline(a, b); }

constexpr unsigned kPosition = 8;
constexpr unsigned kDelta = 20;
constexpr unsigned kGoal = 76;
constexpr unsigned kDrift = 732;
constexpr unsigned kRunSpeed = 744;
constexpr unsigned kCountdown = 760;

void Seek(CpuContext* cpu, uint32_t move, uint32_t argument, Vec previous) {
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto constants = r[2];
    const auto target = FlatRead32(move + kChosenPrediction);
    auto goal = ReadVec(move + kGoal);
    const double dx = Round(FlatReadFloat32(target) - goal.x);
    const double dz = Round(FlatReadFloat32(target + 8) - goal.z);
    r[3] = FlatRead32(move + 4);
    InvokeDirectCpu<kPlayerBall>(cpu);
    const auto age = r[3] ? static_cast<int32_t>(FlatRead32(r[3] + 464)) : 0;
    const double remaining = Round(FlatReadFloat32(target + 12) - Round(age));
    double time = Round(remaining - FlatReadFloat32(constants - 22076)); // arrive 180 ticks early
    const auto one = FlatReadFloat32(constants - 22216);
    if (time < one || FlatRead32(move + kForceFirstPrediction)) time = one;

    double squared;
    const auto distance = CourtDistance(cpu, dx, dz, squared);
    const auto speed = std::min(Round(distance / time), FlatReadFloat32(move + kRunSpeed));
    Vec step;
    if (distance == 0) {
        step = ReadVec(0x804A4770); // shared zero vector
    } else {
        const auto scale = Round(speed / distance);
        step = {Mul(dx, scale), 0, Mul(dz, scale)};
    }

    // Lateral drift decays over time. Gravity pulls both the target and
    // the player down before the court collision pass adjusts them.
    const auto decay = FlatReadFloat32(constants - 22072);
    const auto gravity = FlatReadFloat32(constants - 22068);
    const auto drift = ReadVec(move + kDrift);
    const Vec v{Mul(drift.x, decay), Round(Mul(drift.y, decay) + gravity), Mul(drift.z, decay)};
    const Vec advance{Round(step.x + v.x), Round(step.y + v.y), Round(step.z + v.z)};
    goal = {Round(goal.x + advance.x), Round(goal.y + advance.y), Round(goal.z + advance.z)};
    const Vec pos{Round(previous.x + v.x), Round(previous.y + v.y), Round(previous.z + v.z)};
    WriteVec(move + kDrift, v);
    WriteVec(move + kGoal, goal);
    WriteVec(move + kPosition, pos);

    // Preserve the argument and scratch registers consumed by the original
    // court collision routine, including its virtual calls.
    r[0] = FlatRead32(r[1] + 52);
    r[3] = move;
    r[4] = argument;
    r[5] = FlatRead32(r[1] + 48);
    r[6] = FlatRead32(r[1] + 44);
    f[0].d = pos.z;
    f[1].d = pos.y;
    f[2].d = pos.x;
    f[3].d = goal.z;
    f[4].d = goal.y;
    f[5].d = advance.y;
    f[6].d = goal.x;
    f[7].d = v.y;
    f[8].d = v.z;
    f[9].d = v.x;
    f[30].d = time;
    f[31].d = squared;
    SetCRFloatResident(cpu->cr, 0, 0, distance);
    cpu->lr = 0x80218418;
    InvokeDirectCpu<kResolveMovement>(cpu);
}

void LimitDepth(CpuContext* cpu, uint32_t move, Formation formation) {
    constexpr auto goal_z = kGoal + 8, player_z = kPosition + 8;
    const auto minimum = FlatReadFloat32(cpu->gpr[2] - 22064);
    for (const auto offset : {goal_z, player_z})
        if (FlatReadFloat32(move + offset) < minimum)
            FlatWriteFloat32KnownSingle(move + offset, minimum);

    const auto context = FlatRead32(cpu->gpr[13] - 23576);
    cpu->gpr[4] = context;
    if (formation == Formation::Independent) return;
    const auto slot = FlatRead32(FlatRead32(move + 4) + 64);
    const auto lineup = FlatRead32(FlatRead32(context + 36) + 416);
    if (!(FlatRead32(lineup + 24 + 4 * slot) & 2) || FlatRead32(FlatRead32(cpu->gpr[13] - 23568) + 8))
        return;
    const auto partner = FlatRead32(FlatRead32(context + 24) + 4 + 4 * (slot ^ 2));
    const auto partner_move = FlatRead32(partner + 12);
    cpu->gpr[4] = FlatRead32(partner_move + kPosition);
    const double limit = Mul(FlatReadFloat32(cpu->gpr[2] - 22148), FlatReadFloat32(partner_move + player_z));
    // Doubles also pulls the goal back if the player alone has crossed
    // the limit. The current position is smoothed toward that goal below.
    if (FlatReadFloat32(move + goal_z) > limit || FlatReadFloat32(move + player_z) > limit)
        FlatWriteFloat32KnownSingle(move + goal_z, limit);
}

void Follow(CpuContext* cpu, uint32_t move, Vec previous) {
    const auto constants = cpu->gpr[2];
    const auto pos = ReadVec(move + kPosition);
    const auto goal = ReadVec(move + kGoal);
    const Vec gap{Round(goal.x - pos.x), Round(goal.y - pos.y), Round(goal.z - pos.z)};
    const auto factor = FlatReadFloat32(constants - 22060);
    const auto minimum = FlatReadFloat32(constants - 22056);
    Vec step{Mul(factor, gap.x), gap.y, Mul(factor, gap.z)};
    double squared;
    const double distance = CourtDistance(cpu, step.x, step.z, squared);
    if (distance < minimum) {
        if (minimum >= CourtDistance(cpu, gap.x, gap.z, squared)) {
            step = gap;
        } else {
            const auto scale = Round(minimum / distance);
            step.x = Mul(step.x, scale);
            step.z = Mul(step.z, scale);
        }
    }

    // Preserve the SDK's paired-single rounding for the full 3D length.
    cpu->gpr[3] = cpu->gpr[1] + 8;
    WriteVec(cpu->gpr[3], step);
    func_800E8558(cpu);
    auto& f = cpu->fpr;
    const double length = (cpu->cr & 0x20000000u) ? PPC_PsToScalarInline(f[1].d) : f[1].d;
    const auto maximum = FlatReadFloat32(constants - 22052);
    SetCRFloatResident(cpu->cr, 0, length, maximum);
    if (length > maximum) {
        const auto scale = Round(maximum / length);
        step = {Mul(step.x, scale), Mul(step.y, scale), Mul(step.z, scale)};
    }
    const Vec next{Round(pos.x + step.x), Round(pos.y + step.y), Round(pos.z + step.z)};
    const Vec delta{Round(next.x - previous.x), Round(next.y - previous.y), Round(next.z - previous.z)};
    WriteVec(move + kPosition, next);
    WriteVec(move + kDelta, delta);
    f[0].d = delta.z;
    f[1].d = delta.y;
    f[2].d = delta.x;
    f[3].d = next.z;
    f[4].d = pos.z;
    f[5].d = pos.y;
    f[6].d = gap.x;
}

} // namespace

void MovePlayer(CpuContext* cpu, Formation formation) {
    auto& r = cpu->gpr;
    const auto lr = cpu->lr;
    const auto save30 = r[30], save31 = r[31];
    const auto f30 = cpu->fpr[30], f31 = cpu->fpr[31];
    const auto move = r[3], argument = r[4];
    FlatWrite32(r[1] - 128, r[1]);
    r[1] -= 128;
    FlatWrite32(r[1] + 132, lr);
    r[0] = lr;
    r[30] = argument;
    r[31] = move;
    cpu->ctr = r[12] = FlatRead32(FlatRead32(move) + 72);
    cpu->lr = 0x80218214;
    InvokeIndirectCpu(cpu->ctr, cpu);

    const auto countdown = static_cast<int32_t>(FlatRead32(move + kCountdown) - 1);
    r[0] = std::max(countdown, -1);
    FlatWrite32(move + kCountdown, r[0]);
    SetCRResident(cpu->cr, cpu->xer, 0, countdown, -1);
    r[3] = move;
    cpu->lr = 0x80218238;
    InvokeDirectCpu<kSelectIntercept>(cpu);
    const auto previous = ReadVec(move + kPosition);
    WriteVec(r[1] + 44, previous);
    Seek(cpu, move, argument, previous);
    LimitDepth(cpu, move, formation);
    Follow(cpu, move, previous);

    cpu->fpr[30] = f30;
    cpu->fpr[31] = f31;
    r[30] = save30;
    r[31] = save31;
    cpu->lr = r[0] = lr;
    r[1] += 128;
}

} // namespace sportscompiled::tennis
