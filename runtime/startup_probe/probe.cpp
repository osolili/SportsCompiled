#include "guest_abi/guest_abi.h"
#include "hle/exi_hle.h"
#include "hle/ios_hle.h"
#include "hw/interrupt_controllers.h"
#include "hw/processor_interface.h"
#include "hw/si_controller.h"
#include "hw/wii_boot_state.h"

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
constexpr uint32_t kRegViClk = 0xCC00206Cu;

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
sportscompiled::hw::SiController g_si{g_pi};
sportscompiled::hle::ExiHle g_exi_hle{g_interrupt_controllers.Exi()};
sportscompiled::hle::IosKernel g_ios_kernel;
sportscompiled::hle::IosHle g_ios_hle{g_ios_kernel};
uint16_t g_vi_clk = 0;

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
    std::exit(kBoundary);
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
        !map_aliased_ram("wii-mem2", kMem2Size, kMem2Views, std::size(kMem2Views))) {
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

const TranslatedFunctionInfo* TranslatedFunctionRegistry::FindByAddressPtrSlow(uint32_t address) {
    auto* hle = sportscompiled::hle::ExiHle::LookupHandler(address);
    if (hle == nullptr) {
        hle = sportscompiled::hle::IosHle::LookupHandler(address);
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
    for (const auto& entry : registry) {
        if (entry.address == address) {
            return &entry;
        }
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
        if (address == kRegViClk) {
            return g_vi_clk;
        }
        if (g_interrupt_controllers.Read16(address, value)) {
            return value;
        }
        stop("unimplemented MMIO", address);
    }
    return read_ram<uint16_t>(address);
}
uint32_t Read32Slow(uint32_t address) {
    if (IsMmioAddress(address)) {
        uint32_t value = 0;
        if (g_interrupt_controllers.Read32(address, value) || g_si.Read32(address, value)) {
            return value;
        }
        stop("unimplemented MMIO", address);
    }
    return read_ram<uint32_t>(address);
}
uint64_t Read64Slow(uint32_t address) { return read_ram<uint64_t>(address); }
float ReadFloat32Slow(uint32_t address) { return std::bit_cast<float>(Read32Slow(address)); }
double ReadFloat64Slow(uint32_t address) { return std::bit_cast<double>(Read64Slow(address)); }
void Write8Slow(uint32_t address, uint8_t value) { write_ram(address, value); }
void Write16Slow(uint32_t address, uint16_t value) {
    if (IsMmioAddress(address)) {
        if (address == kRegViClk) {
            g_vi_clk = value;
            return;
        }
        if (g_interrupt_controllers.Write16(address, value)) {
            return;
        }
        stop("unimplemented MMIO", address);
    }
    write_ram(address, value);
}
void Write32Slow(uint32_t address, uint32_t value) {
    if (IsMmioAddress(address)) {
        if (g_interrupt_controllers.Write32(address, value) || g_si.Write32(address, value)) {
            return;
        }
        stop("unimplemented MMIO", address);
    }
    write_ram(address, value);
}
void Write64Slow(uint32_t address, uint64_t value) { write_ram(address, value); }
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
void GX_HLE_FIFO_WriteFloat(float) { stop("unimplemented GX FIFO write", 0xCC008000u); }
void GX_HLE_FIFO_Write32(uint32_t) { stop("unimplemented GX FIFO write", 0xCC008000u); }
void GX_HLE_FIFO_Write16(uint16_t) { stop("unimplemented GX FIFO write", 0xCC008000u); }
void GX_HLE_FIFO_Write8(uint8_t) { stop("unimplemented GX FIFO write", 0xCC008000u); }
void GX_HLE_FIFO_WriteBurst(const uint8_t*, uint32_t) {
    stop("unimplemented GX FIFO write", 0xCC008000u);
}
}

int main() {
    if (!initialize_guest_memory()) {
        return 2;
    }
    InitializeDataSections();
    sportscompiled::hw::SeedWiiBootState();
    g_interrupt_controllers.Exi().SetMemoryCallbacks({DmaReadGuestRam, DmaWriteGuestRam, nullptr});
    sportscompiled::hle::ExiHle::Bind(&g_exi_hle);
    sportscompiled::hle::IosHle::Bind(&g_ios_hle);

    std::fprintf(stderr, "[probe] entering translated Wii Sports startup at 0x%08x\n", kEntry);
    CpuContext& cpu = GetPersistentCpuContext();
    cpu.pc = kEntry;
    InvokeDirectCpu<kEntry>(&cpu);
    std::fputs("[probe] translated startup returned\n", stderr);
    return 0;
}
