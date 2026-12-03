#include "hle/os_thread_hle.h"

#include "guest_abi/dispatch.h"
#include "guest_abi/memory_access.h"
#include "host_context.h"

#include <cstdlib>

namespace sportscompiled::hle {

namespace {
constexpr size_t kFiberStackSize = 1024u * 1024u;
constexpr uint32_t kCtxCrOffset = 0x80u;
constexpr uint32_t kCtxLrOffset = 0x84u;
constexpr uint32_t kCtxCtrOffset = 0x88u;
constexpr uint32_t kCtxXerOffset = 0x8Cu;
constexpr uint32_t kCtxSrr0Offset = 0x198u;
constexpr uint32_t kCtxSrr1Offset = 0x19Cu;
} // namespace

OsThreadHle::~OsThreadHle() {
    for (auto& [addr, record] : fibers_) {
        if (record && record->owns_handle && record->handle != nullptr &&
            !HostContext::IsCurrent(record->handle)) {
            HostContext::Destroy(record->handle);
            record->handle = nullptr;
        }
    }
    fibers_.clear();
    if (scheduler_fiber_ != nullptr) {
        HostContext::ShutdownScheduler(scheduler_fiber_);
        scheduler_fiber_ = nullptr;
    }
}

void (*OsThreadHle::LookupHandler(uint32_t address) noexcept)(CpuContext*) {
    if (address == kAddrSaveContext) {
        return &InvokeSaveContext;
    }
    if (address == kAddrLoadContext) {
        return &InvokeLoadContext;
    }
    if (address == kAddrCreateThread) {
        return &InvokeCreateThread;
    }
    return nullptr;
}

OsThreadHle::FiberRecord* OsThreadHle::EnsureMainFiber(uint32_t thread_addr) {
    if (scheduler_fiber_ == nullptr) {
        if (!HostContext::InitializeScheduler(&scheduler_fiber_)) {
            std::abort();
        }
        auto record = std::make_unique<FiberRecord>();
        record->owner = this;
        record->thread_addr = thread_addr;
        record->handle = scheduler_fiber_;
        record->owns_handle = false;
        record->started = true;
        auto* raw = record.get();
        fibers_.emplace(thread_addr, std::move(record));
        current_thread_ = thread_addr;
        return raw;
    }
    auto it = fibers_.find(thread_addr);
    if (it != fibers_.end()) {
        return it->second.get();
    }
    return GetOrCreateFiber(thread_addr);
}

OsThreadHle::FiberRecord* OsThreadHle::GetOrCreateFiber(uint32_t thread_addr) {
    auto it = fibers_.find(thread_addr);
    if (it != fibers_.end() && it->second->handle != nullptr) {
        return it->second.get();
    }
    auto record = std::make_unique<FiberRecord>();
    record->owner = this;
    record->thread_addr = thread_addr;
    record->owns_handle = true;
    record->started = false;
    record->handle = HostContext::Create(kFiberStackSize, &ThreadEntryTrampoline, record.get());
    if (record->handle == nullptr) {
        std::abort();
    }
    auto* raw = record.get();
    fibers_[thread_addr] = std::move(record);
    return raw;
}

void OsThreadHle::DestroyFiber(uint32_t thread_addr) {
    auto it = fibers_.find(thread_addr);
    if (it == fibers_.end()) {
        return;
    }
    if (it->second && it->second->owns_handle && it->second->handle != nullptr &&
        !HostContext::IsCurrent(it->second->handle)) {
        HostContext::Destroy(it->second->handle);
    }
    if (it->second && it->second->owns_handle) {
        fibers_.erase(it);
    }
}

void OsThreadHle::InvokeSaveContext(CpuContext* ctx) {
    if (instance_ == nullptr) {
        return;
    }
    const uint32_t context_addr = ctx->gpr[3];
    if (instance_->scheduler_fiber_ == nullptr && context_addr != 0u) {
        instance_->EnsureMainFiber(context_addr);
    }
    if (instance_->save_context_fn_ != nullptr) {
        instance_->save_context_fn_(ctx);
    }
}

void OsThreadHle::InvokeLoadContext(CpuContext* ctx) {
    if (instance_ == nullptr) {
        return;
    }
    const uint32_t target_addr = ctx->gpr[3];
    if (target_addr == 0u) {
        return;
    }
    if (instance_->scheduler_fiber_ == nullptr) {
        instance_->EnsureMainFiber(instance_->current_thread_);
    }
    if (target_addr == instance_->current_thread_) {
        return;
    }

    FiberRecord* prev_record = instance_->GetOrCreateFiber(instance_->current_thread_);
    FiberRecord* target_record = instance_->GetOrCreateFiber(target_addr);
    if (target_record->handle == nullptr || target_record->handle == prev_record->handle) {
        return;
    }

    const uint32_t prev_thread = instance_->current_thread_;
    prev_record->saved_cpu = *ctx;
    instance_->host_cpu_ = ctx;
    instance_->current_thread_ = target_addr;

    CpuContext* const ambient = TryGetCpuContext();
    HostContext::Switch(target_record->handle);
    g_currentCpuContext = ambient;

    instance_->current_thread_ = prev_thread;
    *ctx = prev_record->saved_cpu;
}

void OsThreadHle::InvokeCreateThread(CpuContext* ctx) {
    if (instance_ == nullptr) {
        return;
    }
    const uint32_t thread_addr = ctx->gpr[3];
    if (instance_->create_thread_fn_ != nullptr) {
        instance_->create_thread_fn_(ctx);
    }
    if (ctx->gpr[3] != 0u && thread_addr != 0u) {
        instance_->DestroyFiber(thread_addr);
    }
}

void OsThreadHle::ThreadEntryTrampoline(void* arg) {
    auto* self = static_cast<FiberRecord*>(arg);
    OsThreadHle* owner = self->owner;
    CpuContext* cpu = owner->host_cpu_;
    const uint32_t addr = self->thread_addr;

    self->started = true;
    owner->current_thread_ = addr;

    for (uint32_t i = 0; i < 32u; ++i) {
        cpu->gpr[i] = MemoryInline::Read32Slow(addr + i * 4u);
    }
    cpu->cr = MemoryInline::Read32Slow(addr + kCtxCrOffset);
    cpu->lr = MemoryInline::Read32Slow(addr + kCtxLrOffset);
    cpu->ctr = MemoryInline::Read32Slow(addr + kCtxCtrOffset);
    cpu->xer = MemoryInline::Read32Slow(addr + kCtxXerOffset);
    const uint32_t srr0 = MemoryInline::Read32Slow(addr + kCtxSrr0Offset);
    const uint32_t srr1 = MemoryInline::Read32Slow(addr + kCtxSrr1Offset);
    cpu->msr = (srr1 != 0u) ? srr1 : 0x8000u;
    cpu->pc = srr0;

    InvokeIndirectCpu(srr0, cpu);

    if (owner->exit_thread_fn_ != nullptr) {
        owner->exit_thread_fn_(cpu);
    }
    std::abort();
}

} // namespace sportscompiled::hle
