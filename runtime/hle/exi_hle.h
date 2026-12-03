#pragma once

#include <array>
#include <cstdint>

#include "guest_abi/cpu_context.h"
#include "hw/exi_controller.h"

namespace sportscompiled::hle {

// Guest-ABI EXI functions backed by hw::ExiController.
// WiiCompiled's translator emits unchecked FlatRead32 loads for indexed
// EXI_CHAN_PARAMS[chan] accesses, so these ABI boundaries route EXI transfers
// through ExiController instead of reading PROT_NONE MMIO pages directly.
class ExiHle {
public:
    static constexpr uint32_t kAddrImm = 0x800D7C0Cu;
    static constexpr uint32_t kAddrImmEx = 0x800D7E88u;
    static constexpr uint32_t kAddrDma = 0x800D7F2Cu;
    static constexpr uint32_t kAddrSync = 0x800D8024u;
    static constexpr uint32_t kAddrProbeInternal = 0x800D8324u;
    static constexpr uint32_t kAddrAttach = 0x800D84A4u;
    static constexpr uint32_t kAddrDetach = 0x800D85BCu;
    static constexpr uint32_t kAddrSelect = 0x800D8674u;
    static constexpr uint32_t kAddrDeselect = 0x800D87A4u;
    static constexpr uint32_t kAddrLock = 0x800D8E08u;
    static constexpr uint32_t kAddrUnlock = 0x800D8F04u;
    static constexpr uint32_t kAddrGetId = 0x800D9004u;

    explicit ExiHle(hw::ExiController& controller) noexcept : controller_(controller) {}

    static void Bind(ExiHle* instance) noexcept { instance_ = instance; }
    static void (*LookupHandler(uint32_t address) noexcept)(CpuContext*);

private:
    struct ChannelState {
        bool locked = false;
        bool selected = false;
        uint32_t dev = 0;
        uint32_t pending_read_buf = 0;
        uint32_t pending_read_len = 0;
    };

    bool Lock(uint32_t chan, uint32_t dev) noexcept;
    bool Unlock(uint32_t chan) noexcept;
    bool Select(uint32_t chan, uint32_t dev, uint32_t freq) noexcept;
    bool Deselect(uint32_t chan) noexcept;
    bool Imm(uint32_t chan, uint32_t buf, int32_t len, uint32_t type) noexcept;
    bool ImmEx(uint32_t chan, uint32_t buf, int32_t len, uint32_t type) noexcept;
    bool Dma(uint32_t chan, uint32_t buf, int32_t len, uint32_t type) noexcept;
    bool Sync(uint32_t chan) noexcept;
    bool GetId(uint32_t chan, uint32_t dev, uint32_t out_addr) noexcept;

    static void InvokeLock(CpuContext* ctx);
    static void InvokeUnlock(CpuContext* ctx);
    static void InvokeSelect(CpuContext* ctx);
    static void InvokeDeselect(CpuContext* ctx);
    static void InvokeImm(CpuContext* ctx);
    static void InvokeImmEx(CpuContext* ctx);
    static void InvokeDma(CpuContext* ctx);
    static void InvokeSync(CpuContext* ctx);
    static void InvokeProbeInternal(CpuContext* ctx);
    static void InvokeAttach(CpuContext* ctx);
    static void InvokeDetach(CpuContext* ctx);
    static void InvokeGetId(CpuContext* ctx);

    hw::ExiController& controller_;
    std::array<ChannelState, hw::ExiController::kChannelCount> state_{};
    static inline ExiHle* instance_ = nullptr;
};

} // namespace sportscompiled::hle
