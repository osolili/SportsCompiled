#include "hle/mesh.h"

#include "guest_abi/guest_abi.h"

#include <algorithm>
#include <bit>
#include <cmath>

extern "C" void func_801BCC84(CpuContext*);

namespace sportscompiled::hle {
namespace {

struct Projection {
    uint32_t normal;
    float y_term, xy_term, normal_z, dot;
};

} // namespace

void NextMeshContact(CpuContext* cpu) {
    using namespace MemoryInline;
    auto& r = cpu->gpr;
    auto& f = cpu->fpr;
    const auto query = r[3], stack = r[1] - 112;
    const auto output = r[4];
    auto cursor = FlatRead32(query + 28) + 2;
    auto index = FlatRead16(cursor);
    // The output is normally a separate contact record. Its depth may
    // be written even for a rejected face. Preserve the guest store
    // ordering for callers that place it over the query itself.
    if (!index || ((output - query) & 0x1FFFFFFFu) < 56 || ((query - output) & 0x1FFFFFFFu) < 18)
        return func_801BCC84(cpu);

    const auto mesh = FlatRead32(query);
    const auto vertices = FlatRead32(mesh), normals = FlatRead32(mesh + 4);
    const auto triangles = FlatRead32(mesh + 8);
    if (!normals) return func_801BCC84(cpu);

    // Within this range every input is a multiple of 2^-61. All products
    // and sums stay in the normal binary32 range or are zero. This lets
    // us use single-precision FMA directly. Replay exceptional inputs
    // through the translation before committing any guest writes.
    bool valid = true;
    const auto read = [&](uint32_t at) {
        constexpr auto min = std::bit_cast<uint32_t>(0x1p-38f);
        constexpr auto limit = std::bit_cast<uint32_t>(0x1p57f);
        const auto bits = FlatRead32(at);
        const auto mag = bits & 0x7FFFFFFFu;
        if (mag && (mag < min || mag >= limit)) valid = false;
        return std::bit_cast<float>(bits);
    };
    // Keep the intermediate terms. The original leaves different registers
    // live depending on which edge excluded the sphere.
    const auto project = [&](uint32_t normal, float x, float y, float z) -> Projection {
        const auto y_term = y * read(normal + 4);
        const auto xy = std::fma(x, read(normal), y_term);
        const auto nz = read(normal + 8);
        return {normal, y_term, xy, nz, std::fma(z, nz, xy)};
    };
    const auto cx = read(query + 36), cy = read(query + 40);
    const auto cz = read(query + 44), radius = read(query + 48);
    float x, y, z, vx, length = 0, last_edge = 0;
    Projection first{}, second{}, third{}, face{};
    const auto zero = read(r[2] - 24612);
    float depth = 0, limit = 0, closest = 0;
    uint32_t hit = 0;
    unsigned reached;
    do {
        const auto triangle = triangles + 16 * index;
        const auto vertex = vertices + 12 * FlatRead16(triangle + 4);
        vx = read(vertex);
        x = cx - vx;
        y = cy - read(vertex + 4);
        z = cz - read(vertex + 8);
        const auto edge = [&](unsigned offset) {
            return project(normals + 12 * FlatRead16(triangle + offset), x, y, z);
        };
        // The first two edge planes pass through the reference
        // vertex. The opposite edge uses the stored triangle length.
        reached = 1;
        first = edge(8);
        if (first.dot >= radius) continue;
        reached = 2;
        second = edge(10);
        if (second.dot >= radius) continue;
        reached = 3;
        third = edge(12);
        length = read(triangle);
        last_edge = third.dot - length;
        if (last_edge >= radius) continue;

        reached = 4;
        face = edge(6);
        depth = radius - face.dot;
        if (depth < zero) continue;
        limit = read(mesh + 16);
        if (depth > limit) continue;

        // A tie goes to the last edge, which also changes f7 on return.
        closest = std::max(last_edge, std::max(first.dot, second.dot));
        if (closest <= zero) {
            hit = triangle;
            break;
        }
        // The original handles contacts outside the face. Reaching this
        // case guarantees it will overwrite the skipped temporary state.
        if (valid) FlatWrite32(query + 28, cursor - 2);
        return func_801BCC84(cpu);
    } while ((index = FlatRead16(cursor += 2)));

    // Commit the last values written by each stage. A rejected face or
    // edge from an earlier triangle may still be visible to the caller.
    if (!valid) return func_801BCC84(cpu);
    FlatWrite32(query + 28, cursor);
    FlatWriteRam32(stack, r[1]);
    FlatWriteRam32(stack + 116, cpu->lr);
    for (unsigned i = 0; i < 4; ++i) FlatWriteRam32(stack + 48 + 4 * i, r[28 + i]);
    FlatWriteRamFloat32KnownSingle(stack + 24, x);
    FlatWriteRamFloat32KnownSingle(stack + 28, y);
    FlatWriteRamFloat32KnownSingle(stack + 32, z);
    FlatWriteRamFloat32KnownSingle(stack + 12, first.dot);
    if (second.normal) {
        r[6] = second.normal;
        FlatWriteRamFloat32KnownSingle(stack + 16, second.dot);
    }
    if (third.normal) {
        r[7] = third.normal;
        f[5].d = third.y_term;
        f[6].d = last_edge;
        FlatWriteRamFloat32KnownSingle(stack + 20, last_edge);
    }
    r[0] = cpu->lr;
    r[3] = 0;
    r[4] = first.normal;
    r[5] = normals;
    f[0].d = reached == 1 ? first.normal_z : second.dot;
    f[1].d = first.dot;
    f[2].d = reached == 1 ? first.y_term : reached == 2 ? second.xy_term : length;
    f[3].d = reached == 1 ? vx : reached == 2 ? second.y_term : third.dot;
    f[4].d = reached == 3 ? third.xy_term : cx;
    f[7].d = radius;
    f[8].d = z;
    f[9].d = y;
    f[10].d = x;
    if (face.normal) {
        FlatWriteRamFloat32KnownSingle(stack + 8, face.dot);
        FlatWriteFloat32KnownSingle(output + 12, depth);
        if (reached == 4) {
            f[2].d = depth < zero ? face.dot : limit;
            f[3].d = depth;
            f[4].d = face.y_term;
        }
    }
    if (hit) {
        if (last_edge == closest) f[7].d = last_edge;
        f[0].d = face.normal_z;
        r[3] = 1;
        for (unsigned i = 0; i < 3; ++i) FlatWrite32(output + 4 * i, FlatRead32(face.normal + 4 * i));
        FlatWrite16(output + 16, FlatRead16(hit + 14));
        SetCRFloatResident(cpu->cr, 0, closest, zero);
        cpu->cr = PpcCrLogicalResident(cpu->cr, 7u, 2u, 0u, 2u);
    } else {
        SetCRResident(cpu->cr, cpu->xer, 0, 0, 0);
    }
}

} // namespace sportscompiled::hle
