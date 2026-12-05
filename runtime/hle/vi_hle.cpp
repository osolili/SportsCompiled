#include "hle/vi_hle.h"

#include "guest_abi/dispatch.h"
#include "guest_abi/memory_access.h"
#include "hle/ios_hle.h"
#include "hle/os_alarm_hle.h"

#include <cstdio>

namespace sportscompiled::hle {

namespace {
constexpr uint32_t kAddrSleepThread = 0x800F5260u;
} // namespace

void (*ViHle::LookupHandler(uint32_t address) noexcept)(CpuContext*) {
    if (address == kAddrWaitForRetrace) {
        return &InvokeWaitForRetrace;
    }
    return nullptr;
}

void ViHle::PumpBoundRetrace(CpuContext* ctx) {
    if (instance_ == nullptr) {
        return;
    }
    const uint32_t r13 = ctx->gpr[13];
    const uint32_t table = MemoryInline::Read32Slow(r13 - 25576u);
    const uint32_t handler =
        table != 0u ? MemoryInline::Read32Slow(table + kInterruptIndexVi * 4u) : 0u;
    const uint32_t before = MemoryInline::Read32Slow(r13 - 25252u);

    instance_->vi_.TriggerDisplayInterrupt(0u);
    instance_->vi_.TriggerDisplayInterrupt(1u);

    if (handler != 0u) {
        const uint32_t saved_sp = ctx->gpr[1];
        const uint32_t saved_r2 = ctx->gpr[2];
        const uint32_t saved_r13 = ctx->gpr[13];
        uint32_t saved_volatile[10]{};
        for (size_t i = 0; i < 10; ++i) {
            saved_volatile[i] = ctx->gpr[3 + i];
        }
        const uint32_t saved_lr = ctx->lr;
        const uint32_t saved_ctr = ctx->ctr;
        const uint32_t saved_cr = ctx->cr;
        const uint32_t saved_xer = ctx->xer;
        const uint32_t saved_msr = ctx->msr;
        const uint32_t saved_cur_ctx = MemoryInline::Read32Slow(0x800000D4u);
        const uint32_t saved_cur_ctx_phys = MemoryInline::Read32Slow(0x800000C0u);
        uint32_t guest_os_ctx = saved_cur_ctx;
        if (guest_os_ctx == 0u) {
            guest_os_ctx = saved_sp - 0x380u;
            for (uint32_t off = 0; off < 0x300u; off += 4u) {
                MemoryInline::Write32Slow(guest_os_ctx + off, 0u);
            }
            ctx->gpr[1] = saved_sp - 0x400u;
        } else {
            ctx->gpr[1] = saved_sp - 0x80u;
        }
        ctx->gpr[3] = kInterruptIndexVi;
        ctx->gpr[4] = guest_os_ctx;
        ctx->msr = saved_msr & ~0x8000u;
        InvokeIndirectCpu(handler, ctx);
        MemoryInline::Write32Slow(0x800000D4u, saved_cur_ctx);
        MemoryInline::Write32Slow(0x800000C0u, saved_cur_ctx_phys);
        ctx->gpr[1] = saved_sp;
        ctx->gpr[2] = saved_r2;
        ctx->gpr[13] = saved_r13;
        for (size_t i = 0; i < 10; ++i) {
            ctx->gpr[3 + i] = saved_volatile[i];
        }
        ctx->lr = saved_lr;
        ctx->ctr = saved_ctr;
        ctx->cr = saved_cr;
        ctx->xer = saved_xer;
        ctx->msr = saved_msr;
    }

    const uint32_t after = MemoryInline::Read32Slow(r13 - 25252u);
    if (after == before) {
        std::fprintf(stderr, "[vi] warning: VIWaitForRetrace did not advance retrace count (%u)\n",
                     before);
    } else if (instance_->retrace_callback_ != nullptr) {
        instance_->retrace_callback_(ctx);
    }

    OsAlarmHle::PumpBoundAlarms(ctx);
    IosHle::PumpBoundCallbacks(ctx);
}

void ViHle::InvokeWaitForRetrace(CpuContext* ctx) {
    if (instance_ == nullptr) {
        return;
    }
    const uint32_t r13 = ctx->gpr[13];
    const uint32_t run_queue_bits =
        r13 != 0u ? MemoryInline::Read32Slow(r13 - 25552u) : 0u;
    if (run_queue_bits != 0u) {
        // Yield the caller onto __VIRetraceQueue so runnable worker threads
        // (e.g. EGG::TaskThread) execute during VBlank wait and wake on retrace.
        const uint32_t before = MemoryInline::Read32Slow(r13 - 25252u);
        const uint32_t saved_msr = ctx->msr;
        ctx->msr = saved_msr & ~0x8000u;
        ctx->gpr[3] = r13 - 25288u;
        InvokeDirectCpu<kAddrSleepThread>(ctx);
        ctx->msr = (ctx->msr & ~0x8000u) | (saved_msr & 0x8000u);
        // A DSP interrupt or IOS callback can also finish the cooperative
        // sleep. The SDK wait only completes once the retrace count changes.
        if (MemoryInline::Read32Slow(r13 - 25252u) != before) {
            return;
        }
    }
    PumpBoundRetrace(ctx);
}

} // namespace sportscompiled::hle
