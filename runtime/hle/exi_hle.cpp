#include "hle/exi_hle.h"

#include "guest_abi/memory_access.h"

#include <algorithm>

namespace sportscompiled::hle {

namespace {

constexpr uint32_t kExiDevExt = 0;
constexpr uint32_t kExiFreq1Mhz = 0;

uint32_t ChannelBase(uint32_t chan) noexcept {
    return hw::ExiController::kBaseAddress +
           chan * hw::ExiController::kChannelStride;
}

} // namespace

void (*ExiHle::LookupHandler(uint32_t address) noexcept)(CpuContext*) {
    switch (address) {
    case kAddrImm:
        return &InvokeImm;
    case kAddrImmEx:
        return &InvokeImmEx;
    case kAddrDma:
        return &InvokeDma;
    case kAddrSync:
        return &InvokeSync;
    case kAddrProbeInternal:
        return &InvokeProbeInternal;
    case kAddrAttach:
        return &InvokeAttach;
    case kAddrDetach:
        return &InvokeDetach;
    case kAddrSelect:
        return &InvokeSelect;
    case kAddrDeselect:
        return &InvokeDeselect;
    case kAddrLock:
        return &InvokeLock;
    case kAddrUnlock:
        return &InvokeUnlock;
    case kAddrGetId:
        return &InvokeGetId;
    default:
        return nullptr;
    }
}

bool ExiHle::Lock(uint32_t chan, uint32_t dev) noexcept {
    if (chan >= state_.size() || state_[chan].locked) {
        return false;
    }
    state_[chan].locked = true;
    state_[chan].dev = dev;
    return true;
}

bool ExiHle::Unlock(uint32_t chan) noexcept {
    if (chan >= state_.size() || !state_[chan].locked) {
        return false;
    }
    state_[chan].locked = false;
    return true;
}

bool ExiHle::Select(uint32_t chan, uint32_t dev, uint32_t freq) noexcept {
    if (chan >= state_.size() || state_[chan].selected || dev > 2u) {
        return false;
    }
    if (chan != 2u && (!state_[chan].locked || state_[chan].dev != dev)) {
        return false;
    }
    if (chan < 2u && dev == kExiDevExt) {
        return false;
    }
    state_[chan].selected = true;
    uint32_t cpr = controller_.ChannelCpr(chan);
    cpr &= hw::ExiController::kCprExiIntMask | hw::ExiController::kCprTcIntMask |
           hw::ExiController::kCprExtIntMask;
    cpr |= ((1u << dev) << 7u) | ((freq & 0x7u) << 4u);
    controller_.Write32(ChannelBase(chan) + 0x00u, cpr);
    return true;
}

bool ExiHle::Deselect(uint32_t chan) noexcept {
    if (chan >= state_.size() || !state_[chan].selected) {
        return false;
    }
    state_[chan].selected = false;
    uint32_t cpr = controller_.ChannelCpr(chan);
    cpr &= hw::ExiController::kCprExiIntMask | hw::ExiController::kCprTcIntMask |
           hw::ExiController::kCprExtIntMask;
    controller_.Write32(ChannelBase(chan) + 0x00u, cpr);
    return true;
}

bool ExiHle::Imm(uint32_t chan, uint32_t buf, int32_t len, uint32_t type) noexcept {
    if (chan >= state_.size() || !state_[chan].selected || len <= 0 || len > 4) {
        return false;
    }
    const uint32_t base = ChannelBase(chan);
    if (type != hw::ExiController::kTransferRead) {
        uint32_t word = 0;
        for (int32_t i = 0; i < len; ++i) {
            word |= static_cast<uint32_t>(
                        MemoryInline::Read8Slow(buf + static_cast<uint32_t>(i)))
                    << ((3 - i) * 8);
        }
        controller_.Write32(base + 0x10u, word);
    }
    state_[chan].pending_read_buf = (type != hw::ExiController::kTransferWrite) ? buf : 0u;
    state_[chan].pending_read_len =
        (type != hw::ExiController::kTransferWrite) ? static_cast<uint32_t>(len) : 0u;

    const uint32_t cr = hw::ExiController::kCrTstart |
                        ((type & 0x3u) << hw::ExiController::kCrRwShift) |
                        ((static_cast<uint32_t>(len - 1) & 0x3u) << hw::ExiController::kCrTlenShift);
    controller_.Write32(base + 0x0Cu, cr);
    return true;
}

bool ExiHle::ImmEx(uint32_t chan, uint32_t buf, int32_t len, uint32_t type) noexcept {
    while (len > 0) {
        const int32_t chunk = std::min<int32_t>(len, 4);
        if (!Imm(chan, buf, chunk, type) || !Sync(chan)) {
            return false;
        }
        buf += static_cast<uint32_t>(chunk);
        len -= chunk;
    }
    return true;
}

bool ExiHle::Dma(uint32_t chan, uint32_t buf, int32_t len, uint32_t type) noexcept {
    if (chan >= state_.size() || !state_[chan].selected || len < 0) {
        return false;
    }
    state_[chan].pending_read_buf = 0u;
    state_[chan].pending_read_len = 0u;
    const uint32_t base = ChannelBase(chan);
    controller_.Write32(base + 0x04u, buf & ~31u);
    controller_.Write32(base + 0x08u, static_cast<uint32_t>(len));
    const uint32_t cr = hw::ExiController::kCrTstart | hw::ExiController::kCrDma |
                        ((type & 0x3u) << hw::ExiController::kCrRwShift);
    controller_.Write32(base + 0x0Cu, cr);
    return true;
}

bool ExiHle::Sync(uint32_t chan) noexcept {
    if (chan >= state_.size() || !state_[chan].selected) {
        return false;
    }
    const uint32_t base = ChannelBase(chan);
    uint32_t cr = 0;
    if (!controller_.Read32(base + 0x0Cu, cr) || (cr & hw::ExiController::kCrTstart) != 0) {
        return false;
    }
    if (state_[chan].pending_read_len != 0) {
        uint32_t data = 0;
        controller_.Read32(base + 0x10u, data);
        for (uint32_t i = 0; i < state_[chan].pending_read_len; ++i) {
            MemoryInline::Write8Slow(state_[chan].pending_read_buf + i,
                                     static_cast<uint8_t>(data >> ((3u - i) * 8u)));
        }
        state_[chan].pending_read_buf = 0u;
        state_[chan].pending_read_len = 0u;
    }
    return true;
}

bool ExiHle::GetId(uint32_t chan, uint32_t dev, uint32_t out_addr) noexcept {
    if (chan < 2u && dev == kExiDevExt) {
        return false;
    }
    if (!Lock(chan, dev)) {
        return false;
    }
    bool ok = Select(chan, dev, kExiFreq1Mhz);
    if (ok) {
        const uint32_t base = ChannelBase(chan);
        controller_.Write32(base + 0x10u, 0u);
        controller_.Write32(
            base + 0x0Cu,
            hw::ExiController::kCrTstart |
                (hw::ExiController::kTransferWrite << hw::ExiController::kCrRwShift) |
                (1u << hw::ExiController::kCrTlenShift));
        ok = Sync(chan) &&
             Imm(chan, out_addr, 4, hw::ExiController::kTransferRead) &&
             Sync(chan);
        Deselect(chan);
    }
    Unlock(chan);
    return ok;
}

void ExiHle::InvokeLock(CpuContext* ctx) {
    ctx->gpr[3] = instance_->Lock(ctx->gpr[3], ctx->gpr[4]) ? 1u : 0u;
}
void ExiHle::InvokeUnlock(CpuContext* ctx) {
    ctx->gpr[3] = instance_->Unlock(ctx->gpr[3]) ? 1u : 0u;
}
void ExiHle::InvokeSelect(CpuContext* ctx) {
    ctx->gpr[3] = instance_->Select(ctx->gpr[3], ctx->gpr[4], ctx->gpr[5]) ? 1u : 0u;
}
void ExiHle::InvokeDeselect(CpuContext* ctx) {
    ctx->gpr[3] = instance_->Deselect(ctx->gpr[3]) ? 1u : 0u;
}
void ExiHle::InvokeImm(CpuContext* ctx) {
    ctx->gpr[3] =
        instance_->Imm(ctx->gpr[3], ctx->gpr[4], static_cast<int32_t>(ctx->gpr[5]), ctx->gpr[6])
            ? 1u
            : 0u;
}
void ExiHle::InvokeImmEx(CpuContext* ctx) {
    ctx->gpr[3] =
        instance_->ImmEx(ctx->gpr[3], ctx->gpr[4], static_cast<int32_t>(ctx->gpr[5]), ctx->gpr[6])
            ? 1u
            : 0u;
}
void ExiHle::InvokeDma(CpuContext* ctx) {
    ctx->gpr[3] =
        instance_->Dma(ctx->gpr[3], ctx->gpr[4], static_cast<int32_t>(ctx->gpr[5]), ctx->gpr[6])
            ? 1u
            : 0u;
}
void ExiHle::InvokeSync(CpuContext* ctx) {
    ctx->gpr[3] = instance_->Sync(ctx->gpr[3]) ? 1u : 0u;
}
void ExiHle::InvokeProbeInternal(CpuContext* ctx) {
    ctx->gpr[3] = ctx->gpr[3] == 2u ? 1u : 0u;
}
void ExiHle::InvokeAttach(CpuContext* ctx) {
    ctx->gpr[3] = 0u;
}
void ExiHle::InvokeDetach(CpuContext* ctx) {
    ctx->gpr[3] = 1u;
}
void ExiHle::InvokeGetId(CpuContext* ctx) {
    ctx->gpr[3] = instance_->GetId(ctx->gpr[3], ctx->gpr[4], ctx->gpr[5]) ? 1u : 0u;
}

} // namespace sportscompiled::hle
