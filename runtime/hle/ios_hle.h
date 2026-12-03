#pragma once

#include <cstdint>

#include "guest_abi/cpu_context.h"
#include "hle/ios_kernel.h"

namespace sportscompiled::hle {

// Guest-ABI Starlet / IOS IPC handlers backed by IosKernel.
class IosHle {
public:
    static constexpr uint32_t kAddrOpenAsync = 0x800E4738u;
    static constexpr uint32_t kAddrOpen = 0x800E4850u;
    static constexpr uint32_t kAddrCloseAsync = 0x800E4970u;
    static constexpr uint32_t kAddrClose = 0x800E4A30u;
    static constexpr uint32_t kAddrReadAsync = 0x800E4AD8u;
    static constexpr uint32_t kAddrRead = 0x800E4BD8u;
    static constexpr uint32_t kAddrWriteAsync = 0x800E4CE0u;
    static constexpr uint32_t kAddrWrite = 0x800E4DE0u;
    static constexpr uint32_t kAddrSeekAsync = 0x800E4EE8u;
    static constexpr uint32_t kAddrSeek = 0x800E4FC8u;
    static constexpr uint32_t kAddrIoctlAsync = 0x800E50B0u;
    static constexpr uint32_t kAddrIoctl = 0x800E51E8u;
    static constexpr uint32_t kAddrIoctlvAsync = 0x800E5454u;
    static constexpr uint32_t kAddrIoctlv = 0x800E5538u;
    static constexpr uint32_t kAddrIoctlvReboot = 0x800E5614u;

    explicit IosHle(IosKernel& kernel) noexcept;

    static void Bind(IosHle* instance) noexcept { instance_ = instance; }
    static void (*LookupHandler(uint32_t address) noexcept)(CpuContext*);
    static void PumpBoundCallbacks(CpuContext* ctx);

private:
    static bool ReadGuestBytes(uint32_t address, uint8_t* dst, size_t length, void*) noexcept;
    static bool WriteGuestBytes(uint32_t address, const uint8_t* src, size_t length, void*) noexcept;
    static void CompleteAsync(CpuContext* ctx, uint32_t callback, uint32_t callback_arg,
                              const IosKernel::RequestOutcome& outcome);

    static void InvokeOpenAsync(CpuContext* ctx);
    static void InvokeOpen(CpuContext* ctx);
    static void InvokeCloseAsync(CpuContext* ctx);
    static void InvokeClose(CpuContext* ctx);
    static void InvokeReadAsync(CpuContext* ctx);
    static void InvokeRead(CpuContext* ctx);
    static void InvokeWriteAsync(CpuContext* ctx);
    static void InvokeWrite(CpuContext* ctx);
    static void InvokeSeekAsync(CpuContext* ctx);
    static void InvokeSeek(CpuContext* ctx);
    static void InvokeIoctlAsync(CpuContext* ctx);
    static void InvokeIoctl(CpuContext* ctx);
    static void InvokeIoctlvAsync(CpuContext* ctx);
    static void InvokeIoctlv(CpuContext* ctx);
    static void InvokeIoctlvReboot(CpuContext* ctx);

    IosKernel& kernel_;
    bool pumping_ = false;
    static inline IosHle* instance_ = nullptr;
};

} // namespace sportscompiled::hle
