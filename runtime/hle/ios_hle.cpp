#include "hle/ios_hle.h"

#include "guest_abi/dispatch.h"
#include "guest_abi/memory_access.h"

#include <cstdio>

namespace sportscompiled::hle {

IosHle::IosHle(IosKernel& kernel) noexcept : kernel_(kernel) {
    kernel_.SetGuestMemory(IosGuestMemory{
        .user_data = nullptr,
        .read_bytes = &IosHle::ReadGuestBytes,
        .write_bytes = &IosHle::WriteGuestBytes,
    });
}

void (*IosHle::LookupHandler(uint32_t address) noexcept)(CpuContext*) {
    switch (address) {
    case kAddrOpenAsync:
        return &InvokeOpenAsync;
    case kAddrOpen:
        return &InvokeOpen;
    case kAddrCloseAsync:
        return &InvokeCloseAsync;
    case kAddrClose:
        return &InvokeClose;
    case kAddrReadAsync:
        return &InvokeReadAsync;
    case kAddrRead:
        return &InvokeRead;
    case kAddrWriteAsync:
        return &InvokeWriteAsync;
    case kAddrWrite:
        return &InvokeWrite;
    case kAddrSeekAsync:
        return &InvokeSeekAsync;
    case kAddrSeek:
        return &InvokeSeek;
    case kAddrIoctlAsync:
        return &InvokeIoctlAsync;
    case kAddrIoctl:
        return &InvokeIoctl;
    case kAddrIoctlvAsync:
        return &InvokeIoctlvAsync;
    case kAddrIoctlv:
        return &InvokeIoctlv;
    case kAddrIoctlvReboot:
        return &InvokeIoctlvReboot;
    default:
        return nullptr;
    }
}

bool IosHle::ReadGuestBytes(uint32_t address, uint8_t* dst, size_t length, void*) noexcept {
    if (address == 0 && length > 0) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        dst[i] = MemoryInline::Read8Slow(address + static_cast<uint32_t>(i));
    }
    return true;
}

bool IosHle::WriteGuestBytes(uint32_t address, const uint8_t* src, size_t length, void*) noexcept {
    if (address == 0 && length > 0) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        MemoryInline::Write8Slow(address + static_cast<uint32_t>(i), src[i]);
    }
    return true;
}

void IosHle::PumpBoundCallbacks(CpuContext* ctx) {
    if (instance_ == nullptr || instance_->pumping_) {
        return;
    }
    instance_->pumping_ = true;
    BtAsyncCompletion completion{};
    while (instance_->kernel_.PopPendingCompletion(completion)) {
        if (completion.callback == 0u) {
            continue;
        }
        const uint32_t saved_lr = ctx->lr;
        const uint32_t saved_ctr = ctx->ctr;
        ctx->gpr[3] = static_cast<uint32_t>(completion.result);
        ctx->gpr[4] = completion.callback_arg;
        InvokeIndirectCpu(completion.callback, ctx);
        ctx->lr = saved_lr;
        ctx->ctr = saved_ctr;
    }
    instance_->pumping_ = false;
}

void IosHle::CompleteAsync(CpuContext* ctx, uint32_t callback, uint32_t callback_arg,
                           const IosKernel::RequestOutcome& outcome) {
    if (outcome.ios_return < 0) {
        ctx->gpr[3] = static_cast<uint32_t>(outcome.ios_return);
        return;
    }
    if (outcome.invoke_callback && callback != 0u) {
        const uint32_t saved_lr = ctx->lr;
        const uint32_t saved_ctr = ctx->ctr;
        ctx->gpr[3] = static_cast<uint32_t>(outcome.callback_result);
        ctx->gpr[4] = callback_arg;
        InvokeIndirectCpu(callback, ctx);
        ctx->lr = saved_lr;
        ctx->ctr = saved_ctr;
    }
    ctx->gpr[3] = static_cast<uint32_t>(outcome.ios_return);
}

void IosHle::InvokeOpenAsync(CpuContext* ctx) {
    const int32_t fd = instance_->kernel_.Open(ctx->gpr[3], ctx->gpr[4]);
    const IosKernel::RequestOutcome outcome{
        .ios_return = fd < 0 ? fd : IosKernel::kResultOk,
        .callback_result = fd,
        .invoke_callback = true,
    };
    CompleteAsync(ctx, ctx->gpr[5], ctx->gpr[6], outcome);
}

void IosHle::InvokeOpen(CpuContext* ctx) {
    ctx->gpr[3] = static_cast<uint32_t>(instance_->kernel_.Open(ctx->gpr[3], ctx->gpr[4]));
}

void IosHle::InvokeCloseAsync(CpuContext* ctx) {
    const int32_t result = instance_->kernel_.Close(static_cast<int32_t>(ctx->gpr[3]));
    const IosKernel::RequestOutcome outcome{
        .ios_return = result < 0 ? result : IosKernel::kResultOk,
        .callback_result = result,
        .invoke_callback = true,
    };
    CompleteAsync(ctx, ctx->gpr[4], ctx->gpr[5], outcome);
    PumpBoundCallbacks(ctx);
}

void IosHle::InvokeClose(CpuContext* ctx) {
    ctx->gpr[3] = static_cast<uint32_t>(instance_->kernel_.Close(static_cast<int32_t>(ctx->gpr[3])));
}

void IosHle::InvokeReadAsync(CpuContext* ctx) {
    const int32_t result = instance_->kernel_.Read(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], static_cast<int32_t>(ctx->gpr[5]));
    const IosKernel::RequestOutcome outcome{
        .ios_return = result < 0 ? result : IosKernel::kResultOk,
        .callback_result = result,
        .invoke_callback = true,
    };
    CompleteAsync(ctx, ctx->gpr[6], ctx->gpr[7], outcome);
}

void IosHle::InvokeRead(CpuContext* ctx) {
    ctx->gpr[3] = static_cast<uint32_t>(instance_->kernel_.Read(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], static_cast<int32_t>(ctx->gpr[5])));
}

void IosHle::InvokeWriteAsync(CpuContext* ctx) {
    const int32_t result = instance_->kernel_.Write(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], static_cast<int32_t>(ctx->gpr[5]));
    const IosKernel::RequestOutcome outcome{
        .ios_return = result < 0 ? result : IosKernel::kResultOk,
        .callback_result = result,
        .invoke_callback = true,
    };
    CompleteAsync(ctx, ctx->gpr[6], ctx->gpr[7], outcome);
}

void IosHle::InvokeWrite(CpuContext* ctx) {
    ctx->gpr[3] = static_cast<uint32_t>(instance_->kernel_.Write(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], static_cast<int32_t>(ctx->gpr[5])));
}

void IosHle::InvokeSeekAsync(CpuContext* ctx) {
    const int32_t result = instance_->kernel_.Seek(
        static_cast<int32_t>(ctx->gpr[3]), static_cast<int32_t>(ctx->gpr[4]),
        static_cast<int32_t>(ctx->gpr[5]));
    const IosKernel::RequestOutcome outcome{
        .ios_return = result < 0 ? result : IosKernel::kResultOk,
        .callback_result = result,
        .invoke_callback = true,
    };
    CompleteAsync(ctx, ctx->gpr[6], ctx->gpr[7], outcome);
}

void IosHle::InvokeSeek(CpuContext* ctx) {
    ctx->gpr[3] = static_cast<uint32_t>(instance_->kernel_.Seek(
        static_cast<int32_t>(ctx->gpr[3]), static_cast<int32_t>(ctx->gpr[4]),
        static_cast<int32_t>(ctx->gpr[5])));
}

void IosHle::InvokeIoctlAsync(CpuContext* ctx) {
    const auto outcome = instance_->kernel_.Ioctl(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], ctx->gpr[5], ctx->gpr[6],
        ctx->gpr[7], ctx->gpr[8]);
    CompleteAsync(ctx, ctx->gpr[9], ctx->gpr[10], outcome);
}

void IosHle::InvokeIoctl(CpuContext* ctx) {
    const auto outcome = instance_->kernel_.Ioctl(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], ctx->gpr[5], ctx->gpr[6],
        ctx->gpr[7], ctx->gpr[8]);
    ctx->gpr[3] = static_cast<uint32_t>(
        outcome.ios_return < 0 ? outcome.ios_return : outcome.callback_result);
}

void IosHle::InvokeIoctlvAsync(CpuContext* ctx) {
    const uint32_t callback = ctx->gpr[8];
    const uint32_t callback_arg = ctx->gpr[9];
    const auto outcome = instance_->kernel_.Ioctlv(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], ctx->gpr[5], ctx->gpr[6],
        ctx->gpr[7], callback, callback_arg, true);
    CompleteAsync(ctx, callback, callback_arg, outcome);
}

void IosHle::InvokeIoctlv(CpuContext* ctx) {
    const auto outcome = instance_->kernel_.Ioctlv(
        static_cast<int32_t>(ctx->gpr[3]), ctx->gpr[4], ctx->gpr[5], ctx->gpr[6],
        ctx->gpr[7]);
    ctx->gpr[3] = static_cast<uint32_t>(
        outcome.ios_return < 0 ? outcome.ios_return : outcome.callback_result);
}

void IosHle::InvokeIoctlvReboot(CpuContext* ctx) {
    std::fprintf(stderr, "[ios] unsupported IOS_IoctlvReboot cmd=0x%x\n", ctx->gpr[4]);
    ctx->gpr[3] = static_cast<uint32_t>(IosKernel::kResultInvalidInternal);
}

} // namespace sportscompiled::hle
