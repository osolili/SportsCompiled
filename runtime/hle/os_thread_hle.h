#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>

#include "guest_abi/cpu_context.h"

namespace sportscompiled::hle {

// Guest-ABI cooperative OSThread fiber manager.
// Keeps Revolution OS queues, priorities, and scheduler state native in guest RAM,
// replacing only OSSaveContext/OSLoadContext/OSCreateThread with host libco fibers
// so created guest threads (such as EGG::TaskThread) actually execute.
class OsThreadHle {
public:
    static constexpr uint32_t kAddrSaveContext = 0x800EE9DCu;
    static constexpr uint32_t kAddrLoadContext = 0x800EEA5Cu;
    static constexpr uint32_t kAddrCreateThread = 0x800F472Cu;
    static constexpr uint32_t kAddrExitThread = 0x800F4998u;

    using GuestFunc = void (*)(CpuContext*);

    OsThreadHle() = default;
    OsThreadHle(GuestFunc save_context_fn, GuestFunc create_thread_fn,
                GuestFunc exit_thread_fn) noexcept
        : save_context_fn_(save_context_fn),
          create_thread_fn_(create_thread_fn),
          exit_thread_fn_(exit_thread_fn) {}
    ~OsThreadHle();

    void SetCallbacks(GuestFunc save_context_fn, GuestFunc create_thread_fn,
                      GuestFunc exit_thread_fn) noexcept {
        save_context_fn_ = save_context_fn;
        create_thread_fn_ = create_thread_fn;
        exit_thread_fn_ = exit_thread_fn;
    }

    OsThreadHle(const OsThreadHle&) = delete;
    OsThreadHle& operator=(const OsThreadHle&) = delete;

    static void Bind(OsThreadHle* instance) noexcept { instance_ = instance; }
    static void (*LookupHandler(uint32_t address) noexcept)(CpuContext*);

    uint32_t CurrentThread() const noexcept { return current_thread_; }

private:
    struct FiberRecord {
        OsThreadHle* owner = nullptr;
        uint32_t thread_addr = 0;
        void* handle = nullptr;
        bool owns_handle = false;
        bool started = false;
        CpuContext saved_cpu{};
    };

    static void InvokeSaveContext(CpuContext* ctx);
    static void InvokeLoadContext(CpuContext* ctx);
    static void InvokeCreateThread(CpuContext* ctx);
    static void ThreadEntryTrampoline(void* arg);

    FiberRecord* EnsureMainFiber(uint32_t thread_addr);
    FiberRecord* GetOrCreateFiber(uint32_t thread_addr);
    void DestroyFiber(uint32_t thread_addr);

    GuestFunc save_context_fn_ = nullptr;
    GuestFunc create_thread_fn_ = nullptr;
    GuestFunc exit_thread_fn_ = nullptr;
    void* scheduler_fiber_ = nullptr;
    uint32_t current_thread_ = 0;
    CpuContext* host_cpu_ = nullptr;
    std::unordered_map<uint32_t, std::unique_ptr<FiberRecord>> fibers_;
    static inline OsThreadHle* instance_ = nullptr;
};

} // namespace sportscompiled::hle
