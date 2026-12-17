#include "startup_probe/tennis_target_check.h"

#include "guest_abi/guest_abi.h"
#include "hle/affine.h"
#include "hle/frustum.h"
#include "hle/gx_transform.h"
#include "hle/mesh.h"
#include "hle/rotation.h"
#include "hle/square_root.h"
#include "hw/gx_interface.h"
#include "tennis/intercept.h"
#include "tennis/movement.h"
#include "tennis/player_ball.h"
#include "tennis/shot.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

extern "C" void func_8002F960(CpuContext*);
extern "C" void func_8002FF94(CpuContext*);
extern "C" void func_800C0E84(CpuContext*);
extern "C" void func_800E327C(CpuContext*);
extern "C" void func_800E32F8(CpuContext*);
extern "C" void func_800E33A4(CpuContext*);
extern "C" void func_800E7658(CpuContext*);
extern "C" void func_800E7724(CpuContext*);
extern "C" void func_800E8260(CpuContext*);
extern "C" void func_801BCC84(CpuContext*);
extern "C" void func_801BE574(CpuContext*);

extern "C" void func_8021C04C(CpuContext*);
extern "C" void func_8021BE50(CpuContext*);
extern "C" void func_80217748(CpuContext*);
extern "C" void func_80217B88(CpuContext*);
extern "C" void func_802181D8(CpuContext*);
extern "C" void func_8021958C(CpuContext*);
extern "C" void func_80219840(CpuContext*);
extern "C" void func_80219968(CpuContext*);
extern "C" void func_80219F5C(CpuContext*);
extern "C" void func_8021BB1C(CpuContext*);
extern "C" void func_80223F88(CpuContext*);
extern "C" void func_802232F0(CpuContext*);
extern "C" void func_8021BD48(CpuContext*);
extern "C" void func_8021BCDC(CpuContext*);

namespace sportscompiled::probe {
namespace {

unsigned sin_cos_calls = 0;
unsigned rotation_calls = 0;
unsigned matrices = 0;
unsigned transformed_points = 0;
unsigned plane_tests = 0;
unsigned mesh_queries = 0;
unsigned square_roots = 0;
unsigned batches = 0;
unsigned ball_calls = 0;
unsigned position_calls = 0;
unsigned add_calls = 0;
unsigned remove_calls = 0;
unsigned intercept_calls = 0;
unsigned movement_calls = 0;
unsigned scanned = 0;
unsigned velocity_calls = 0;
unsigned direction_calls = 0;
unsigned launch_calls = 0;
unsigned flight_calls = 0;
unsigned spin_calls = 0;
unsigned skill_calls = 0;
uint32_t last_player = 0;
uint32_t last_ball = 0;

// Save the writable fields for each mutating routine. Run the translation,
// put the input back, then leave the native result in the running game.
struct Word {
    uint32_t address;
    uint32_t before;
    uint32_t expected = 0;
    explicit Word(uint32_t at = 0) : address(at), before(at ? MemoryInline::FlatRead32(at) : 0) {}
};

void CompareCpu(const CpuContext* cpu, const CpuContext& reference, uint32_t object, const char* name);

void VerifyTarget(CpuContext* cpu, void (*native)(CpuContext*),
                  void (*translated)(CpuContext*), const char* name, std::span<Word> words = {}) {
    CpuContext reference;
    std::memcpy(&reference, cpu, sizeof(reference));
    const auto object = cpu->gpr[3];
    translated(&reference);
    // A caller can alias two outputs. Read them all before restoring any.
    for (auto& word : words) word.expected = MemoryInline::FlatRead32(word.address);
    for (const auto& word : words) MemoryInline::FlatWrite32(word.address, word.before);
    native(cpu);
    for (const auto& word : words) {
        const auto actual = MemoryInline::FlatRead32(word.address);
        if (actual != word.expected) {
            std::fprintf(stderr, "[probe] %s mismatch at 0x%08x: native 0x%08x, translated 0x%08x\n",
                         name, word.address, actual, word.expected);
            std::_Exit(1);
        }
    }
    CompareCpu(cpu, reference, object, name);
}

void CompareCpu(const CpuContext* cpu, const CpuContext& reference, uint32_t object, const char* name) {
    if (std::memcmp(cpu, &reference, sizeof(reference)) != 0) {
        std::fprintf(stderr, "[probe] %s mismatch for object 0x%08x (native / translated)\n",
                     name, object);
        for (unsigned i = 0; i < 32; ++i) {
            if (cpu->gpr[i] != reference.gpr[i]) {
                std::fprintf(stderr, "  r%u 0x%08x / 0x%08x\n", i, cpu->gpr[i], reference.gpr[i]);
            }
            if (std::memcmp(&cpu->fpr[i], &reference.fpr[i], sizeof(cpu->fpr[i])) != 0) {
                std::fprintf(stderr, "  f%u %a / %a\n", i, cpu->fpr[i].d, reference.fpr[i].d);
            }
        }
        std::fprintf(stderr, "  CR 0x%08x / 0x%08x, LR %08x / %08x, CTR %08x / %08x\n",
                     cpu->cr, reference.cr, cpu->lr, reference.lr, cpu->ctr, reference.ctr);
        std::_Exit(1);
    }
}

void VerifySquareRoot(CpuContext* cpu) {
    const auto sp = cpu->gpr[1];
    std::array fields{Word(sp - 32), Word(sp - 24), Word(sp - 20), Word(sp - 16), Word(sp - 12),
                      Word(cpu->gpr[13] - 26136)};
    VerifyTarget(cpu, hle::SquareRoot, func_800C0E84, "square root", fields);
    ++square_roots;
}

void VerifyConcat(CpuContext* cpu) {
    std::array<Word, 13> fields;
    fields[0] = Word(cpu->gpr[1] - 64);
    for (unsigned i = 0; i < 12; ++i) fields[1 + i] = Word(cpu->gpr[5] + i * 4);
    VerifyTarget(cpu, hle::Concat, func_800E7658, "matrix", fields);
    ++matrices;
}

void VerifyConcatArray(CpuContext* cpu) {
    const auto count = cpu->gpr[6];
    if (count < 2 || count > MemoryInline::kPageSize / 48) {
        std::fprintf(stderr, "[probe] invalid array size %u for matrix check\n", count);
        std::_Exit(1);
    }
    std::vector<Word> fields;
    fields.reserve(1 + count * 12);
    fields.emplace_back(cpu->gpr[1] - 96);
    for (unsigned i = 0; i < count * 12; ++i) fields.emplace_back(cpu->gpr[5] + i * 4);
    VerifyTarget(cpu, hle::ConcatArray, func_800E7724, "matrix array", fields);
    ++batches;
}

void VerifyTransformPoint(CpuContext* cpu) {
    const auto dst = cpu->gpr[5];
    std::array fields{Word(dst), Word(dst + 4), Word(dst + 8)};
    VerifyTarget(cpu, hle::TransformPoint, func_800E8260, "transform point", fields);
    ++transformed_points;
}

void VerifySinCos(CpuContext* cpu) {
    const auto& r = cpu->gpr;
    Word fields[]{Word(r[1] - 16), Word(r[1] - 8), Word(r[1] - 4), Word(r[3]), Word(r[4])};
    VerifyTarget(cpu, hle::SinCosIndex, func_8002F960, "sin/cos", fields);
    ++sin_cos_calls;
}

void VerifyRotation(CpuContext* cpu) {
    const auto& r = cpu->gpr;
    std::array<Word, 32> fields;
    unsigned n = 0;
    for (unsigned i = 0; i < 12; ++i) fields[n++] = Word(r[3] + i * 4);
    for (int off : {-16, -8, -4, 0, 8, 12, 16, 20, 24, 28, 44, 48, 52, 56, 60, 64, 68, 72, 76, 84})
        fields[n++] = Word(r[1] - 80 + off);
    VerifyTarget(cpu, hle::RotateXYZ, func_8002FF94, "XYZ rotation", fields);
    ++rotation_calls;
}

void VerifyPlaneTest(CpuContext* cpu) {
    const auto& r = cpu->gpr;
    std::array<Word, 5> fields;
    unsigned used = 0;
    fields[used++] = Word(r[3] + 72);
    if (r[4]) {
        for (unsigned i = 0; i < 3; ++i) fields[used++] = Word(r[4] + i * 4);
    }
    if (r[5]) fields[used++] = Word(r[5]);
    VerifyTarget(cpu, hle::NextOutsidePlane, func_801BE574, "camera plane", std::span(fields).first(used));
    ++plane_tests;
}

void VerifyMeshContact(CpuContext* cpu) {
    const auto& r = cpu->gpr;
    std::array<Word, 19> fields;
    unsigned used = 0;
    fields[used++] = Word(r[3] + 28);
    for (auto offset : {0, 8, 12, 16, 20, 24, 28, 32, 48, 52, 56, 60, 116})
        fields[used++] = Word(r[1] - 112 + offset);
    if (r[4]) {
        for (unsigned i = 0; i < 5; ++i) fields[used++] = Word(r[4] + 4 * i);
    }
    VerifyTarget(cpu, hle::NextMeshContact, func_801BCC84, "mesh contact", std::span(fields).first(used));
    ++mesh_queries;
}

void VerifyRing(CpuContext* cpu, bool add) {
    const auto player = cpu->gpr[3];
    const auto list = MemoryInline::FlatRead32(player + 0xC4);
    const auto first = MemoryInline::FlatRead32(list);
    const auto last = MemoryInline::FlatRead32(list + 4);
    constexpr unsigned slots = 11; // Ten candidates and one empty slot.
    if (last < first || last - first >= slots * 4 || (last - first) % 4 != 0 ||
        !Memory::Contains(first, last - first + 4)) {
        std::fputs("[probe] unexpected Tennis candidate storage\n", stderr);
        std::_Exit(1);
    }
    std::array<Word, 3 + 5 + slots> words;
    size_t count = 0;
    for (unsigned i = 0; i < 3; ++i) words[count++] = Word(player + 0xC4 + i * 4);
    for (unsigned i = 0; i < 5; ++i) words[count++] = Word(list + i * 4);
    for (auto at = first; at <= last; at += 4) words[count++] = Word(at);

    if (add) {
        VerifyTarget(cpu, tennis::AddCandidate, func_8021C04C, "enqueue", {words.data(), count});
        ++add_calls;
    } else {
        VerifyTarget(cpu, tennis::RemoveCandidate, func_8021BE50, "remove", {words.data(), count});
        ++remove_calls;
    }
}

void VerifyIntercept(CpuContext* cpu) {
    const auto movement = cpu->gpr[3];
    Word choice(movement + tennis::kChosenPrediction);
    VerifyTarget(cpu, tennis::SelectIntercept, func_80217748, "intercept", {&choice, 1});
    ++intercept_calls;
    if (cpu->gpr[3] >= movement + tennis::kLastFrontPrediction &&
        cpu->gpr[3] <= movement + tennis::kFirstPrediction) ++scanned;
}

void VerifyVelocity(CpuContext* cpu) {
    VerifyTarget(cpu, tennis::ReturnVelocity, func_8021958C, "return velocity");
    ++velocity_calls;
}

void VerifySkill(CpuContext* cpu) {
    std::array<Word, 14> fields;
    for (unsigned i = 0; i < fields.size(); ++i)
        fields[i] = Word(cpu->gpr[3] + 132 + 4 * i);
    VerifyTarget(cpu, tennis::SetPlayerSkill, func_8021BB1C, "Tennis player skill", fields);
    ++skill_calls;
}

void VerifyDirection(CpuContext* cpu) {
    const auto output = cpu->gpr[4];
    std::array fields{Word(output), Word(output + 4), Word(output + 8)};
    VerifyTarget(cpu, tennis::ReturnDirection, func_80219968, "return direction", fields);
    ++direction_calls;
}

std::array<Word, 10> FlightFields(uint32_t ball) {
    // As well as the new XYZ velocity, compare the ball phase, flags,
    // launch counters, speed and recorded hitter through the last word.
    std::array<Word, 10> fields;
    for (unsigned i = 0; i < fields.size(); ++i) fields[i] = Word(ball + 440 + i * 4);
    return fields;
}

void VerifyFlight(CpuContext* cpu) {
    auto fields = FlightFields(cpu->gpr[3]);
    VerifyTarget(cpu, tennis::SetBallVelocity, func_80223F88, "ball flight", fields);
    ++flight_calls;
}

void VerifySpin(CpuContext* cpu) {
    const auto ball = cpu->gpr[3];
    std::array fields{Word(ball + 524), Word(ball + 528), Word(ball + 532), Word(ball + 536)};
    VerifyTarget(cpu, tennis::SetBallSpin, func_802232F0, "ball spin", fields);
    ++spin_calls;
}

void VerifyLaunch(CpuContext* cpu) {
    auto fields = FlightFields(cpu->gpr[4]);
    VerifyTarget(cpu, tennis::LaunchReturn, func_80219840, "return launch", fields);
    ++launch_calls;
}

// The translated collision pass visits other scene objects. Execute it
// exactly once. Compare its inputs, then replay its output for the native
// path so the check cannot apply a collision to another player twice.
struct MovementCheck {
    using Snapshot = std::array<uint8_t, 860>;
    Snapshot start, end;
    CpuContext before, after;
    unsigned visits = 0;
};
MovementCheck* movement_check = nullptr;

void VerifyCollision(CpuContext* cpu) {
    if (!movement_check) return func_80217B88(cpu);
    auto& record = *movement_check;
    const auto move = cpu->gpr[3];
    auto* bytes = Memory::GetPointer(move, record.start.size());
    if (record.visits++ == 0) {
        std::memcpy(&record.before, cpu, sizeof(*cpu));
        std::memcpy(record.start.data(), bytes, record.start.size());
        func_80217B88(cpu);
        std::memcpy(&record.after, cpu, sizeof(*cpu));
        std::memcpy(record.end.data(), bytes, record.end.size());
    } else {
        for (size_t i = 0; i < record.start.size(); ++i) {
            if (record.start[i] != bytes[i]) {
                std::fprintf(stderr, "[probe] movement mismatch before collision at byte %zu of 0x%08x\n", i, move);
                std::_Exit(1);
            }
        }
        CompareCpu(cpu, record.before, move, "movement before collision");
        std::memcpy(cpu, &record.after, sizeof(*cpu));
        std::memcpy(bytes, record.end.data(), record.end.size());
    }
}

void MoveDoubles(CpuContext* cpu) {
    tennis::MovePlayer(cpu, tennis::Formation::Doubles);
}

void VerifyMovement(CpuContext* cpu) {
    MovementCheck record;
    std::array<Word, sizeof(record.start) / sizeof(uint32_t)> fields;
    for (unsigned i = 0; i < fields.size(); ++i) fields[i] = Word(cpu->gpr[3] + 4 * i);
    const auto outer = movement_check;
    movement_check = &record;
    VerifyTarget(cpu, MoveDoubles, func_802181D8, "movement", fields);
    movement_check = outer;
    if (record.visits != 2) {
        std::fprintf(stderr, "[probe] missing movement comparison at collision (%u visits)\n", record.visits);
        std::_Exit(1);
    }
    ++movement_calls;
}

void VerifyPlayerBall(CpuContext* cpu) {
    last_player = cpu->gpr[3];
    VerifyTarget(cpu, tennis::GetPlayerBall, func_8021BD48, "ball");
    last_ball = cpu->gpr[3];
    ++ball_calls;
}

void VerifyPlayerBallPosition(CpuContext* cpu) {
    VerifyTarget(cpu, tennis::GetPlayerBallPosition, func_8021BCDC, "ball position");
    ++position_calls;
}

} // namespace

const TranslatedFunctionInfo* NativeTargetEntry(uint32_t address, bool verify) {
    using namespace tennis;
    using Invoker = void (*)(CpuContext*);
    const auto entry = [verify](uint32_t at, Invoker native, Invoker checked) {
        return TranslatedFunctionInfo{.address = at, .nonvolatileFprWriteMask = 0,
                                      .rawCpuInvoker = verify ? checked : native,
                                      .kind = FunctionKind::Native};
    };
    // The command line selects verification before the first dispatch lookup.
    static const TranslatedFunctionInfo entries[] = {
        entry(hle::kSquareRoot, hle::SquareRoot, VerifySquareRoot),
        // Compare the FIFO side effects only in the isolated fixtures.
        entry(hle::kLoadPosMtxImm, hle::LoadPosMtxImm, hle::LoadPosMtxImm),
        entry(hle::kLoadNrmMtxImm, hle::LoadNrmMtxImm, hle::LoadNrmMtxImm),
        entry(hle::kLoadTexMtxImm, hle::LoadTexMtxImm, hle::LoadTexMtxImm),
        entry(hle::kConcat, hle::Concat, VerifyConcat),
        entry(hle::kConcatArray, hle::ConcatArray, VerifyConcatArray),
        entry(hle::kSinCosIndex, hle::SinCosIndex, VerifySinCos),
        entry(hle::kRotateXYZ, hle::RotateXYZ, VerifyRotation),
        entry(hle::kTransformPoint, hle::TransformPoint, VerifyTransformPoint),
        entry(hle::kNextMeshContact, hle::NextMeshContact, VerifyMeshContact),
        entry(hle::kNextOutsidePlane, hle::NextOutsidePlane, VerifyPlaneTest),
        entry(kPlayerBall, GetPlayerBall, VerifyPlayerBall),
        entry(kPlayerBallPosition, GetPlayerBallPosition, VerifyPlayerBallPosition),
        entry(kAddCandidate, AddCandidate, [](CpuContext* cpu) { VerifyRing(cpu, true); }),
        entry(kRemoveCandidate, RemoveCandidate, [](CpuContext* cpu) { VerifyRing(cpu, false); }),
        entry(kSelectIntercept, SelectIntercept, VerifyIntercept),
        entry(kMovePlayer, MoveDoubles, VerifyMovement),
        entry(kReturnVelocity, ReturnVelocity, VerifyVelocity),
        entry(kSetPlayerSkill, SetPlayerSkill, VerifySkill),
        entry(kReturnDirection, ReturnDirection, VerifyDirection),
        entry(kLaunchReturn, LaunchReturn, VerifyLaunch),
        entry(kSetBallVelocity, SetBallVelocity, VerifyFlight),
        entry(kSetBallSpin, SetBallSpin, VerifySpin),
    };
    if (verify && address == kResolveMovement) {
        static const auto check = entry(kResolveMovement, func_80217B88, VerifyCollision);
        return &check;
    }
    for (const auto& info : entries) {
        if (address == info.address) return &info;
    }
    return nullptr;
}

void VerifyTennisContactTarget(uint32_t player, uint32_t ball) {
    // The collision dispatcher selects a ball, checks overlap, then passes
    // that same player and ball to the hit routine before the next lookup.
    if (player != last_player || ball != last_ball) {
        std::fprintf(stderr, "[probe] Tennis contact used 0x%08x/0x%08x, "
                     "last target lookup was 0x%08x/0x%08x (player/ball)\n",
                     player, ball, last_player, last_ball);
        std::_Exit(1);
    }
}

bool CheckTennisTargetCoverage() {
    std::fprintf(stderr, "[probe] Tennis target comparisons matched: %u ball, %u position\n",
                 ball_calls, position_calls);
    std::fprintf(stderr, "[probe] Tennis mutations matched: %u enqueue, %u remove, "
                 "%u interception decisions (%u front scans)\n", add_calls, remove_calls, intercept_calls, scanned);
    std::fprintf(stderr, "[probe] Tennis return velocities matched: %u\n", velocity_calls);
    std::fprintf(stderr, "[probe] Tennis aim and launch matched: %u directions, %u launches\n",
                 direction_calls, launch_calls);
    std::fprintf(stderr, "[probe] Tennis ball flight starts matched: %u\n", flight_calls);
    std::fprintf(stderr, "[probe] Tennis spin updates matched: %u\n", spin_calls);
    std::fprintf(stderr, "[probe] Tennis player settings matched: %u\n", skill_calls);
    std::fprintf(stderr, "[probe] Tennis movement updates matched: %u\n", movement_calls);
    std::fprintf(stderr, "[probe] Matrix comparisons matched: %u single, %u arrays\n", matrices, batches);
    std::fprintf(stderr, "[probe] Rotation comparisons matched: %u sin/cos, %u matrices\n",
                 sin_cos_calls, rotation_calls);
    std::fprintf(stderr, "[probe] Point transforms matched: %u\n", transformed_points);
    std::fprintf(stderr, "[probe] Camera plane comparisons matched: %u\n", plane_tests);
    std::fprintf(stderr, "[probe] Mesh contact comparisons matched: %u\n", mesh_queries);
    std::fprintf(stderr, "[probe] Square root comparisons matched: %u\n", square_roots);
    return matrices && batches && transformed_points && sin_cos_calls && rotation_calls &&
           plane_tests && mesh_queries && square_roots &&
           ball_calls && position_calls && add_calls &&
           remove_calls && scanned && velocity_calls && movement_calls && direction_calls &&
           launch_calls && flight_calls && spin_calls && skill_calls;
}

namespace {

CpuContext FixtureCpu(uint32_t object, uint32_t xer) {
    CpuContext cpu{};
    for (unsigned i = 0; i < 32; ++i) {
        cpu.gpr[i] = 0xACE00000u + i;
        cpu.fpr[i].d = i + 0.25;
    }
    cpu.gpr[1] = 0x80010000;
    cpu.gpr[2] = 0x804C7A20;
    cpu.gpr[3] = object;
    cpu.gpr[13] = 0x804C5380;
    cpu.lr = 0x80218238;
    cpu.cr = 0x76543210;
    cpu.xer = xer;
    return cpu;
}

void CheckSquareRootFixtures() {
    const auto check = [](uint64_t bits, uint32_t flags) {
        auto cpu = FixtureCpu(0x90010000, flags);
        cpu.fpr[1].d = std::bit_cast<double>(bits);
        InvokeDirectCpu<hle::kSquareRoot>(&cpu);
    };
    for (uint64_t bits : {0ULL, 1ULL, 0x000fffffffffffffULL, 0x8000000000000000ULL,
                          0xbff0000000000000ULL, 0x7ff0000000000000ULL,
                          0x7ff8000000000001ULL, 0xfff0000000000000ULL})
        check(bits, 0xa0000000);
    // Powers of two, their immediate neighbors, and varying significands
    // over the entire normal range, including odd negative exponents.
    uint64_t state = 0x9412be73;
    for (uint64_t e = 1; e < 2047; ++e) {
        const auto base = e << 52;
        check(base, 0);
        check(base + 1, 0xffffffff);
        check(base | 0xfffffffffffffULL, 0x20000000);
        for (unsigned i = 0; i < 16; ++i) {
            state = state * 6364136223846793005ULL + 1;
            check(base | (state >> 12), static_cast<uint32_t>(state));
        }
    }
}

void CheckTransformUploads(hw::GxInterface& gx) {
    // Run outside a scene. The two commands must agree byte for byte,
    // including PSQ zero flushing and the normal matrix's omitted column.
    using Packet = std::vector<uint8_t>;
    std::vector<Packet> packets;
    gx.SetPacketCallback([](std::span<const uint8_t> command, void* ptr) {
        static_cast<std::vector<Packet>*>(ptr)->emplace_back(command.begin(), command.end());
    }, &packets);
    unsigned count = 0;
    const auto check = [&](CpuContext cpu, auto translated, auto native, unsigned words) {
        packets.clear();
        const auto bytes = gx.FifoBytesWritten();
        auto reference = cpu;
        translated(&reference);
        native(&cpu);
        CompareCpu(&cpu, reference, cpu.gpr[3], "GX matrix upload");
        if (packets.size() != 2 || packets[0] != packets[1] || packets[0].size() != 5 + 4 * words ||
            gx.FifoBytesWritten() - bytes != 2 * packets[0].size()) {
            std::fprintf(stderr, "[probe] GX matrix upload mismatch at test %u\n", count);
            std::_Exit(1);
        }
        ++count;
    };
    constexpr std::array special{0u, 0x80000000u, 0x00000001u, 0x807fffffu, 0x00800000u,
                                 0x7f800000u, 0xff800000u, 0x7f800123u, 0xffc00000u};
    uint32_t bits = 0x7481f8a;
    for (unsigned i = 0; i < 1024; ++i) {
        // Include an unaligned source, page crossings and a nonzero GQR0.
        const uint32_t matrix = i % 9 ? 0x90010004 : 0x90010ff4;
        auto cpu = FixtureCpu(matrix, i % 2 ? 0x80000000u : 0);
        if (i % 29 == 0) cpu.gqr[0] = 0x00050000; // unsigned 16-bit loads, float stores
        for (unsigned j = 0; j < 12; ++j) {
            bits = bits * 1664525u + 1013904223u;
            MemoryInline::FlatWrite32(matrix + 4 * j, i < special.size() ?
                special[(i + j) % special.size()] : bits);
        }
        cpu.gpr[4] = 3 * (i % 10);
        check(cpu, func_800E327C, InvokeDirectCpu<hle::kLoadPosMtxImm>, 12);
        check(cpu, func_800E32F8, InvokeDirectCpu<hle::kLoadNrmMtxImm>, 9);
        cpu.gpr[4] += i % 3 ? 30 : 64;
        cpu.gpr[5] = 0;
        check(cpu, func_800E33A4, InvokeDirectCpu<hle::kLoadTexMtxImm>, 12);
        cpu.gpr[5] = 1;
        check(cpu, func_800E33A4, InvokeDirectCpu<hle::kLoadTexMtxImm>, 8);
    }
    gx.SetPacketCallback(nullptr, nullptr);
    std::fprintf(stderr, "[probe] GX matrix uploads matched: %u\n", count);
}

bool CheckMeshFixtures() {
    using namespace MemoryInline;
    constexpr uint32_t query = 0x90015000, output = query + 64, mesh = output + 32;
    constexpr uint32_t list = mesh + 64, vertices = list + 64, normals = vertices + 64;
    constexpr uint32_t triangles = normals + 64;
    const auto input = FixtureCpu(query, 0);
    FlatWriteFloat32(input.gpr[2] - 24612, 0.);
    FlatWriteFloat32(input.gpr[2] - 24608, 1.);
    FlatWrite32(query, mesh);
    FlatWrite32(mesh, vertices);
    FlatWrite32(mesh + 4, normals);
    FlatWrite32(mesh + 8, triangles);
    FlatWriteFloat32(mesh + 16, 1.);
    const auto vector = [](uint32_t at, float x, float y, float z) {
        FlatWriteFloat32(at, x);
        FlatWriteFloat32(at + 4, y);
        FlatWriteFloat32(at + 8, z);
    };
    vector(normals, 0, 1, 0);
    vector(normals + 12, -1, 0, 0);
    vector(normals + 24, 0, 0, -1);
    vector(normals + 36, .6f, 0, .8f);
    // The first three triangles miss on different edges. The fourth
    // overlaps the sphere. The next call must resume after that contact.
    vector(vertices, -20, 0, 0);
    vector(vertices + 12, 0, 0, 20);
    vector(vertices + 24, 20, 0, 0);
    vector(vertices + 36, 0, 0, 0);
    for (unsigned i = 1; i <= 4; ++i) {
        const auto tri = triangles + 16 * i;
        FlatWriteFloat32(tri, 8);
        FlatWrite16(tri + 4, i - 1);
        for (unsigned j = 0; j < 4; ++j) FlatWrite16(tri + 6 + j * 2, j);
        FlatWrite16(tri + 14, 0xFF00 + i);
        FlatWrite16(list + i * 2, i);
    }
    FlatWrite16(list + 10, 0);
    FlatWrite32(query + 28, list);
    vector(query + 36, 2, .5f, 2);
    FlatWriteFloat32(query + 48, 1);
    for (auto expected : {1u, 0u}) {
        auto cpu = input;
        cpu.gpr[4] = output;
        InvokeDirectCpu<hle::kNextMeshContact>(&cpu);
        if (cpu.gpr[3] != expected || FlatRead16(output + 16) != 0xFF04 ||
            FlatRead32(query + 28) != list + (expected ? 8 : 10)) return false;
    }
    // A direct face hit, a tangent edge, an overlap with the output,
    // and values straddling the arithmetic fast path's exponent bounds.
    for (auto bits : {0x40000000u, 0xBF800000u, 0x80000000u, 1u, 0x2C7FFFFFu,
                      0x2C800000u, 0x5BFFFFFFu, 0x5C000000u, 0x7F800001u}) {
        auto cpu = input;
        cpu.gpr[4] = bits == 0x40000000u ? query + 36 : output;
        FlatWrite32(query + 28, list + 6);
        vector(query + 36, 2, .5f, 2);
        FlatWrite32(query + 36, bits);
        FlatWriteFloat32(query + 48, 1);
        FlatWriteFloat32(query + 52, 1);
        InvokeDirectCpu<hle::kNextMeshContact>(&cpu);
    }
    uint32_t seed = 0x67CC84;
    for (unsigned i = 0; i < 8192; ++i) {
        auto cpu = FixtureCpu(query, i & 1 ? 0x80000000u : 0);
        cpu.gpr[4] = output;
        const auto count = (i / 2) % 17;
        for (unsigned j = 1; j <= count; ++j) {
            seed = seed * 1664525u + 1013904223u;
            FlatWrite16(list + 2 * j, 1 + (seed >> 30));
        }
        FlatWrite16(list + 2 * (count + 1), 0);
        FlatWrite32(query + 28, list);
        for (unsigned j = 0; j < 4; ++j) {
            seed = seed * 1664525u + 1013904223u;
            if (i & 32) FlatWrite32(query + 36 + 4 * j, seed);
            else FlatWriteFloat32(query + 36 + 4 * j, j == 3 ? 1. : (int(seed >> 25) - 32) * .125);
        }
        InvokeDirectCpu<hle::kNextMeshContact>(&cpu);
    }
    return true;
}

void CheckRotationFixtures() {
    constexpr uint32_t output = 0x90016000u;
    const double values[]{0., -0., 65535., 65535.99999, -65536., 131078.125, -89.00000001,
                          300.999999, 0x1p-135, -0x1p-115, 0x1p-152, -0x1p-142};
    for (unsigned i = 0; i < 8192; ++i) {
        auto cpu = FixtureCpu(output + (i % 4), 0x80000000u);
        if (i == 12) cpu.gpr[3] = cpu.gpr[1] - 72;
        if (i == 13) cpu.gqr[0] = 0x00040004;
        cpu.gqr[3] = i % 997 ? 0x00050005 : 0x00040004;
        for (unsigned j = 1; j <= 3; ++j) {
            const auto angle = int((i * (11 + j) + 1) % 8192) - 4096;
            cpu.fpr[j].d = i < std::size(values) ? values[(i + j) % std::size(values)] : angle * 0.125;
        }
        if (i < std::size(values) || i % 41 == 0) {
            auto pair = cpu;
            pair.gpr[4] = i & 1 ? pair.gpr[3] : output + 8;
            InvokeDirectCpu<hle::kSinCosIndex>(&pair);
        }
        InvokeDirectCpu<hle::kRotateXYZ>(&cpu);
    }
}

bool CheckPlaneFixtures() {
    using namespace MemoryInline;
    constexpr uint32_t object = 0x90014000;
    const auto constants = FixtureCpu(object, 0).gpr[2] - 24552;
    FlatWriteFloat32(constants, 0.);
    FlatWriteFloat32(constants + 4, 1.);
    FlatWriteFloat32(constants + 8, -1.);
    uint32_t seed = 0xC003F1;
    unsigned planes = 0;
    for (unsigned i = 0; i < 16384; ++i) {
        auto cpu = FixtureCpu(object, i & 4 ? 0x80000000u : 0);
        cpu.gpr[4] = i & 1 ? object + 128 : 0;
        cpu.gpr[5] = i & 2 ? object + 144 : 0;
        if (i % 97 == 0) cpu.gpr[4] = object + 72;
        if (i % 131 == 0) cpu.gpr[5] = cpu.gpr[4];
        for (unsigned j = 0; j < 18; ++j) {
            seed = 1664525u * seed + 1013904223u;
            const auto value = i & 32 ? seed : (seed & 0x83FFFFFFu) | 0x3C000000u;
            FlatWrite32(object + 4 * j, i & 64 ? value : 0);
        }
        FlatWrite32(object + 72, (i >> 3) & 3);
        InvokeDirectCpu<hle::kNextOutsidePlane>(&cpu);
        if (cpu.gpr[3] > 6) return false;
        planes |= 1u << cpu.gpr[3];
    }
    // Equality with any boundary counts as inside. Then walk the
    // opposite pairs in order, resuming after each positive distance.
    for (unsigned i = 0; i <= 18; ++i) FlatWrite32(object + 4 * i, 0);
    FlatWriteFloat32(object, 1.);
    FlatWriteFloat32(object + 8, 1.);
    FlatWriteFloat32(object + 20, 1.);
    FlatWriteFloat32(object + 56, 1.);
    for (float radius : {1.f, 0.5f}) {
        FlatWriteFloat32(object + 68, radius);
        FlatWrite32(object + 72, 0);
        for (auto expected : {1u, 6u, 3u, 0u}) {
            auto cpu = FixtureCpu(object, 0);
            cpu.gpr[4] = object + 128;
            cpu.gpr[5] = object + 144;
            InvokeDirectCpu<hle::kNextOutsidePlane>(&cpu);
            if (radius == 1.f) {
                if (cpu.gpr[3]) return false;
                break;
            }
            if (cpu.gpr[3] != expected || (expected && FlatReadFloat32(object + 144) != 0.5)) return false;
        }
    }
    return planes == 0x7F;
}

void CheckMatrixFixtures() {
    using MemoryInline::FlatWrite32;
    const auto input = FixtureCpu(0x80005004, 0xB0000000u);
    for (auto pair : {hle::kAffineLastPair, input.gpr[13] - hle::kAffineArrayPairOffset}) {
        FlatWrite32(pair, 0);
        FlatWrite32(pair + 4, 0x3F800000u);
    }
    uint32_t seed = 0x41C62;
    for (unsigned i = 0; i < 4096; ++i) {
        auto cpu = input;
        cpu.gpr[4] = 0x90004FF8;
        cpu.gpr[5] = 0x80007000;
        switch ((i / 2) % 6) {
        case 1: cpu.gpr[5] = cpu.gpr[4]; break;
        case 2: cpu.gpr[5] = cpu.gpr[4] + 4; break;
        case 3: cpu.gpr[5] = cpu.gpr[3] + 32; break;
        case 4: cpu.gpr[5] = cpu.gpr[3] + 44; break;
        case 5: cpu.gpr[4] = cpu.gpr[5] = cpu.gpr[3] + 40; break;
        }
        for (unsigned j = 0; j < 15; ++j) {
            seed = 1664525u * seed + 1013904223u;
            const auto addr = j < 12 ? cpu.gpr[3] + 4 * j : cpu.gpr[4] + 4 * (j - 12);
            FlatWrite32(addr, i & 1 ? (seed & 0x83FFFFFFu) | 0x3C000000u : seed);
        }
        InvokeDirectCpu<hle::kTransformPoint>(&cpu);
    }
    for (unsigned i = 0; i < 2048; ++i) {
        auto cpu = input;
        const bool array = i >= 1024;
        const unsigned count = array ? 2 + i % 9 : 1;
        cpu.gpr[4] = 0x80006008;
        cpu.gpr[5] = 0x80007000;
        cpu.gpr[6] = count;
        cpu.ctr = 77;
        switch (i % 6) {
        case 1: cpu.gpr[5] = cpu.gpr[3]; break;
        case 2: cpu.gpr[5] = cpu.gpr[4]; break;
        case 3: cpu.gpr[5] = cpu.gpr[4] = cpu.gpr[3]; break;
        case 4: cpu.gpr[5] = cpu.gpr[4] + 8; break;
        }
        for (auto src : {cpu.gpr[3], cpu.gpr[4]}) {
            for (unsigned j = 0; j < 12 * count; ++j) {
                seed = 1664525u * seed + 1013904223u;
                // Alternate ordinary coordinates and arbitrary IEEE bits.
                FlatWrite32(src + j * 4, i & 1 ? (seed & 0x83FFFFFFu) | 0x3C000000u : seed);
            }
        }
        if (array) InvokeDirectCpu<hle::kConcatArray>(&cpu);
        else InvokeDirectCpu<hle::kConcat>(&cpu);
    }
}

bool CheckSwingSpin() {
    using namespace MemoryInline;
    constexpr uint32_t input = 0x90012000, player = input + 0x40, ball = input + 0x200;
    constexpr uint32_t control = input + 0x500, motion = input + 0x600;
    const auto base = FixtureCpu(input, 0);
    const auto state = base.gpr[13] - 23568;
    const auto previous = FlatRead32(state);
    FlatWrite32(state, control);
    FlatWrite32(control + 16, 0);
    FlatWrite32(input + 4, player);
    FlatWrite32(input + 12, motion);
    // The ball hasn't been hit yet. The handler records the chosen spin
    // without calling the flight update or notifying a live roster.
    FlatWrite32(ball + 476, 0);
    unsigned count = 0;
    for (const auto top : {0.f, .2f, 1.f}) {
        for (const auto slice : {0.f, .4f, 1.f}) {
            FlatWriteFloat32(player + 160, top);
            FlatWriteFloat32(player + 164, slice);
            for (const auto boundary : {0.f, .01f, 1.2f, 1.7f, 3.14f, 4.07f, 5.f, 6.28f}) {
                for (const auto range : {std::nextafter(boundary, -1.f), boundary, std::nextafter(boundary, 8.f)}) {
                    FlatWriteFloat32(motion + 17456, range);
                    const auto threshold = range * 3.f;
                    for (const auto area : {0.f, std::nextafter(threshold, -1.f), threshold,
                                            std::nextafter(threshold, 32.f), 32.f}) {
                        FlatWriteFloat32(motion + 17440, area);
                        FlatWrite32(input + 24, ball);
                        FlatWriteFloat32(input + 28, 2.f);
                        auto cpu = base;
                        func_80219F5C(&cpu);
                        const auto spin = tennis::SwingSpin(range, area, top, slice);
                        if (FlatRead32(input + 28) != std::bit_cast<uint32_t>(spin)) {
                            std::fprintf(stderr, "[probe] swing spin mismatch at %a radians, area %a, "
                                         "limits %a / %a: 0x%08x vs 0x%08x\n", range, area, top, slice,
                                         std::bit_cast<uint32_t>(spin), FlatRead32(input + 28));
                            return false;
                        }
                        ++count;
                    }
                }
            }
        }
    }
    FlatWrite32(state, previous);
    std::fprintf(stderr, "[probe] Swing spin decisions matched: %u\n", count);
    return true;
}

bool CheckShotFixtures() {
    using namespace MemoryInline;
    // Keep the embedded math tables intact until these checks have run.
    // All synthetic objects below are independent of the live roster.
    constexpr uint32_t input = 0x90010000, player = input + 0x40, ball = input + 0x200;
    constexpr uint32_t direction = input + 0x600, scene = input + 0x700;
    constexpr uint32_t state = scene + 0x100, sides = state + 0x200;
    auto base = FixtureCpu(input, 0xA0000000);
    base.gqr[3] = 0x00050005; // unsigned 16-bit conversion for SinFIdx and CosFIdx
    FlatWrite32(input + 4, player);
    FlatWrite32(base.gpr[13] - 23576, scene);
    FlatWrite32(scene + 36, state);
    FlatWrite32(state + 416, sides);
    for (unsigned slot = 0; slot < 4; ++slot) {
        FlatWrite32(player + 64, slot);
        for (unsigned role = 0; role < 4; ++role) {
            FlatWrite32(sides + 24 + slot * 4, role);
            for (unsigned human : {0u, 1u}) {
                FlatWrite32(player + 48, human);
                for (unsigned i = 0; i <= 40; ++i) {
                    auto cpu = base;
                    cpu.gpr[3] = player;
                    cpu.fpr[1].d = float(i) / 20;
                    if (i % 2) cpu.xer = 0;
                    InvokeDirectCpu<tennis::kSetPlayerSkill>(&cpu);
                }
                // The mod must match level-one human parameters without
                // changing the controller type or indexing a fifth slot.
                auto cpu = base;
                cpu.gpr[3] = player;
                cpu.fpr[1].d = 0.2f;
                tennis::SetHumanSkill(&cpu);
                if (FlatRead32(player + 48) != human || FlatRead32(player + 64) != slot) return false;
                if (!tennis::HasHumanSkill(player)) return false;
            }
        }
    }
    FlatWrite32(player + 48, 0);
    FlatWrite32(player + 64, 0);
    for (unsigned slot = 0; slot < 4; ++slot) FlatWrite32(sides + 24 + slot * 4, 0);
    FlatWriteFloat32(player + 144, .95f);
    FlatWriteFloat32(player + 148, .15f);
    FlatWriteFloat32(player + 152, 1.f);
    FlatWriteFloat32(player + 156, .05f);
    constexpr float angles[]{-3.1415927f, -1.5707965f, -1.5707964f, -1.5707963f, -.9f, -.01f,
                             0.f, .01f, .9f, 1.5707963f, 1.5707964f, 1.5707965f, 3.1415927f};
    for (unsigned hand : {0u, 1u}) {
        for (float depth : {-150.f, -36.f, 0.f, 12.f, 60.f, 160.f}) {
            FlatWriteFloat32(ball + 16, depth);
            for (float face : angles) {
                for (float tilt : angles) {
                    auto cpu = base;
                    cpu.gpr[4] = direction;
                    cpu.gpr[5] = hand;
                    cpu.gpr[6] = ball + 8;
                    cpu.fpr[1].d = face;
                    cpu.fpr[2].d = tilt;
                    InvokeDirectCpu<tennis::kReturnDirection>(&cpu);
                    const auto x = FlatReadFloat32(direction), z = FlatReadFloat32(direction + 8);
                    if (FlatReadFloat32(direction + 4) != 0 || !(std::abs(x*x + z*z - 1) < .00001f))
                        return false;
                }
            }
        }
    }
    // Force speed limits, a stationary ball and a flight already in phase 4.
    for (float vx : {-100.f, -2.f, 0.f, 1.25f, 8.f})
        for (float vy : {-1.f, 0.f, 1.f, 7.f})
            for (float vz : {-10.f, -3.f, 0.f, 1.5f, 3.f})
                for (unsigned phase : {0u, 3u, 4u, 5u, ~0u}) {
                    auto cpu = base;
                    cpu.gpr[3] = ball;
                    cpu.gpr[4] = direction;
                    cpu.gpr[5] = player;
                    FlatWriteFloat32(direction, vx);
                    FlatWriteFloat32(direction + 4, vy);
                    FlatWriteFloat32(direction + 8, vz);
                    FlatWrite32(ball + 452, phase);
                    FlatWrite32(ball + 456, 0xAA55AA55);
                    FlatWrite32(ball + 468, 0x1234);
                    InvokeDirectCpu<tennis::kSetBallVelocity>(&cpu);
                    if (FlatRead32(ball + 456) != 0xAA55AA51 || FlatRead32(ball + 468) != 0x1234 ||
                        FlatRead32(ball + 452) != (phase == 4 ? 4u : 3u)) return false;
                }
    // This reference vector is normally initialized at boot. Include
    // vertical and motionless shots, where the old rotation must survive.
    FlatWriteFloat32(tennis::kSpinReference, 0.f);
    FlatWriteFloat32(tennis::kSpinReference + 4, 1.f);
    FlatWriteFloat32(tennis::kSpinReference + 8, 0.f);
    for (float vx : {-1.f, 0.f, 2.f})
        for (float vy : {-3.f, 0.f, .75f})
            for (float vz : {-4.f, 0.f, .125f, 5.f})
                for (unsigned side : {0u, 1u})
                    for (float spin : {-1.f, -.3f, -.001f, -0.f, 0.f, .001f, .4f, 1.f}) {
                        auto cpu = base;
                        cpu.gpr[3] = ball;
                        cpu.fpr[1].d = spin;
                        FlatWriteFloat32(ball + 440, vx);
                        FlatWriteFloat32(ball + 444, vy);
                        FlatWriteFloat32(ball + 448, vz);
                        FlatWrite32(ball + 492, side);
                        for (unsigned i = 0; i < 4; ++i) FlatWriteFloat32(ball + 524 + i * 4, 9.f);
                        InvokeDirectCpu<tennis::kSetBallSpin>(&cpu);
                        const float curve = vx == 0 && vz == 0 ? 9.f : spin >= 0 ? 0.f : side ? spin : -spin;
                        if (FlatReadFloat32(ball + 536) != curve) return false;
                    }
    FlatWriteFloat32(direction, .6f);
    FlatWriteFloat32(direction + 4, 0.f);
    FlatWriteFloat32(direction + 8, -.8f);
    for (unsigned slot = 0; slot < 4; ++slot) {
        FlatWrite32(player + 64, slot);
        FlatWrite32(sides + 24 + 4 * slot, slot & 1);
        for (float height : {-1.f, 0.f, 6.f, 10.f, 20.f, 25.f})
            for (float depth : {-150.f, -125.f, -70.f, -10.f, 0.f, 10.f, 35.f, 125.f, 170.f})
                for (float power : {0.f, .33f, .5f, 1.f})
                    for (float lift : {0.f, .1f, .5f, 1.f}) {
                        auto cpu = base;
                        cpu.gpr[4] = ball;
                        cpu.gpr[5] = direction;
                        cpu.fpr[1].d = power;
                        cpu.fpr[2].d = lift;
                        FlatWriteFloat32(ball + 12, height);
                        FlatWriteFloat32(ball + 16, depth);
                        FlatWrite32(ball + 452, slot == 2 ? 4 : 7);
                        FlatWrite32(ball + 456, 0xFFFFFFFF);
                        FlatWrite32(ball + 460, 3);
                        FlatWrite32(ball + 464, 60);
                        FlatWrite32(ball + 476, 0);
                        InvokeDirectCpu<tennis::kLaunchReturn>(&cpu);
                        if (FlatRead32(ball + 476) != player || FlatRead32(ball + 464) ||
                            FlatRead32(ball + 452) != (slot == 2 ? 4u : 3u)) return false;
                    }
    }
    return true;
}

void CheckVelocityFixtures() {
    // A synthetic, nonlinear table exercises all four axes without a disc.
    const auto input = FixtureCpu(0x80004000, 0xA0000000u);
    using MemoryInline::FlatWriteFloat32;
    FlatWriteFloat32(input.gpr[2] - 22000, 0.5f);
    FlatWriteFloat32(input.gpr[2] - 21996, 2.f);
    for (int i = 0; i < 81; ++i) {
        FlatWriteFloat32(tennis::kReturnTable + i * 8, (i * i % 41 - 20) / 7.f);
        FlatWriteFloat32(tennis::kReturnTable + i * 8 + 4, (i * 17 % 23 - 11) / 3.f);
    }
    constexpr float values[]{0.f, 0.125f, 0.49999997f, 0.5f, 0.50000006f, 0.87f, 1.f};
    for (float depth : {0.f, 0.15f, 0.5f, 0.75f, 1.f, 1.15f})
        for (float lift : values)
            for (float power : values)
                for (float height : values) {
                    auto cpu = input;
                    cpu.fpr[1].d = depth;
                    cpu.fpr[2].d = lift;
                    cpu.fpr[3].d = power;
                    cpu.fpr[4].d = height;
                    InvokeDirectCpu<tennis::kReturnVelocity>(&cpu);
                }
}

bool CheckCandidateFixtures() {
    using MemoryInline::FlatRead32;
    using MemoryInline::FlatWrite32;
    constexpr uint32_t player = 0x80004000, list = 0x80004100, entries = 0x80004200;
    constexpr uint32_t ball = 0x90006000;
    constexpr unsigned slots = 11;
    FlatWrite32(player + 0xC4, list);
    FlatWrite32(list, entries);
    FlatWrite32(list + 4, entries + 4 * (slots - 1));
    // Vary every wrap point, occupancy, removal location and saved cursor.
    for (unsigned start = 0; start < slots; ++start) {
        const auto at = [=](unsigned i) { return entries + 4 * ((start + i) % slots); };
        for (unsigned size = 0; size < slots; ++size) {
            for (unsigned index = 0; index <= size; ++index) {
                const auto candidate = ball + 4 * index;
                for (unsigned cursor = 0; cursor <= size; ++cursor) {
                    for (unsigned op = 0; op < 3; ++op) {
                        const bool add = op == 0;
                        const bool keep = op == 1;
                        const bool exists = index < size;
                        const auto assigned = cursor % 2 ? ball : candidate;
                        const auto fallback = cursor % 3 ? 0u : candidate;
                        FlatWrite32(player + 0xC8, assigned);
                        FlatWrite32(player + 0xCC, fallback);
                        FlatWrite32(list + 8, at(0));
                        FlatWrite32(list + 12, at(size));
                        FlatWrite32(list + 16, at(cursor));
                        for (unsigned i = 0; i < slots; ++i) FlatWrite32(at(i), i < size ? ball + 4 * i : 0);
                        auto cpu = FixtureCpu(player, (start + cursor) % 2 ? 0x80000000u : 0);
                        cpu.gpr[4] = candidate;
                        cpu.gpr[5] = keep;
                        if (add) InvokeDirectCpu<tennis::kAddCandidate>(&cpu);
                        else InvokeDirectCpu<tennis::kRemoveCandidate>(&cpu);

                        const auto count = add ? size + (!exists && size < slots - 1) : size - exists;
                        const auto saved = cursor - (!add && exists && cursor > index);
                        const auto expected = add ? fallback : keep ? (exists ? candidate : fallback) :
                                              (candidate == fallback ? 0u : fallback);
                        if (FlatRead32(list + 12) != at(count) || FlatRead32(list + 16) != at(saved) ||
                            FlatRead32(player + 0xC8) != (!add && assigned == candidate ? 0 : assigned) ||
                            FlatRead32(player + 0xCC) != expected) return false;
                        for (unsigned i = 0; i < count; ++i) {
                            const auto entry = ball + 4 * (i + (!add && i >= index));
                            if (FlatRead32(at(i)) != entry) return false;
                        }
                    }
                }
            }
        }
    }
    return true;
}

bool CheckInterceptFixtures() {
    using namespace tennis;
    using MemoryInline::FlatWrite32;
    using MemoryInline::FlatWriteFloat32;
    constexpr uint32_t player = 0x80004000, movement = 0x80004400, ball = 0x90006000;
    constexpr uint32_t context = 0x80005000, manager = 0x80005100, formation = 0x80005300;
    const auto input = FixtureCpu(movement, 0);
    FlatWrite32(input.gpr[13] - 23576, context);
    FlatWrite32(context + 0x24, manager);
    FlatWrite32(manager + 0x1A0, formation);
    FlatWrite32(movement + 4, player);
    FlatWrite32(player + 0x40, 2);
    FlatWrite32(player + 0xC8, ball);
    FlatWrite32(ball + 0x1D0, 70);
    // Populate the small-data constants used by the translated math routines.
    FlatWriteFloat32(input.gpr[2] - 22144, 0.25);
    FlatWriteFloat32(input.gpr[2] - 22208, 0);
    FlatWriteFloat32(input.gpr[2] - 31588, 0.5);
    FlatWriteFloat32(input.gpr[2] - 31584, 3);
    MemoryInline::FlatWriteFloat64(input.gpr[2] - 22104, 4503601774854144.0);

    constexpr uint32_t first = movement + kFirstPrediction;
    constexpr uint32_t prior = movement + 88;
    constexpr uint32_t last = movement + kLastFrontPrediction;
    FlatWriteFloat32(movement + 8, -13);
    FlatWriteFloat32(movement + 16, 26);
    for (unsigned flags = 0; flags < 4; ++flags) {
        FlatWrite32(formation + 0x18 + 2 * 4, flags);
        for (const auto forced : {0u, 1u}) {
            FlatWrite32(movement + kForceFirstPrediction, forced);
            for (int selected = 0; selected <= 11; ++selected) {
                for (int i = 0; i <= 10; ++i) {
                    const auto sample = first - kPredictionStride * i;
                    // A 3-4-5 triangle with either 19 or 21 ticks left.
                    FlatWriteFloat32(sample, -10);
                    FlatWriteFloat32(sample + 8, 30);
                    FlatWriteFloat32(sample + 12, i < selected ? (i % 2 ? 70 : 89) : 91);
                }
                auto cpu = FixtureCpu(movement, selected % 2 ? 0x80000000u : 0);
                FlatWrite32(movement + kChosenPrediction, prior);
                InvokeDirectCpu<kSelectIntercept>(&cpu);
                const auto expected = !(flags & 2) ? prior : forced ? first :
                                      selected > 10 ? last : first - kPredictionStride * selected;
                if (MemoryInline::FlatRead32(movement + kChosenPrediction) != expected) return false;
            }
        }
    }
    // No current ball. Skip an expired, zero-distance prediction, then take
    // the next one even though the player's X and Z already match it.
    FlatWrite32(player + 0xC8, 0);
    FlatWrite32(player + 0xCC, 0);
    constexpr uint32_t empty = 0x80004100;
    FlatWrite32(player + 0xC4, empty);
    FlatWrite32(empty + 8, 0);
    FlatWrite32(empty + 12, 0);
    FlatWrite32(movement + kForceFirstPrediction, 0);
    for (unsigned i = 0; i < 2; ++i) {
        const auto sample = first - kPredictionStride * i;
        FlatWriteFloat32(sample, -13);
        FlatWriteFloat32(sample + 8, 26);
        FlatWriteFloat32(sample + 12, i);
    }
    auto cpu = input;
    InvokeDirectCpu<kSelectIntercept>(&cpu);
    return MemoryInline::FlatRead32(movement + kChosenPrediction) == first - kPredictionStride;
}

bool CheckMovementFixtures() {
    using namespace tennis;
    using MemoryInline::FlatWrite32;
    using MemoryInline::FlatWriteFloat32;
    constexpr uint32_t move = 0x90100000, actor = move + 1024, vtable = move + 1536;
    constexpr uint32_t context = move + 2048, manager = move + 2200, lineup = move + 2700;
    constexpr uint32_t roster = move + 3000, partner = move + 3100, partner_move = move + 3300;
    constexpr uint32_t court = move + 3600, objects = move + 3800, settings = move + 3900;
    constexpr uint32_t first = move + kFirstPrediction;
    const auto init = FixtureCpu(move, 0);
    FlatWrite32(init.gpr[13] - 23576, context);
    FlatWrite32(init.gpr[13] - 23568, settings);
    FlatWrite32(context + 24, roster);
    FlatWrite32(context + 36, manager);
    FlatWrite32(context + 40, court);
    FlatWrite32(court + 76, objects); // no obstacles in these cases
    FlatWrite32(manager + 416, lineup);
    FlatWrite32(roster + 4, partner);
    FlatWrite32(partner + 12, partner_move);
    FlatWriteFloat32(partner_move + 8, 25);
    FlatWriteFloat32(partner_move + 16, 125);
    FlatWrite32(vtable + 72, 0x80218664);
    FlatWrite32(actor + 64, 2);
    FlatWrite32(actor + 200, move + 4096);
    FlatWrite32(move + 4096 + 464, 70);
    const struct Constant { unsigned offset; float value; } constants[] = {
        {31588, .5f}, {31584, 3}, {26664, .5f}, {26660, 3}, {22216, 1}, {22208, 0},
        {22148, .5f}, {22144, .25f}, {22088, 5.75f}, {22084, 11.5f}, {22080, 4},
        {22076, 180}, {22072, .995f}, {22068, -.005f}, {22064, 8}, {22060, .01f},
        {22056, .075f}, {22052, .4f},
    };
    for (const auto [offset, value] : constants) FlatWriteFloat32(init.gpr[2] - offset, value);
    MemoryInline::FlatWriteFloat64(init.gpr[2] - 22104, 4503601774854144.0);
    for (unsigned i = 0; i < 1024; ++i) {
        auto cpu = FixtureCpu(move, i % 2 ? 0x80000000u : 0u);
        cpu.gpr[4] = i & 1u;
        std::memset(Memory::GetPointer(move, 860), 0, 860);
        FlatWrite32(move, vtable);
        FlatWrite32(move + 4, actor);
        FlatWrite32(lineup + 32, i % 4);
        FlatWrite32(settings + 8, i & 4);
        FlatWrite32(move + kChosenPrediction, first);
        FlatWrite32(move + kForceFirstPrediction, (i & 8) != 0);
        FlatWrite32(move + 760, i % 7 - 2);
        FlatWriteFloat32(move + 744, .25);
        const float depth = i < 4 ? 72.f : (i * 17 % 168) + .25f;
        FlatWriteFloat32(move + 16, depth);
        FlatWriteFloat32(move + 84, depth);
        FlatWriteFloat32(first + 8, depth);
        if (i >= 4) {
            FlatWriteFloat32(move + 8, (int(i % 101) - 50) * .9);
            FlatWriteFloat32(move + 76, (int(i % 63) - 31) * .25);
            FlatWriteFloat32(move + 732, (int(i % 9) - 4) * .1);
            FlatWriteFloat32(move + 736, (int(i % 7) - 3) * .15);
            FlatWriteFloat32(move + 740, (int(i % 19) - 9) * .025);
            FlatWriteFloat32(first, (int(i % 41) - 20) * .5);
            FlatWriteFloat32(first + 8, i * 31 % 160);
            FlatWriteFloat32(first + 12, i % 512);
        }
        InvokeDirectCpu<kMovePlayer>(&cpu);
        if (i < 4 && MemoryInline::FlatReadFloat32(move + 84) != ((i & 2) ? 62.5 : 72.0)) return false;
    }
    // The middle player keeps the original slot while recovering to their
    // independent home, even when that slot is marked as a front player.
    FlatWrite32(settings + 8, 0);
    FlatWrite32(move + kForceFirstPrediction, 1);
    for (auto at : {move + 16, move + 84, first + 8}) FlatWriteFloat32(at, 72);
    FlatWriteFloat32(move + 740, 0);
    auto cpu = init;
    MovePlayer(&cpu, Formation::Independent);
    return MemoryInline::FlatRead32(actor + 64) == 2 && MemoryInline::FlatReadFloat32(move + 84) == 72;
}

} // namespace

bool CheckTennisTargetFixtures(hw::GxInterface& gx) {
    // This command owns an empty guest address space and never boots the game.
    constexpr uint32_t player = 0x80004000, list = 0x80004100, entries = 0x80004200;
    constexpr uint32_t unmapped = 0x70000000;
    constexpr uint32_t a = 0x80006000, b = 0x90004000, c = 0x00008000;
    struct Case {
        const char* name;
        uint32_t assigned, begin, end, first, fallback, expected;
    };
    constexpr Case cases[] = {
        {"assigned with inaccessible list", a, entries, entries + 8, b, c, a},
        {"first of two candidates", 0, entries, entries + 8, b, c, b},
        {"fallback with empty list", 0, unmapped, unmapped, 0, c, c},
        {"fallback with null first candidate", 0, entries, entries + 8, 0, c, c},
        {"empty list without fallback", 0, unmapped, unmapped, 0, 0, 0},
        {"null first candidate without fallback", 0, entries, entries + 8, 0, 0, 0},
    };
    for (const auto& test : cases) {
        MemoryInline::FlatWrite32(player + 0xC4, test.assigned ? unmapped : list);
        MemoryInline::FlatWrite32(player + 0xC8, test.assigned);
        MemoryInline::FlatWrite32(player + 0xCC, test.fallback);
        MemoryInline::FlatWrite32(list + 8, test.begin);
        MemoryInline::FlatWrite32(list + 12, test.end);
        MemoryInline::FlatWrite32(entries, test.first);
        MemoryInline::FlatWrite32(entries + 4, a);
        for (const auto xer : {0u, 0x80000000u}) {
            const auto input = FixtureCpu(player, xer);
            CpuContext ball = input, position = input;
            InvokeDirectCpu<tennis::kPlayerBall>(&ball);
            InvokeDirectCpu<tennis::kPlayerBallPosition>(&position);
            if (ball.gpr[3] != test.expected ||
                position.gpr[3] != (test.expected ? test.expected + 8 : 0x804A4770u)) {
                std::fprintf(stderr, "[probe] failed Tennis target fixture: %s\n", test.name);
                return false;
            }
        }
    }
    CheckRotationFixtures();
    CheckSquareRootFixtures();
    CheckTransformUploads(gx);
    if (!CheckSwingSpin() || !CheckShotFixtures()) {
        std::fputs("[probe] failed Tennis aim or launch fixture\n", stderr);
        return false;
    }
    if (!CheckCandidateFixtures()) {
        std::fputs("[probe] failed Tennis candidate fixture\n", stderr);
        return false;
    }
    if (!CheckInterceptFixtures()) {
        std::fputs("[probe] failed Tennis interception fixture\n", stderr);
        return false;
    }
    if (!CheckMovementFixtures()) {
        std::fputs("[probe] failed Tennis movement fixture\n", stderr);
        return false;
    }
    CheckVelocityFixtures();
    CheckMatrixFixtures();
    if (!CheckMeshFixtures()) {
        std::fputs("[probe] failed mesh contact fixtures\n", stderr);
        return false;
    }
    if (!CheckPlaneFixtures()) {
        std::fputs("[probe] failed camera plane fixtures\n", stderr);
        return false;
    }
    return CheckTennisTargetCoverage();
}

} // namespace sportscompiled::probe
