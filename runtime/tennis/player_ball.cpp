#include "tennis/player_ball.h"

#include "guest_abi/guest_abi.h"

#include <optional>

namespace sportscompiled::tennis {
namespace {

constexpr uint32_t kCandidateList = 0xC4;
constexpr uint32_t kAssignedBall = 0xC8; // Set on the server during the toss.
constexpr uint32_t kFallbackBall = 0xCC;
constexpr uint32_t kBallPosition = 8;
constexpr uint32_t kDefaultPosition = 0x804A4770;

// The list is a ring of guest pointers. Its last storage address is inclusive.
// The unoccupied slot at end distinguishes a full ring from an empty one.
struct BallRing {
    explicit BallRing(uint32_t player)
        : list(MemoryInline::FlatRead32(player + kCandidateList)),
          first(MemoryInline::FlatRead32(list)), last(MemoryInline::FlatRead32(list + 4)),
          begin(MemoryInline::FlatRead32(list + 8)), end(MemoryInline::FlatRead32(list + 12)) {}

    uint32_t Next(uint32_t at) const { return at == last ? first : at + 4; }
    uint32_t Find(uint32_t ball) const {
        for (auto at = begin; at != end; at = Next(at)) {
            if (MemoryInline::FlatRead32(at) == ball) return at;
        }
        return end;
    }

    uint32_t list, first, last, begin, end;
};

struct CandidateList {
    uint32_t address;
    uint32_t begin;
    uint32_t end;
    uint32_t first_ball;
};

struct BallSelection {
    uint32_t ball;
    std::optional<CandidateList> candidates;
};

BallSelection SelectPlayerBall(uint32_t player) {
    using MemoryInline::FlatRead32;
    const auto assigned = FlatRead32(player + kAssignedBall);
    if (assigned) return {assigned, std::nullopt};

    const auto list = FlatRead32(player + kCandidateList);
    const auto begin = FlatRead32(list + 8);
    const auto end = FlatRead32(list + 12);
    const auto first = begin == end ? 0u : FlatRead32(begin);
    const auto ball = first ? first : FlatRead32(player + kFallbackBall);
    return {ball, CandidateList{list, begin, end, first}};
}

} // namespace

// The translated callers can reload scratch registers after either call.
// Each entry exposes different parts of the same list lookup in those registers.
void GetPlayerBall(CpuContext* cpu) {
    const auto selection = SelectPlayerBall(cpu->gpr[3]);
    if (selection.candidates) {
        const auto& list = *selection.candidates;
        cpu->gpr[0] = list.first_ball;
        cpu->gpr[4] = list.address;
        cpu->gpr[5] = list.begin;
    } else {
        cpu->gpr[0] = selection.ball;
    }
    cpu->gpr[3] = selection.ball;
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(selection.ball), 0);
}

void GetPlayerBallPosition(CpuContext* cpu) {
    const auto selection = SelectPlayerBall(cpu->gpr[3]);
    if (selection.candidates) {
        cpu->gpr[0] = selection.candidates->end;
        cpu->gpr[5] = selection.candidates->begin;
    }
    cpu->gpr[4] = selection.ball;
    cpu->gpr[3] = selection.ball ? selection.ball + kBallPosition : kDefaultPosition;
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(selection.ball), 0);
}

void AddCandidate(CpuContext* cpu) {
    const BallRing ring(cpu->gpr[3]);
    const auto ball = cpu->gpr[4];
    const auto found = ring.Find(ball);
    cpu->gpr[3] = ring.list;
    cpu->gpr[6] = ring.end;
    cpu->gpr[7] = ring.begin;
    if (found != ring.end) {
        cpu->gpr[0] = 1;
        cpu->gpr[5] = found;
        SetCRResident(cpu->cr, cpu->xer, 0, 1, 0);
        return;
    }

    const auto next = ring.Next(ring.end);
    cpu->gpr[0] = ring.last;
    cpu->gpr[5] = next;
    SetCRResident(cpu->cr, cpu->xer, 0, next, ring.begin);
    if (next == ring.begin) return;

    MemoryInline::FlatWrite32(ring.end, ball);
    MemoryInline::FlatWrite32(ring.list + 12, next);
    cpu->gpr[4] = next;
    // The caller sees the comparison before the write cursor wraps.
    SetCRResident(cpu->cr, cpu->xer, 0, ring.end + 4, ring.last);
}

void RemoveCandidate(CpuContext* cpu) {
    using MemoryInline::FlatRead32;
    using MemoryInline::FlatWrite32;
    const auto player = cpu->gpr[3];
    const auto ball = cpu->gpr[4];
    const bool keep_tracking = cpu->gpr[5] != 0;
    const BallRing ring(player);
    auto gap = ring.Find(ball);
    cpu->gpr[5] = ring.end;
    cpu->gpr[6] = ring.list;
    cpu->gpr[8] = ring.end;
    if (gap != ring.end) {
        // Close the gap without changing the order. The saved cursor follows
        // its entry, including when it pointed one past the final entry.
        for (auto next = ring.Next(gap); next != ring.end; next = ring.Next(next)) {
            if (FlatRead32(ring.list + 16) == next) FlatWrite32(ring.list + 16, gap);
            FlatWrite32(gap, FlatRead32(next));
            gap = next;
        }
        if (FlatRead32(ring.list + 16) == ring.end) FlatWrite32(ring.list + 16, gap);
        FlatWrite32(ring.list + 12, gap);
        cpu->gpr[5] = gap;
        cpu->gpr[7] = ring.end;
        cpu->gpr[8] = gap;
        cpu->gpr[9] = ring.last;
        if (keep_tracking) FlatWrite32(player + kFallbackBall, ball);
    }

    if (!keep_tracking && FlatRead32(player + kFallbackBall) == ball) {
        FlatWrite32(player + kFallbackBall, 0);
    }
    const auto assigned = FlatRead32(player + kAssignedBall);
    SetCRResident(cpu->cr, cpu->xer, 0, assigned, ball);
    if (assigned == ball) FlatWrite32(player + kAssignedBall, 0);
    cpu->gpr[0] = assigned == ball ? 0 : assigned;
}

} // namespace sportscompiled::tennis
