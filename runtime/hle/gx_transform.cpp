#include "hle/gx_transform.h"

#include "guest_abi/guest_abi.h"

#include <array>
#include <bit>
#include <cstring>

extern "C" void func_800E327C(CpuContext*);
extern "C" void func_800E32F8(CpuContext*);
extern "C" void func_800E33A4(CpuContext*);

namespace sportscompiled::hle {
namespace {

constexpr uint32_t kFifo = 0xCC008000;
constexpr uint32_t kFifoBase = 0xCC010000;

void PutWord(uint8_t* dst, uint32_t word) {
    const auto be = __builtin_bswap32(word);
    std::memcpy(dst, &be, sizeof(be));
}

// Send the header and all rows together. The same FIFO still handles
// detached display lists, partial commands and writes from callbacks.
template<unsigned Words>
void Submit(CpuContext* cpu, const uint8_t* matrix, uint32_t address) {
    std::array<uint8_t, 5 + Words * 4> packet;
    auto& r = cpu->gpr;
    r[0] = ((Words - 1) << 16) | address;
    r[4] = kFifo;
    packet[0] = 0x10;
    PutWord(packet.data() + 1, r[0]);
    auto* values = packet.data() + 5;
    auto& f = cpu->fpr;
    if constexpr (Words == 9) {
        // Normals omit the translation column. The third component of
        // each row uses lfs/stfs, with different rounding from a PSQ pair.
        for (unsigned row = 0; row < 3; ++row) {
            f[5 - row * 2].d = PpcLoadPairPsqFloatFromHostInline(matrix + 16 * row);
            f[4 - row * 2].d = MemoryInline::FlatReadFloat32(r[3] + 16 * row + 8);
            PpcStorePairPsqFloatToHostInline(values + 12 * row, f[5 - row * 2].d);
            PutWord(values + 12 * row + 8, std::bit_cast<uint32_t>(static_cast<float>(f[4 - row * 2].d)));
        }
    } else {
        for (unsigned pair = 0; pair < Words / 2; ++pair) {
            auto& reg = f[Words / 2 - 1 - pair];
            reg.d = PpcLoadPairPsqFloatFromHostInline(matrix + pair * 8);
            PpcStorePairPsqFloatToHostInline(values + pair * 8, reg.d);
        }
    }
    GX_HLE_FIFO_WriteBurst(packet.data(), packet.size());
}

const uint8_t* ReadMatrix(CpuContext* cpu, unsigned bytes) {
    if (cpu->gqr[0]) return nullptr;
    return MemoryInline::ResolveRangeHost(cpu->gpr[3], 0, bytes, true, false);
}

} // namespace

void LoadPosMtxImm(CpuContext* cpu) {
    const auto* matrix = ReadMatrix(cpu, 48);
    if (!matrix) [[unlikely]] return func_800E327C(cpu);
    cpu->gpr[5] = kFifoBase;
    Submit<12>(cpu, matrix, cpu->gpr[4] * 4);
}

void LoadNrmMtxImm(CpuContext* cpu) {
    const auto* matrix = ReadMatrix(cpu, 44);
    if (!matrix) [[unlikely]] return func_800E32F8(cpu);
    cpu->gpr[5] = kFifoBase;
    Submit<9>(cpu, matrix, 0x400 + cpu->gpr[4] * 3);
}

void LoadTexMtxImm(CpuContext* cpu) {
    auto& r = cpu->gpr;
    const auto type = r[5];
    const auto* matrix = ReadMatrix(cpu, type ? 32 : 48);
    if (!matrix || type > 1) [[unlikely]] return func_800E33A4(cpu);
    SetCRResident(cpu->cr, cpu->xer, 0, static_cast<int32_t>(type), 0);
    r[7] = r[4] < 64 ? r[4] * 4 : 0x500 + (r[4] - 64) * 4;
    r[6] = type ? 7 : 11;
    r[5] = r[6] << 16;
    if (type) Submit<8>(cpu, matrix, r[7]);
    else Submit<12>(cpu, matrix, r[7]);
}

} // namespace sportscompiled::hle
