#pragma once

#include <cstdint>

#include "guest_abi/cpu_context.h"

namespace sportscompiled::hle {

// Guest OSAlarm queue pump + WUD busy-wait cooperators.
// Executes due guest OSAlarm handlers synchronously during polling waits when
// hardware Decrementer IRQs are not preemptively scheduled.
class OsAlarmHle {
public:
    static constexpr uint32_t kAddrWudIsBusy = 0x801116B4u;
    static constexpr uint32_t kAddrWpadGetStatus = 0x80100758u;
    static constexpr uint32_t kAddrInsertAlarm = 0x800ED124u;

    OsAlarmHle() = default;

    static void Bind(OsAlarmHle* instance) noexcept { instance_ = instance; }
    static void (*LookupHandler(uint32_t address) noexcept)(CpuContext*);

    static bool PumpBoundAlarms(CpuContext* ctx);

private:
    static void InvokeWudIsBusy(CpuContext* ctx);
    static void InvokeWpadGetStatus(CpuContext* ctx);
    uint8_t PollGuestByteWithPump(CpuContext* ctx, uint32_t addr, uint8_t target_value);
    bool PumpAlarms(CpuContext* ctx);

    bool pumping_ = false;
    static inline OsAlarmHle* instance_ = nullptr;
};

} // namespace sportscompiled::hle
