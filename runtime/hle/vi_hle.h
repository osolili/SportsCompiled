#pragma once

#include <cstdint>

#include "guest_abi/cpu_context.h"
#include "hw/video_interface.h"

namespace sportscompiled::hle {

// Guest-ABI VI wait handler backed by hw::VideoInterface.
// Executes the guest's registered VI retrace interrupt handler synchronously
// instead of spinning in OS idle when no background thread pumps IRQs.
class ViHle {
public:
    static constexpr uint32_t kAddrWaitForRetrace = 0x800FB2F0u;
    static constexpr uint32_t kInterruptIndexVi = 24u;

    explicit ViHle(hw::VideoInterface& vi) noexcept : vi_(vi) {}

    using RetraceCallback = void (*)(CpuContext*);
    void SetRetraceCallback(RetraceCallback callback) noexcept { retrace_callback_ = callback; }
    static void Bind(ViHle* instance) noexcept { instance_ = instance; }
    static void (*LookupHandler(uint32_t address) noexcept)(CpuContext*);
    static void PumpBoundRetrace(CpuContext* ctx);

private:
    static void InvokeWaitForRetrace(CpuContext* ctx);

    hw::VideoInterface& vi_;
    RetraceCallback retrace_callback_ = nullptr;
    static inline ViHle* instance_ = nullptr;
};

} // namespace sportscompiled::hle
