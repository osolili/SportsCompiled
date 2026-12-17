#pragma once

#include <algorithm>
#include <cstdint>

struct CpuContext;

namespace sportscompiled::tennis {

inline constexpr uint32_t kReturnVelocity = 0x8021958C;
inline constexpr uint32_t kLaunchReturn = 0x80219840;
inline constexpr uint32_t kReturnDirection = 0x80219968;
inline constexpr uint32_t kSetPlayerSkill = 0x8021BB1C;
inline constexpr uint32_t kSkillTable = 0x8038B228;
inline constexpr uint32_t kSetBallVelocity = 0x80223F88;
inline constexpr uint32_t kSetBallSpin = 0x802232F0;
inline constexpr uint32_t kSpinReference = 0x804A4788;
inline constexpr uint32_t kReturnTable = 0x803C39F0;

// Interpolate the game's player parameters. The mod can apply the human
// settings to a remote without assigning the actor a guest KPAD channel.
void SetPlayerSkill(CpuContext* cpu);
void SetHumanSkill(CpuContext* cpu);
bool HasHumanSkill(uint32_t player);

// Decision from the human swing handler at 0x80219F5C. The range is
// measured in radians, the area in the two-axis acceleration plane.
// Use the same thresholds and independent limits as the retail game.
constexpr float SwingSpin(float range, float area, float topspin = 1.f, float slice = 1.f) {
    if (range > 0 && range < 1.7f && area / range > 3.f)
        return -std::min((1.7f - range) / .5f, 1.f) * slice;
    // The stored scale is the rounded difference of the endpoints.
    if (range > 3.14f)
        return std::min((range - 3.14f) / (5.f - 3.14f), 1.f) * topspin;
    return 0;
}

// The Tennis game blends 16 neighboring launch velocities based on depth
// from the net, swing lift and power, and height at racket contact.
void ReturnVelocity(CpuContext* cpu);

// Estimate a unit direction in the hitter's frame from the racket angle
// and contact coordinates, then turn it into a world-space launch.
void ReturnDirection(CpuContext* cpu);
void LaunchReturn(CpuContext* cpu);

// Assign the hitter and start the new flight with a world-space velocity.
void SetBallVelocity(CpuContext* cpu);

// Compute the rotation vector around the flight's transverse axis.
void SetBallSpin(CpuContext* cpu);

} // namespace sportscompiled::tennis
