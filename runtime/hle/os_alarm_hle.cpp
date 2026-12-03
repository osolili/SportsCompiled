#include "hle/os_alarm_hle.h"

#include <array>
#include <chrono>
#include <thread>

#include "guest_abi/dispatch.h"
#include "guest_abi/guest_abi.h"
#include "guest_abi/memory_access.h"
#include "hle/ios_hle.h"

namespace sportscompiled::hle {

namespace {

constexpr int32_t kSdaAlarmQueueOffset = -25648;
constexpr uint32_t kSystemTimeBaseAddr = 0x800030D8u;
constexpr uint32_t kCurrentContextPtrAddr = 0x800000D4u;
constexpr uint32_t kWudStatusAddr = 0x80470000u - 11848u + 1614u;
constexpr uint32_t kWpadStatusAddr = 0x80430000u - 28128u + 1800u;
constexpr int kMaxAlarmsPerPump = 16;

int64_t ReadBeS64(uint32_t addr) noexcept {
    const uint64_t hi = MemoryInline::Read32Slow(addr);
    const uint64_t lo = MemoryInline::Read32Slow(addr + 4u);
    return static_cast<int64_t>((hi << 32) | lo);
}

struct SavedCallFrame {
    uint32_t r1;
    uint32_t r2;
    uint32_t r13;
    std::array<uint32_t, 10> gpr_3_to_12;
    uint32_t lr;
    uint32_t ctr;
    uint32_t cr;
    uint32_t xer;
    uint32_t msr;
};

SavedCallFrame SaveFrame(const CpuContext* ctx) noexcept {
    SavedCallFrame f{};
    f.r1 = ctx->gpr[1];
    f.r2 = ctx->gpr[2];
    f.r13 = ctx->gpr[13];
    for (size_t i = 0; i < f.gpr_3_to_12.size(); ++i) {
        f.gpr_3_to_12[i] = ctx->gpr[3 + i];
    }
    f.lr = ctx->lr;
    f.ctr = ctx->ctr;
    f.cr = ctx->cr;
    f.xer = ctx->xer;
    f.msr = ctx->msr;
    return f;
}

void RestoreFrame(CpuContext* ctx, const SavedCallFrame& f) noexcept {
    ctx->gpr[1] = f.r1;
    ctx->gpr[2] = f.r2;
    ctx->gpr[13] = f.r13;
    for (size_t i = 0; i < f.gpr_3_to_12.size(); ++i) {
        ctx->gpr[3 + i] = f.gpr_3_to_12[i];
    }
    ctx->lr = f.lr;
    ctx->ctr = f.ctr;
    ctx->cr = f.cr;
    ctx->xer = f.xer;
    ctx->msr = f.msr;
}

uint32_t AlarmQueueAddr(const CpuContext* ctx) noexcept {
    return static_cast<uint32_t>(static_cast<int32_t>(ctx->gpr[13]) + kSdaAlarmQueueOffset);
}

} // namespace

void (*OsAlarmHle::LookupHandler(uint32_t address) noexcept)(CpuContext*) {
    if (address == kAddrWudIsBusy) {
        return &InvokeWudIsBusy;
    }
    if (address == kAddrWpadGetStatus) {
        return &InvokeWpadGetStatus;
    }
    return nullptr;
}

bool OsAlarmHle::PumpBoundAlarms(CpuContext* ctx) {
    if (instance_ == nullptr) {
        return false;
    }
    return instance_->PumpAlarms(ctx);
}

bool OsAlarmHle::PumpAlarms(CpuContext* ctx) {
    if (ctx == nullptr || ctx->gpr[13] == 0u || pumping_) {
        return false;
    }
    pumping_ = true;
    bool fired_any = false;

    const uint32_t queue_addr = AlarmQueueAddr(ctx);
    for (int i = 0; i < kMaxAlarmsPerPump; ++i) {
        const uint32_t alarm = MemoryInline::Read32Slow(queue_addr);
        if (alarm == 0u) {
            break;
        }
        const int64_t now =
            static_cast<int64_t>(PPC_ReadTimeBase()) + ReadBeS64(kSystemTimeBaseAddr);
        const int64_t fire = ReadBeS64(alarm + 8u);
        if (now < fire) {
            break;
        }

        const uint32_t next = MemoryInline::Read32Slow(alarm + 20u);
        MemoryInline::Write32Slow(queue_addr, next);
        if (next == 0u) {
            MemoryInline::Write32Slow(queue_addr + 4u, 0u);
        } else {
            MemoryInline::Write32Slow(next + 16u, 0u);
        }

        const uint32_t handler = MemoryInline::Read32Slow(alarm + 0u);
        MemoryInline::Write32Slow(alarm + 0u, 0u);
        const int64_t period = ReadBeS64(alarm + 24u);

        const SavedCallFrame saved = SaveFrame(ctx);
        uint32_t os_ctx = MemoryInline::Read32Slow(kCurrentContextPtrAddr);
        uint32_t stack_top = saved.r1;
        if (os_ctx == 0u) {
            os_ctx = saved.r1 - 0x380u;
            for (uint32_t off = 0; off < 0x300u; off += 4u) {
                MemoryInline::Write32Slow(os_ctx + off, 0u);
            }
            stack_top = saved.r1 - 0x400u;
        } else {
            stack_top = saved.r1 - 0x80u;
        }

        if (period > 0 && handler != 0u) {
            ctx->gpr[1] = stack_top;
            ctx->gpr[3] = alarm;
            ctx->gpr[4] = 0u;
            ctx->gpr[5] = 0u;
            ctx->gpr[6] = 0u;
            ctx->gpr[7] = handler;
            ctx->msr = saved.msr & ~0x8000u;
            InvokeDirectCpu<kAddrInsertAlarm>(ctx);
        }

        if (handler != 0u) {
            ctx->gpr[1] = stack_top;
            ctx->gpr[3] = alarm;
            ctx->gpr[4] = os_ctx;
            ctx->msr = saved.msr & ~0x8000u;
            InvokeIndirectCpu(handler, ctx);
            fired_any = true;
        }

        RestoreFrame(ctx, saved);
        IosHle::PumpBoundCallbacks(ctx);
    }

    pumping_ = false;
    return fired_any;
}

uint8_t OsAlarmHle::PollGuestByteWithPump(CpuContext* ctx, uint32_t addr,
                                            uint8_t target_value) {
    const bool fired = PumpAlarms(ctx);
    IosHle::PumpBoundCallbacks(ctx);

    uint8_t value = MemoryInline::Read8Slow(addr);
    if (value != target_value && !fired && MemoryInline::Read32Slow(AlarmQueueAddr(ctx)) != 0u) {
        std::this_thread::sleep_for(std::chrono::microseconds(500));
        PumpAlarms(ctx);
        IosHle::PumpBoundCallbacks(ctx);
        value = MemoryInline::Read8Slow(addr);
    }
    return value;
}

void OsAlarmHle::InvokeWudIsBusy(CpuContext* ctx) {
    if (instance_ == nullptr) {
        ctx->gpr[3] = 0u;
        return;
    }
    const uint8_t status = instance_->PollGuestByteWithPump(ctx, kWudStatusAddr, 5u);
    ctx->gpr[3] = (status == 5u) ? 1u : 0u;
}

void OsAlarmHle::InvokeWpadGetStatus(CpuContext* ctx) {
    if (instance_ == nullptr) {
        ctx->gpr[3] = 0u;
        return;
    }
    ctx->gpr[3] = instance_->PollGuestByteWithPump(ctx, kWpadStatusAddr, 3u);
}

} // namespace sportscompiled::hle
