#include "hw/wii_boot_state.h"

#include "guest_abi/memory_access.h"

namespace sportscompiled::hw {

namespace {

constexpr uint32_t kMem1Size = 0x01800000u; // 24 MiB
constexpr uint32_t kMem2Size = 0x04000000u; // 64 MiB retail
constexpr uint32_t kBusClockHz = 243000000u;
constexpr uint32_t kCpuClockHz = 729000000u;

} // namespace

void SeedWiiBootState() noexcept {
    // Wii Sports USA Rev 1 disc header & boot info.
    MemoryInline::Write32Slow(0x80000000u, 0x52535045u); // 'RSPE'
    MemoryInline::Write32Slow(0x80000004u, 0x30310001u); // maker '01', disc 0, revision 1
    MemoryInline::Write32Slow(0x80000018u, 0x5D1C9EA3u); // Wii disc magic
    MemoryInline::Write32Slow(0x80000020u, 0x0D15EA5Eu); // OS_BOOT_MAGIC_BOOTROM
    MemoryInline::Write32Slow(0x80000028u, kMem1Size);
    MemoryInline::Write32Slow(0x8000002Cu, 0x00000012u); // Retail Wii console type
    MemoryInline::Write32Slow(0x800000F0u, kMem1Size);
    MemoryInline::Write32Slow(0x800000F8u, kBusClockHz);
    MemoryInline::Write32Slow(0x800000FCu, kCpuClockHz);

    MemoryInline::Write32Slow(0x80003100u, kMem1Size);   // PHYSICAL_MEM1_SIZE
    MemoryInline::Write32Slow(0x80003104u, kMem1Size);   // SIMULATED_MEM1_SIZE
    MemoryInline::Write32Slow(0x80003108u, 0x81800000u); // MEM1 end

    // Retail 64 MiB MEM2 with 128 KiB IPC buffer + 128 KiB IOS heap at top.
    MemoryInline::Write32Slow(0x80003118u, kMem2Size);   // PHYSICAL_MEM2_SIZE
    MemoryInline::Write32Slow(0x8000311Cu, kMem2Size);   // SIMULATED_MEM2_SIZE
    MemoryInline::Write32Slow(0x80003120u, 0x93FE0000u); // ACCESSIBLE_MEM2_END
    MemoryInline::Write32Slow(0x80003124u, 0x90000800u); // USABLE_MEM2_START
    MemoryInline::Write32Slow(0x80003128u, 0x93FC0000u); // USABLE_MEM2_END
    MemoryInline::Write32Slow(0x80003130u, 0x93FC0000u); // IPC_BUFFER_START
    MemoryInline::Write32Slow(0x80003134u, 0x93FE0000u); // IPC_BUFFER_END
    MemoryInline::Write32Slow(0x80003138u, 0x00000002u); // HOLLYWOOD_REV
    MemoryInline::Write32Slow(0x80003140u, 0x00240E18u); // IOS36 version
    MemoryInline::Write32Slow(0x80003144u, 0x00030110u); // IOS36 build date
    MemoryInline::Write32Slow(0x80003148u, 0x93FE0000u); // IOS_HEAP_START
    MemoryInline::Write32Slow(0x8000314Cu, 0x94000000u); // IOS_HEAP_END
    MemoryInline::Write8Slow(0x8000315Cu, 0x80u);        // BOOT_PROGRAM_TARGET (RVL)
    MemoryInline::Write8Slow(0x8000315Du, 0x80u);        // APPLOADER_TARGET (RVL)
    MemoryInline::Write32Slow(0x80003180u, 0x52535045u); // CURRENT_APP_NAME
}

} // namespace sportscompiled::hw
