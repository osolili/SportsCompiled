#include "guest_abi/guest_abi.h"
#include "hle/exi_hle.h"
#include "hle/ios_hle.h"
#include "hle/os_alarm_hle.h"
#include "hle/os_thread_hle.h"
#include "hle/vi_hle.h"
#include "hw/audio_interface.h"
#include "hw/dsp_controller.h"
#include "hw/gx_interface.h"
#include "hw/interrupt_controllers.h"
#include "hw/processor_interface.h"
#include "hw/si_controller.h"
#include "hw/video_interface.h"
#include "hw/wii_boot_state.h"

#include <algorithm>
#include <bit>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

namespace {

constexpr uint32_t kEntry = 0x80006124u;
constexpr uintptr_t kFlatBase = GuestFlat::kFixedFlatGuestBase;
constexpr int kBoundary = 20;
constexpr size_t kMem2Size = 0x04000000u;
constexpr uint32_t kMmioMirrorBase = 0xCC000000u;
constexpr size_t kMmioMirrorSize = 0x00004000u; // CP, PE, VI, PI pages
constexpr uint32_t kRegWgPipe = 0xCC008000u;
constexpr uint32_t kAddrEnableInterrupts = 0x800F18D4u;
constexpr uint32_t kAddrRestoreInterrupts = 0x800F18E8u;
constexpr uint32_t kAddrSleepThread = 0x800F5260u;

constexpr uint32_t kInterruptIndexDspAi = 5u;
constexpr uint32_t kInterruptIndexDspAram = 6u;
constexpr uint32_t kInterruptIndexDsp = 7u;
constexpr uint32_t kInterruptIndexAi = 8u;
constexpr uint32_t kInterruptIndexPeToken = 18u;
constexpr uint32_t kInterruptIndexPeFinish = 19u;

struct GuestRam {
    uint32_t base;
    size_t size;
};

constexpr GuestRam kRam[] = {
    {0x00000000u, Memory::kMem1Size},
    {Memory::kMem1CachedBase, Memory::kMem1Size},
    {Memory::kMem1UncachedBase, Memory::kMem1Size},
    {Memory::kMem2PhysicalBase, kMem2Size},
    {Memory::kMem2CachedBase, kMem2Size},
    {Memory::kMem2UncachedBase, kMem2Size},
};

sportscompiled::hw::ProcessorInterface g_pi;
sportscompiled::hw::InterruptControllers g_interrupt_controllers{g_pi};
sportscompiled::hw::DspController g_dsp{g_pi};
sportscompiled::hw::AudioInterface g_ai{g_pi};
sportscompiled::hw::SiController g_si{g_pi};
sportscompiled::hw::VideoInterface g_vi{g_pi};
sportscompiled::hw::GxInterface g_gx{g_pi};
sportscompiled::hle::ExiHle g_exi_hle{g_interrupt_controllers.Exi()};
sportscompiled::hle::IosKernel g_ios_kernel;
sportscompiled::hle::IosHle g_ios_hle{g_ios_kernel};
sportscompiled::hle::OsAlarmHle g_os_alarm_hle;
sportscompiled::hle::OsThreadHle g_os_thread_hle;
sportscompiled::hle::ViHle g_vi_hle{g_vi};
uint8_t* g_mmio_mirror = nullptr;

void MirrorWrite16(uint32_t address, uint16_t value, void*) {
    if (g_mmio_mirror == nullptr || address < kMmioMirrorBase ||
        address + 2u > kMmioMirrorBase + kMmioMirrorSize) {
        return;
    }
    const uint32_t offset = address - kMmioMirrorBase;
    g_mmio_mirror[offset] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    g_mmio_mirror[offset + 1u] = static_cast<uint8_t>(value & 0xFFu);
}

void MirrorWrite32(uint32_t address, uint32_t value, void*) {
    if (g_mmio_mirror == nullptr || address < kMmioMirrorBase ||
        address + 4u > kMmioMirrorBase + kMmioMirrorSize) {
        return;
    }
    const uint32_t offset = address - kMmioMirrorBase;
    g_mmio_mirror[offset + 0u] = static_cast<uint8_t>((value >> 24) & 0xFFu);
    g_mmio_mirror[offset + 1u] = static_cast<uint8_t>((value >> 16) & 0xFFu);
    g_mmio_mirror[offset + 2u] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    g_mmio_mirror[offset + 3u] = static_cast<uint8_t>(value & 0xFFu);
}

bool map_mmio_readonly_mirror() {
    const int fd = ::memfd_create("wii-mmio-cp-pe-vi-pi", MFD_CLOEXEC);
    if (fd < 0) {
        std::perror("create MMIO mirror backing");
        return false;
    }
    if (::ftruncate(fd, static_cast<off_t>(kMmioMirrorSize)) != 0) {
        std::perror("size MMIO mirror backing");
        ::close(fd);
        return false;
    }
    void* host_view = ::mmap(nullptr, kMmioMirrorSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (host_view == MAP_FAILED) {
        std::perror("map host MMIO mirror");
        ::close(fd);
        return false;
    }
    void* guest_view = reinterpret_cast<void*>(kFlatBase + kMmioMirrorBase);
    if (::mmap(guest_view, kMmioMirrorSize, PROT_READ, MAP_SHARED | MAP_FIXED, fd, 0) != guest_view) {
        std::perror("map guest MMIO mirror");
        ::munmap(host_view, kMmioMirrorSize);
        ::close(fd);
        return false;
    }
    ::close(fd);
    g_mmio_mirror = static_cast<uint8_t*>(host_view);
    return true;
}

bool DmaReadGuestRam(uint32_t guest_address, uint8_t* dst, size_t length, void*) {
    if (!Memory::Contains(guest_address, length)) {
        return false;
    }
    std::memcpy(dst, Memory::GetPointer(guest_address, length), length);
    return true;
}

bool DmaWriteGuestRam(uint32_t guest_address, const uint8_t* src, size_t length, void*) {
    if (!Memory::Contains(guest_address, length)) {
        return false;
    }
    std::memcpy(Memory::GetPointer(guest_address, length), src, length);
    return true;
}

[[noreturn]] void stop(const char* operation, uint32_t address) noexcept {
    std::fprintf(stderr, "[probe] %s at 0x%08x (guest function 0x%08x)\n",
                 operation, address, RecompMod::g_currentTranslatedExecutionAddress);
    std::fflush(stderr);
    std::_Exit(kBoundary);
}

void handle_fault(int signal, siginfo_t* info, void*) {
    const auto addr = reinterpret_cast<uintptr_t>(info->si_addr);
    if (addr < kFlatBase || addr - kFlatBase >= GuestFlat::kGuestSpaceSize) {
        constexpr char message[] = "[probe] host memory fault outside the guest address space\n";
        (void)::write(STDERR_FILENO, message, sizeof(message) - 1);
        _exit(128 + signal);
    }

    char message[] = "[probe] unmapped guest access at 0x00000000\n";
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 8; ++i) {
        message[sizeof(message) - 3 - i] = digits[((addr - kFlatBase) >> (4 * i)) & 15];
    }
    (void)::write(STDERR_FILENO, message, sizeof(message) - 1);
    _exit(kBoundary);
}

bool map_aliased_ram(const char* name, size_t size, const uint32_t* bases, size_t base_count) {
    const int fd = ::memfd_create(name, MFD_CLOEXEC);
    if (fd < 0) {
        std::perror("create guest RAM backing");
        return false;
    }
    if (::ftruncate(fd, static_cast<off_t>(size)) != 0) {
        std::perror("size guest RAM backing");
        ::close(fd);
        return false;
    }
    for (size_t i = 0; i < base_count; ++i) {
        void* target = reinterpret_cast<void*>(kFlatBase + bases[i]);
        if (::mmap(target, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) != target) {
            std::perror("map guest RAM view");
            ::close(fd);
            return false;
        }
    }
    ::close(fd);
    return true;
}

bool initialize_guest_memory() {
    // Reserve without replacing any existing host mapping; only guest RAM
    // becomes accessible. MMIO and out-of-range RAM remain guard pages.
    if (::mmap(reinterpret_cast<void*>(kFlatBase), GuestFlat::kGuestSpaceSize,
               PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0)
        != reinterpret_cast<void*>(kFlatBase)) {
        std::perror("reserve flat guest space");
        return false;
    }
    constexpr uint32_t kMem1Views[] = {
        0x00000000u, Memory::kMem1CachedBase, Memory::kMem1UncachedBase};
    constexpr uint32_t kMem2Views[] = {
        Memory::kMem2PhysicalBase, Memory::kMem2CachedBase, Memory::kMem2UncachedBase};
    if (!map_aliased_ram("wii-mem1", Memory::kMem1Size, kMem1Views, std::size(kMem1Views)) ||
        !map_aliased_ram("wii-mem2", kMem2Size, kMem2Views, std::size(kMem2Views)) ||
        !map_mmio_readonly_mirror()) {
        return false;
    }
    struct sigaction action{};
    action.sa_sigaction = handle_fault;
    action.sa_flags = SA_SIGINFO;
    ::sigemptyset(&action.sa_mask);
    if (::sigaction(SIGSEGV, &action, nullptr) != 0 ||
        ::sigaction(SIGBUS, &action, nullptr) != 0) {
        std::perror("install guest fault reporter");
        return false;
    }
    return true;
}

template <typename T>
T read_ram(uint32_t address) {
    const auto* memory = Memory::GetPointer(address, sizeof(T));
    T value = 0;
    for (size_t i = 0; i < sizeof(T); ++i) {
        value = static_cast<T>((value << 8) | memory[i]);
    }
    return value;
}

template <typename T>
void write_ram(uint32_t address, T value) {
    auto* out = Memory::GetPointer(address, sizeof(T));
    uint64_t remaining = value;
    for (size_t i = sizeof(T); i > 0; --i) {
        out[i - 1] = static_cast<uint8_t>(remaining);
        remaining >>= 8;
    }
}

} // namespace

// WiiCompiled's generic translation path uses the identity address map.
// This selects that ABI slot; it does not identify this DOL as a PAL release.
extern "C" const uint8_t kMkwGuestRegion = static_cast<uint8_t>(GuestRegion::Id::Pal);
extern "C" void InitializeDataSections();

#define PROBE_FUNCTION(address, symbol) extern "C" void symbol(CpuContext*);
#include "guest_functions.inc"
#undef PROBE_FUNCTION

namespace {

bool DispatchPendingInterrupts(CpuContext& cpu);

void WrapEnableInterrupts(CpuContext* ctx) {
    func_800F18D4(ctx);
    DispatchPendingInterrupts(*ctx);
}

void WrapRestoreInterrupts(CpuContext* ctx) {
    func_800F18E8(ctx);
    DispatchPendingInterrupts(*ctx);
}

void WrapSleepThread(CpuContext* ctx) {
    // Real Wii OS enables MSR.EE inside SelectThread while putting the thread to sleep,
    // allowing pending PI/PE/DSP interrupts (e.g. GXDrawDone PE_FINISH) to fire and wake it.
    const uint32_t saved_msr = ctx->msr;
    ctx->msr = saved_msr | 0x8000u;
    const bool dispatched = DispatchPendingInterrupts(*ctx);
    ctx->msr = (ctx->msr & ~0x8000u) | (saved_msr & 0x8000u);

    const bool pumped_alarm = sportscompiled::hle::OsAlarmHle::PumpBoundAlarms(ctx);
    sportscompiled::hle::IosHle::PumpBoundCallbacks(ctx);
    uint32_t run_queue_bits =
        ctx->gpr[13] != 0u ? MemoryInline::Read32Slow(ctx->gpr[13] - 25552u) : 0u;
    if (!dispatched && !pumped_alarm && run_queue_bits != 0u) {
        func_800F5260(ctx);
        return;
    }
    if (!dispatched && !pumped_alarm && run_queue_bits == 0u) {
        sportscompiled::hle::ViHle::PumpBoundRetrace(ctx);
        run_queue_bits =
            ctx->gpr[13] != 0u ? MemoryInline::Read32Slow(ctx->gpr[13] - 25552u) : 0u;
        if (run_queue_bits != 0u) {
            func_800F5260(ctx);
        }
    }
}

} // namespace

const TranslatedFunctionInfo* TranslatedFunctionRegistry::FindByAddressPtrSlow(uint32_t address) {
    if (address == kAddrEnableInterrupts) {
        static thread_local TranslatedFunctionInfo enable_irq_entry{};
        enable_irq_entry =
            TranslatedFunctionInfo{.address = address, .rawCpuInvoker = &WrapEnableInterrupts};
        return &enable_irq_entry;
    }
    if (address == kAddrRestoreInterrupts) {
        static thread_local TranslatedFunctionInfo restore_irq_entry{};
        restore_irq_entry =
            TranslatedFunctionInfo{.address = address, .rawCpuInvoker = &WrapRestoreInterrupts};
        return &restore_irq_entry;
    }
    if (address == kAddrSleepThread) {
        static thread_local TranslatedFunctionInfo sleep_thread_entry{};
        sleep_thread_entry =
            TranslatedFunctionInfo{.address = address, .rawCpuInvoker = &WrapSleepThread};
        return &sleep_thread_entry;
    }
    auto* hle = sportscompiled::hle::ExiHle::LookupHandler(address);
    if (hle == nullptr) {
        hle = sportscompiled::hle::IosHle::LookupHandler(address);
    }
    if (hle == nullptr) {
        hle = sportscompiled::hle::OsAlarmHle::LookupHandler(address);
    }
    if (hle == nullptr) {
        hle = sportscompiled::hle::OsThreadHle::LookupHandler(address);
    }
    if (hle == nullptr) {
        hle = sportscompiled::hle::ViHle::LookupHandler(address);
    }
    if (hle != nullptr) {
        static thread_local TranslatedFunctionInfo hle_entry{};
        hle_entry = TranslatedFunctionInfo{.address = address, .rawCpuInvoker = hle};
        return &hle_entry;
    }
    static const TranslatedFunctionInfo registry[] = {
#define PROBE_FUNCTION(guest, symbol) {.address = 0x##guest##u, .rawCpuInvoker = symbol},
#include "guest_functions.inc"
#undef PROBE_FUNCTION
    };
    const auto* begin = std::begin(registry);
    const auto* end = std::end(registry);
    const auto* it = std::lower_bound(
        begin, end, address,
        [](const TranslatedFunctionInfo& entry, uint32_t key) { return entry.address < key; });
    if (it != end && it->address == address) {
        return it;
    }
    return nullptr;
}

CpuContext& GetPersistentCpuContext() {
    static thread_local CpuContext cpu{};
    return cpu;
}

uint32_t FilterScnRendererPathMaskOption(uint32_t) noexcept {
    // This is a hard-coded Mario Kart Wii ABI hook, not Wii Sports behavior.
    stop("unexpected Mario Kart Wii renderer hook", 0x8023bd38u);
}

void RuntimeCrash::FatalMissingGuestTarget(uint32_t target, CpuContext*) noexcept {
    stop("translated target not linked into probe", target);
}

void ReportMissingIndirectJumpTarget(uint32_t target, CpuContext*) {
    stop("indirect target not linked into probe", target);
}

void ShowRuntimeFatalPopup(std::string_view category, std::string_view details) noexcept {
    std::fputs("[probe] upstream CPU helper reported a fatal error: ", stderr);
    std::fwrite(category.data(), 1, category.size(), stderr);
    std::fputs(": ", stderr);
    std::fwrite(details.data(), 1, details.size(), stderr);
    std::fputc('\n', stderr);
    std::exit(2);
}

bool Memory::Contains(uint32_t address, size_t length) {
    for (const auto& region : kRam) {
        const uint64_t offset = static_cast<uint64_t>(address) - region.base;
        if (offset <= region.size && length <= region.size - offset) {
            return true;
        }
    }
    return false;
}

uint8_t* Memory::GetPointer(uint32_t address, size_t length) {
    if (!Contains(address, length)) {
        stop(MemoryInline::IsMmioAddress(address) ? "unimplemented MMIO" : "unmapped guest RAM",
             address);
    }
    return reinterpret_cast<uint8_t*>(kFlatBase + address);
}

namespace RecompMod {
std::atomic<uint8_t> g_executableWriteGuardPages[kExecutableWriteGuardPageCount]{};
} // namespace RecompMod

namespace MemoryInline {
PageEntry g_pageTable[kPageCount]{};
uintptr_t g_fullPageBias[kPageCount]{};
uintptr_t g_fullReadablePageBias[kPageCount]{};
uintptr_t g_fullWritablePageBias[kPageCount]{};
const SparseWritablePageTable* g_sparseWritablePageTables[kPageCount]{};
uint8_t g_deferredReadCoveredPages[kPageCount]{};
uint8_t Read8Slow(uint32_t address) { return read_ram<uint8_t>(address); }
uint16_t Read16Slow(uint32_t address) {
    if (IsMmioAddress(address)) {
        uint16_t value = 0;
        if (g_gx.Read16(address, value) || g_vi.Read16(address, value) ||
            g_ai.Read16(address, value) || g_dsp.Read16(address, value) ||
            g_interrupt_controllers.Read16(address, value)) {
            return value;
        }
        stop("unimplemented MMIO", address);
    }
    return read_ram<uint16_t>(address);
}
uint32_t Read32Slow(uint32_t address) {
    if (IsMmioAddress(address)) {
        uint32_t value = 0;
        if (g_vi.Read32(address, value) || g_ai.Read32(address, value) ||
            g_dsp.Read32(address, value) || g_interrupt_controllers.Read32(address, value) ||
            g_si.Read32(address, value)) {
            return value;
        }
        stop("unimplemented MMIO", address);
    }
    return read_ram<uint32_t>(address);
}
uint64_t Read64Slow(uint32_t address) { return read_ram<uint64_t>(address); }
float ReadFloat32Slow(uint32_t address) { return std::bit_cast<float>(Read32Slow(address)); }
double ReadFloat64Slow(uint32_t address) { return std::bit_cast<double>(Read64Slow(address)); }
void Write8Slow(uint32_t address, uint8_t value) {
    if (address == kRegWgPipe) {
        g_gx.WriteFifo8(value);
        return;
    }
    write_ram(address, value);
}
void Write16Slow(uint32_t address, uint16_t value) {
    if (address == kRegWgPipe) {
        g_gx.WriteFifo16(value);
        return;
    }
    if (IsMmioAddress(address)) {
        if (g_gx.Write16(address, value) || g_vi.Write16(address, value) ||
            g_ai.Write16(address, value) || g_dsp.Write16(address, value) ||
            g_interrupt_controllers.Write16(address, value)) {
            return;
        }
        stop("unimplemented MMIO", address);
    }
    write_ram(address, value);
}
void Write32Slow(uint32_t address, uint32_t value) {
    if (address == kRegWgPipe) {
        g_gx.WriteFifo32(value);
        return;
    }
    if (IsMmioAddress(address)) {
        if (g_vi.Write32(address, value) || g_ai.Write32(address, value) ||
            g_dsp.Write32(address, value) || g_interrupt_controllers.Write32(address, value) ||
            g_si.Write32(address, value)) {
            return;
        }
        stop("unimplemented MMIO", address);
    }
    write_ram(address, value);
}
void Write64Slow(uint32_t address, uint64_t value) {
    if (address == kRegWgPipe) {
        g_gx.WriteFifo32(static_cast<uint32_t>(value >> 32));
        g_gx.WriteFifo32(static_cast<uint32_t>(value & 0xFFFFFFFFu));
        return;
    }
    write_ram(address, value);
}
void WriteFloat32Slow(uint32_t address, double value) {
    Write32Slow(address, std::bit_cast<uint32_t>(static_cast<float>(value)));
}
void WriteFloat64Slow(uint32_t address, double value) {
    Write64Slow(address, std::bit_cast<uint64_t>(value));
}

template <typename T>
T ReadResolvedFallback(uint32_t address) {
    return read_ram<T>(address);
}
template uint8_t ReadResolvedFallback<uint8_t>(uint32_t);
template uint16_t ReadResolvedFallback<uint16_t>(uint32_t);
template uint32_t ReadResolvedFallback<uint32_t>(uint32_t);
template uint64_t ReadResolvedFallback<uint64_t>(uint32_t);
double ReadResolvedFallbackFloat32(uint32_t address) {
    return static_cast<double>(std::bit_cast<float>(read_ram<uint32_t>(address)));
}
double ReadResolvedFallbackFloat64(uint32_t address) {
    return std::bit_cast<double>(read_ram<uint64_t>(address));
}

template <typename T>
void WriteResolvedFallback(uint32_t address, T value) {
    write_ram(address, value);
}
template void WriteResolvedFallback<uint8_t>(uint32_t, uint8_t);
template void WriteResolvedFallback<uint16_t>(uint32_t, uint16_t);
template void WriteResolvedFallback<uint32_t>(uint32_t, uint32_t);
template void WriteResolvedFallback<uint64_t>(uint32_t, uint64_t);

void WriteResolvedFallbackFloat32(uint32_t address, double value) {
    write_ram(address, std::bit_cast<uint32_t>(static_cast<float>(value)));
}
void WriteResolvedFallbackFloat64(uint32_t address, double value) {
    write_ram(address, std::bit_cast<uint64_t>(value));
}
} // namespace MemoryInline

extern "C" {
void GX_HLE_FIFO_WriteFloat(float value) { g_gx.WriteFifoFloat(value); }
void GX_HLE_FIFO_Write32(uint32_t value) { g_gx.WriteFifo32(value); }
void GX_HLE_FIFO_Write16(uint16_t value) { g_gx.WriteFifo16(value); }
void GX_HLE_FIFO_Write8(uint8_t value) { g_gx.WriteFifo8(value); }
void GX_HLE_FIFO_WriteBurst(const uint8_t* data, uint32_t size_bytes) {
    g_gx.WriteFifoBurst(data, size_bytes);
}
}

namespace {

uint32_t PickPendingInterruptIndex(uint32_t tried_mask) {
    const uint32_t pi_pending = g_pi.PendingInterrupts();
    if (pi_pending == 0u) {
        return 32u;
    }
    const uint32_t soft_mask =
        MemoryInline::Read32Slow(0x800000C4u) | MemoryInline::Read32Slow(0x800000C8u);

    const auto eligible = [&](uint32_t index) -> bool {
        if ((tried_mask & (1u << index)) != 0u) {
            return false;
        }
        const uint32_t os_bit = 1u << (31u - index);
        return (soft_mask & os_bit) == 0u;
    };

    if ((pi_pending & sportscompiled::hw::ProcessorInterface::kIntPeFinish) != 0u &&
        eligible(kInterruptIndexPeFinish)) {
        return kInterruptIndexPeFinish;
    }
    if ((pi_pending & sportscompiled::hw::ProcessorInterface::kIntPeToken) != 0u &&
        eligible(kInterruptIndexPeToken)) {
        return kInterruptIndexPeToken;
    }
    if ((pi_pending & sportscompiled::hw::ProcessorInterface::kIntDsp) != 0u) {
        uint16_t csr = 0;
        g_dsp.Read16(sportscompiled::hw::DspController::kRegCsr, csr);
        if ((csr & sportscompiled::hw::DspController::kCsrAidInt) != 0u &&
            (csr & sportscompiled::hw::DspController::kCsrAidIntMask) != 0u &&
            eligible(kInterruptIndexDspAi)) {
            return kInterruptIndexDspAi;
        }
        if ((csr & sportscompiled::hw::DspController::kCsrArInt) != 0u &&
            (csr & sportscompiled::hw::DspController::kCsrArIntMask) != 0u &&
            eligible(kInterruptIndexDspAram)) {
            return kInterruptIndexDspAram;
        }
        if ((csr & sportscompiled::hw::DspController::kCsrDspInt) != 0u &&
            (csr & sportscompiled::hw::DspController::kCsrDspIntMask) != 0u &&
            eligible(kInterruptIndexDsp)) {
            return kInterruptIndexDsp;
        }
    }
    if ((pi_pending & sportscompiled::hw::ProcessorInterface::kIntAi) != 0u &&
        eligible(kInterruptIndexAi)) {
        return kInterruptIndexAi;
    }
    return 32u;
}

void InvokeInterruptHandler(CpuContext& cpu, uint32_t index, uint32_t handler) {
    const uint32_t saved_sp = cpu.gpr[1];
    const uint32_t saved_r2 = cpu.gpr[2];
    const uint32_t saved_r13 = cpu.gpr[13];
    uint32_t saved_volatile[10]{};
    for (size_t i = 0; i < 10; ++i) {
        saved_volatile[i] = cpu.gpr[3 + i];
    }
    const uint32_t saved_lr = cpu.lr;
    const uint32_t saved_ctr = cpu.ctr;
    const uint32_t saved_cr = cpu.cr;
    const uint32_t saved_xer = cpu.xer;
    const uint32_t saved_msr = cpu.msr;

    const uint32_t saved_cur_ctx = MemoryInline::Read32Slow(0x800000D4u);
    const uint32_t saved_cur_ctx_phys = MemoryInline::Read32Slow(0x800000C0u);
    uint32_t guest_os_ctx = saved_cur_ctx;
    if (guest_os_ctx == 0u) {
        guest_os_ctx = saved_sp - 0x380u;
        for (uint32_t off = 0; off < 0x300u; off += 4u) {
            MemoryInline::Write32Slow(guest_os_ctx + off, 0u);
        }
        cpu.gpr[1] = saved_sp - 0x400u;
    } else {
        cpu.gpr[1] = saved_sp - 0x80u;
    }
    cpu.gpr[3] = index;
    cpu.gpr[4] = guest_os_ctx;
    cpu.msr = saved_msr & ~0x8000u;
    InvokeIndirectCpu(handler, &cpu);
    MemoryInline::Write32Slow(0x800000D4u, saved_cur_ctx);
    MemoryInline::Write32Slow(0x800000C0u, saved_cur_ctx_phys);

    cpu.gpr[1] = saved_sp;
    cpu.gpr[2] = saved_r2;
    cpu.gpr[13] = saved_r13;
    for (size_t i = 0; i < 10; ++i) {
        cpu.gpr[3 + i] = saved_volatile[i];
    }
    cpu.lr = saved_lr;
    cpu.ctr = saved_ctr;
    cpu.cr = saved_cr;
    cpu.xer = saved_xer;
    cpu.msr = saved_msr;
}

bool DispatchPendingInterrupts(CpuContext& cpu) {
    static bool in_irq = false;
    if (in_irq || (cpu.msr & 0x8000u) == 0u || cpu.gpr[13] == 0u || cpu.gpr[1] == 0u) {
        return false;
    }
    const uint32_t table = MemoryInline::Read32Slow(cpu.gpr[13] - 25576u);
    if (table == 0u) {
        return false;
    }

    bool dispatched_any = false;
    uint32_t tried_mask = 0u;
    in_irq = true;
    while (true) {
        const uint32_t index = PickPendingInterruptIndex(tried_mask);
        if (index >= 32u) {
            break;
        }
        tried_mask |= (1u << index);
        const uint32_t handler = MemoryInline::Read32Slow(table + index * 4u);
        if (handler == 0u) {
            continue;
        }
        InvokeInterruptHandler(cpu, index, handler);
        dispatched_any = true;
    }
    in_irq = false;
    return dispatched_any;
}

void OnPendingInterrupt(bool pending, void*) {
    if (pending) {
        DispatchPendingInterrupts(GetPersistentCpuContext());
    }
}

} // namespace

int main() {
    if (!initialize_guest_memory()) {
        return 2;
    }
    g_pi.SetMirrorWriteCallback(MirrorWrite32, nullptr);
    g_pi.SetPendingInterruptCallback(OnPendingInterrupt, nullptr);
    g_vi.SetMirrorWriteCallback(MirrorWrite16, nullptr);
    g_gx.SetMirrorWriteCallback(MirrorWrite16, nullptr);
    InitializeDataSections();
    sportscompiled::hw::SeedWiiBootState();
    g_interrupt_controllers.Exi().SetMemoryCallbacks({DmaReadGuestRam, DmaWriteGuestRam, nullptr});
    sportscompiled::hle::ExiHle::Bind(&g_exi_hle);
    sportscompiled::hle::IosHle::Bind(&g_ios_hle);
    sportscompiled::hle::OsAlarmHle::Bind(&g_os_alarm_hle);
    g_os_thread_hle.SetCallbacks(&func_800EE9DC, &func_800F472C, &func_800F4998);
    sportscompiled::hle::OsThreadHle::Bind(&g_os_thread_hle);
    sportscompiled::hle::ViHle::Bind(&g_vi_hle);

    std::fprintf(stderr, "[probe] entering translated Wii Sports startup at 0x%08x\n", kEntry);
    CpuContext& cpu = GetPersistentCpuContext();
    cpu.pc = kEntry;
    InvokeDirectCpu<kEntry>(&cpu);
    std::fputs("[probe] translated startup returned\n", stderr);
    return 0;
}
