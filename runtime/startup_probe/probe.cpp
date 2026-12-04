#include "guest_abi/guest_abi.h"
#include "hle/exi_hle.h"
#include "hle/extracted_disc.h"
#include "hle/ios_hle.h"
#include "hle/os_alarm_hle.h"
#include "hle/os_thread_hle.h"
#include "hle/vi_hle.h"
#include "hw/audio_interface.h"
#include "hw/ax_mixer.h"
#include "hw/dsp_controller.h"
#include "hw/gx_interface.h"
#include "hw/interrupt_controllers.h"
#include "hw/processor_interface.h"
#include "hw/si_controller.h"
#include "hw/video_interface.h"
#include "hw/wii_boot_state.h"
#include "startup_probe/host_audio.h"
#include "startup_probe/remote_motion.h"
#ifdef SPORTS_ENABLE_AURORA
#include "startup_probe/aurora_bridge.h"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

namespace {

constexpr uint32_t kEntry = 0x80006124u;
constexpr uint32_t kAddrMainLoop = 0x801838F8u;
constexpr uint32_t kAddrMeasureEndFrame = 0x800AC038u; // ProcessMeter virtual thunk
constexpr uint32_t kMainLoopEndFrameReturn = 0x80183A60u;
constexpr uint32_t kAddrSceneEnter = 0x80185304u;
constexpr uint32_t kAddrSceneDraw = 0x80185048u;
constexpr uint32_t kAddrKpadRead = 0x800C9604u;
constexpr uint32_t kTitleSceneVtable = 0x803C2680u; // RSPE01 Rev 1
constexpr uint32_t kSportsMenuVtable = 0x803C2DC8u;
constexpr uint32_t kPlayerSelectVtable = 0x803C1FD8u;
constexpr uint32_t kTennisSceneVtable = 0x803C3730u;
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
bool g_disc_mounted = false;
bool g_read_title_music = false;
enum class Checkpoint {
    None, Frame, TitleScene, TitleHandoff, AudioDma, TitleAudio, TitlePlayback,
    RemoteButtons, SportsMenu, PlayerSelect, TennisScene, TennisSwing
};
Checkpoint g_checkpoint = Checkpoint::None;
uint32_t g_entered_title = 0;
bool g_drew_title = false;
uint64_t g_audio_dma_blocks = 0;
uint64_t g_audio_dma_nonzero_blocks = 0;
unsigned g_audio_dma_interrupts = 0;
unsigned g_title_ax_lists = 0;
using sportscompiled::probe::kAudioSampleRate;
using sportscompiled::probe::kPcmFrameBytes;
constexpr uint32_t kTitleAudioRate = kAudioSampleRate;
std::array<uint8_t, kTitleAudioRate * kPcmFrameBytes * 2> g_title_pcm{};
size_t g_title_pcm_bytes = 0;
size_t g_title_pcm_nonzero_blocks = 0;
const char* g_title_pcm_path = nullptr;
constexpr uint16_t kRemoteAAndB = 0x0C00;
constexpr uint16_t kRemoteA = 0x0800;
constexpr uint16_t kRemoteRight = 0x0002;
constexpr uint16_t kRemoteLeft = 0x0001;
constexpr uint16_t kRemoteDown = 0x0004;
constexpr uint16_t kRemoteUp = 0x0008;
enum class RemoteSample { Neutral, Press, Held, Release, Done };
RemoteSample g_remote_sample = RemoteSample::Neutral;
bool g_remote_changed = false;
uint32_t g_title_frames = 0;
uint32_t g_remote_release_frame = 0;
uint32_t g_entered_sports_menu = 0;
uint32_t g_entered_player_select = 0;
uint32_t g_entered_tennis = 0;
unsigned g_tennis_swing_frames = 0;
enum class TennisMotion { WaitingForRest, WaitingForImpulse, WaitingForRecovery, Observed };
TennisMotion g_tennis_motion = TennisMotion::WaitingForRest;
constexpr unsigned kFirstSwingFrame = 160;
constexpr unsigned kTennisSwingFrameLimit = 360;

bool IsMenuCheckpoint() {
    return g_checkpoint == Checkpoint::SportsMenu ||
           g_checkpoint == Checkpoint::PlayerSelect ||
           g_checkpoint == Checkpoint::TennisScene ||
           g_checkpoint == Checkpoint::TennisSwing;
}

bool IsTennisCheckpoint() {
    return g_checkpoint == Checkpoint::TennisScene ||
           g_checkpoint == Checkpoint::TennisSwing;
}

bool IsRemoteCheckpoint() {
    return g_checkpoint == Checkpoint::RemoteButtons || IsMenuCheckpoint();
}
bool g_play_audio = false;
bool AudioDmaEnabled() {
    return g_play_audio || g_checkpoint == Checkpoint::AudioDma || g_checkpoint == Checkpoint::TitleAudio;
}
bool RealtimeAudioEnabled() {
    return g_play_audio && g_drew_title;
}
bool DispatchPendingInterrupts(CpuContext& cpu);

#ifdef SPORTS_ENABLE_AURORA
constexpr uint32_t kAddrSetTexCopyDst = 0x800DEEB8u;
bool g_render = false;
bool g_preview_efb = false;
#endif
bool g_keyboard_remote = false;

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

void ObserveAudioDma(std::span<const uint8_t> block, void*) {
    const bool nonzero = std::ranges::any_of(block, [](uint8_t byte) { return byte != 0; });
    if (g_drew_title) {
        ++g_audio_dma_blocks;
        g_audio_dma_nonzero_blocks += nonzero;
    }
    const bool title_audio = g_drew_title && g_read_title_music;
    const bool capture = g_checkpoint == Checkpoint::TitleAudio && title_audio &&
                         (nonzero || g_title_pcm_bytes != 0) &&
                         block.size() <= g_title_pcm.size() - g_title_pcm_bytes;
    bool play = RealtimeAudioEnabled();
#ifdef SPORTS_ENABLE_AURORA
    if (g_checkpoint == Checkpoint::TitlePlayback) {
        static bool started = false;
        started = started || (title_audio && nonzero);
        play = started;
    }
#endif
    if (!capture && !play) {
        return;
    }
    // Wii AI gets right/left big-endian s16; WAV and the SDL input are left/right little-endian s16.
    std::array<uint8_t, sportscompiled::hw::DspController::kAiDmaBlockBytes> pcm;
    for (size_t i = 0; i < block.size(); i += kPcmFrameBytes) {
        pcm[i] = block[i + 3];
        pcm[i + 1] = block[i + 2];
        pcm[i + 2] = block[i + 1];
        pcm[i + 3] = block[i];
    }
    if (capture) {
        std::memcpy(g_title_pcm.data() + g_title_pcm_bytes, pcm.data(), block.size());
        g_title_pcm_bytes += block.size();
        g_title_pcm_nonzero_blocks += nonzero;
    }
#ifdef SPORTS_ENABLE_AURORA
    if (play) {
        sportscompiled::probe::QueueHostAudio({pcm.data(), block.size()});
    }
#endif
}

bool WriteTitleAudioWave() {
    std::array<uint8_t, 44> header{};
    const auto put = [&](size_t offset, uint32_t value, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            header[offset + i] = static_cast<uint8_t>(value >> (8 * i));
        }
    };
    std::memcpy(header.data(), "RIFF", 4);
    put(4, 36 + g_title_pcm.size(), 4);
    std::memcpy(header.data() + 8, "WAVEfmt ", 8);
    put(16, 16, 4); // PCM format chunk size
    put(20, 1, 2);  // Linear PCM
    put(22, 2, 2);
    put(24, kTitleAudioRate, 4);
    put(28, kTitleAudioRate * kPcmFrameBytes, 4);
    put(32, kPcmFrameBytes, 2);
    put(34, 16, 2);
    std::memcpy(header.data() + 36, "data", 4);
    put(40, g_title_pcm.size(), 4);

    auto* out = std::fopen(g_title_pcm_path, "wb");
    if (out == nullptr) {
        std::perror(g_title_pcm_path);
        return false;
    }
    const bool wrote = std::fwrite(header.data(), 1, header.size(), out) == header.size() &&
                       std::fwrite(g_title_pcm.data(), 1, g_title_pcm.size(), out) == g_title_pcm.size();
    const bool closed = std::fclose(out) == 0;
    if (!wrote || !closed) {
        std::perror(g_title_pcm_path);
        return false;
    }
    return true;
}

void PumpAudioDma(CpuContext& cpu) {
    if (!AudioDmaEnabled()) {
        return;
    }
    using namespace std::chrono;
    const auto now = steady_clock::now();
    static auto last = now;
    static bool advancing = false;
    if (advancing) {
        return;
    }
    constexpr auto slice = nanoseconds{1'000'000};
    const bool realtime = RealtimeAudioEnabled();
    // Keep the startup and headless clocks unchanged. Live title audio must
    // keep up across frame presents; service interrupts between slices.
    auto elapsed = std::min(duration_cast<nanoseconds>(now - last), realtime ? 96 * slice : slice);
    last = now;
    advancing = true;
    while (elapsed > nanoseconds::zero()) {
        const auto step = std::min(elapsed, slice);
        g_dsp.AdvanceAudioDma(static_cast<uint32_t>(step.count()));
        elapsed -= step;
        if (realtime) {
            DispatchPendingInterrupts(cpu);
        }
    }
    advancing = false;
}

bool DmaWriteGuestRam(uint32_t guest_address, const uint8_t* src, size_t length, void*) {
    if (!Memory::Contains(guest_address, length)) {
        return false;
    }
    std::memcpy(Memory::GetPointer(guest_address, length), src, length);
    return true;
}

void RunAxCommandList(uint32_t address, uint16_t bytes, void*) {
    static sportscompiled::hw::AxMixer mixer({DmaReadGuestRam, DmaWriteGuestRam, nullptr});
    const bool mixed = mixer.Process(address, bytes);
    if (g_drew_title && mixed) {
        ++g_title_ax_lists;
    }
}

std::span<const uint8_t> ReadGxDisplayList(uint32_t address, uint32_t length, void*) {
    if (length == 0 || !Memory::Contains(address, length)) {
        return {};
    }
    return {Memory::GetPointer(address, length), length};
}

bool WriteGxFifoMemory(uint32_t address, std::span<const uint8_t> bytes, void*) {
    return DmaWriteGuestRam(address | 0x80000000u, bytes.data(), bytes.size(), nullptr);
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

void WrapMainLoop(CpuContext* ctx) {
    std::fprintf(stderr, "[probe] entering translated mainLoop at 0x%08x\n", kAddrMainLoop);
    if (!g_disc_mounted) {
        std::fputs("[probe] mainLoop requires a local disc; pass --disc-dir PATH\n", stderr);
        std::_Exit(kBoundary);
    }
    func_801838F8(ctx);
}

void WrapMeasureEndFrame(CpuContext* ctx) {
    const bool from_main_loop = ctx->lr == kMainLoopEndFrameReturn;
    func_800AC038(ctx);
    if (from_main_loop) {
        PumpAudioDma(*ctx);
        if (g_drew_title) {
            ++g_title_frames;
        }
        // Let the retail title finish its intro before sending a single A+B
        // press. The button transport check does not need the intro to end.
        if (IsRemoteCheckpoint() && g_drew_title &&
            (!IsMenuCheckpoint() || g_title_frames >= 180) &&
            (g_remote_changed || g_remote_sample == RemoteSample::Neutral)) {
            g_remote_changed = false;
            if (g_remote_sample == RemoteSample::Done) {
                std::fputs("[probe] title received neutral, A+B press, hold and release through KPAD\n",
                           stderr);
                if (g_checkpoint == Checkpoint::RemoteButtons) {
                    std::_Exit(0);
                }
                g_remote_release_frame = g_title_frames;
            } else {
                const bool pressed = g_remote_sample == RemoteSample::Press ||
                                     g_remote_sample == RemoteSample::Held;
                g_ios_kernel.SetRemoteButtons(pressed ? kRemoteAAndB : 0u);
            }
        }
        if (IsMenuCheckpoint() && g_remote_release_frame != 0) {
            // Fresh virtual NAND: choose No at “Create a save file?”, then
            // Yes at “Continue without saving?”. Separate selection and confirm.
            switch (g_title_frames - g_remote_release_frame) {
            case 180: g_ios_kernel.SetRemoteButtons(kRemoteRight); break;
            case 186: g_ios_kernel.SetRemoteButtons(0); break;
            case 210: g_ios_kernel.SetRemoteButtons(kRemoteA); break;
            case 216: g_ios_kernel.SetRemoteButtons(0); break;
            case 300: g_ios_kernel.SetRemoteButtons(kRemoteLeft); break;
            case 306: g_ios_kernel.SetRemoteButtons(0); break;
            case 330: g_ios_kernel.SetRemoteButtons(kRemoteA); break;
            case 336: g_ios_kernel.SetRemoteButtons(0); break;
            default: break;
            }
        }
        if (g_checkpoint == Checkpoint::AudioDma && g_audio_dma_interrupts >= 4 &&
            g_title_ax_lists >= 4 && g_audio_dma_blocks >= 48) {
            std::fprintf(stderr,
                         "[probe] title audio DMA clocked (%u AX lists, %u AID IRQs, %llu blocks, "
                         "%llu nonzero; not a playback check)\n",
                         g_title_ax_lists, g_audio_dma_interrupts,
                         static_cast<unsigned long long>(g_audio_dma_blocks),
                         static_cast<unsigned long long>(g_audio_dma_nonzero_blocks));
            std::_Exit(0);
        }
        if (g_checkpoint == Checkpoint::TitleAudio && g_title_pcm_bytes == g_title_pcm.size()) {
            if (g_title_pcm_nonzero_blocks < 4000 || g_title_ax_lists < 100 ||
                g_audio_dma_interrupts < 100) {
                std::fprintf(stderr, "[probe] title PCM lacked sustained output (%zu nonzero blocks)\n",
                             g_title_pcm_nonzero_blocks);
                std::_Exit(1);
            }
            if (!WriteTitleAudioWave()) {
                std::_Exit(1);
            }
            std::fprintf(stderr, "[probe] captured 2 seconds of title DMA PCM (%zu nonzero blocks) to %s\n",
                         g_title_pcm_nonzero_blocks, g_title_pcm_path);
            std::_Exit(0);
        }
    }
    static bool first = true;
    if (from_main_loop && first) {
        first = false;
        const uint64_t disc_reads = g_ios_kernel.CompletedDiscReads();
        std::fprintf(stderr, "[probe] completed first mainLoop iteration (%llu disc reads)\n",
                     static_cast<unsigned long long>(disc_reads));
        if (g_checkpoint == Checkpoint::Frame) {
            std::_Exit(disc_reads != 0 ? 0 : 1);
        }
    }
}

void ObserveTennisMotion(uint32_t samples) {
    // RSPE01 Rev 1 KPADStatus::acc transforms HID axes to (-X, -Z, Y).
    // A level remote therefore rests at (0, -1, 0) G in guest space.
    const auto x = std::bit_cast<float>(read_ram<uint32_t>(samples + 0x0C));
    const auto y = std::bit_cast<float>(read_ram<uint32_t>(samples + 0x10));
    const auto z = std::bit_cast<float>(read_ram<uint32_t>(samples + 0x14));
    const bool at_rest = x > -0.5f && x < 0.5f && y > -1.5f && y < -0.5f &&
                         z > -0.5f && z < 0.5f;
    const bool impulse = x < -2.f && y < -2.f && z > 1.f;
    if (g_tennis_motion == TennisMotion::WaitingForRest &&
        g_tennis_swing_frames < kFirstSwingFrame && at_rest) {
        g_tennis_motion = TennisMotion::WaitingForImpulse;
    } else if (g_tennis_motion == TennisMotion::WaitingForImpulse &&
               g_tennis_swing_frames >= kFirstSwingFrame && impulse) {
        g_tennis_motion = TennisMotion::WaitingForRecovery;
        std::fprintf(stderr, "[probe] Tennis KPAD motion: impulse (%.2f, %.2f, %.2f) G\n",
                     x, y, z);
    } else if (g_tennis_motion == TennisMotion::WaitingForRecovery && at_rest) {
        g_tennis_motion = TennisMotion::Observed;
        std::fputs("[probe] Tennis KPAD motion: observed rest, impulse, and recovery\n", stderr);
    }
}

void WrapKpadRead(CpuContext* ctx) {
    const uint32_t channel = ctx->gpr[3];
    const uint32_t samples = ctx->gpr[4];
    func_800C9604(ctx);
    if (channel != 0 || static_cast<int32_t>(ctx->gpr[3]) <= 0 ||
        !Memory::Contains(samples, 0x60) || read_ram<uint8_t>(samples + 0x5D) != 0) {
        return;
    }
    if (g_checkpoint == Checkpoint::TennisSwing && g_tennis_swing_frames != 0 &&
        g_tennis_motion != TennisMotion::Observed) {
        ObserveTennisMotion(samples);
    }
    if (!g_drew_title || (IsMenuCheckpoint() && g_title_frames < 180) || g_remote_changed) {
        return;
    }
    const uint32_t held = read_ram<uint32_t>(samples);
    const uint32_t triggered = read_ram<uint32_t>(samples + 4);
    const uint32_t released = read_ram<uint32_t>(samples + 8);
    auto next = g_remote_sample;
    switch (g_remote_sample) {
    case RemoteSample::Neutral:
        if ((held & kRemoteAAndB) == 0) next = RemoteSample::Press;
        break;
    case RemoteSample::Press:
        if ((triggered & kRemoteAAndB) == kRemoteAAndB) next = RemoteSample::Held;
        break;
    case RemoteSample::Held:
        if ((held & kRemoteAAndB) == kRemoteAAndB && (triggered & kRemoteAAndB) == 0) {
            next = RemoteSample::Release;
        }
        break;
    case RemoteSample::Release:
        if ((released & kRemoteAAndB) == kRemoteAAndB) next = RemoteSample::Done;
        break;
    case RemoteSample::Done:
        break;
    }
    if (next != g_remote_sample) {
        std::fprintf(stderr, "[probe] KPAD channel 0: hold=%04x trigger=%04x release=%04x\n",
                     held, triggered, released);
        g_remote_sample = next;
        g_remote_changed = true;
    }
}

bool HasSceneVtable(uint32_t scene, uint32_t vtable) {
    return scene != 0 && Memory::Contains(scene, 4) &&
           read_ram<uint32_t>(scene) == vtable;
}

void WrapSceneEnter(CpuContext* ctx) {
    const uint32_t scene = ctx->gpr[3];
    const bool title = HasSceneVtable(scene, kTitleSceneVtable);
    const bool menu = (g_keyboard_remote ||
                       (IsMenuCheckpoint() && g_remote_sample == RemoteSample::Done)) &&
                       HasSceneVtable(scene, kSportsMenuVtable);
    const bool player_select = (g_keyboard_remote ||
        ((g_checkpoint == Checkpoint::PlayerSelect || IsTennisCheckpoint()) &&
         g_entered_sports_menu != 0)) &&
        HasSceneVtable(scene, kPlayerSelectVtable);
    const bool tennis = (g_keyboard_remote ||
        (IsTennisCheckpoint() && g_entered_player_select != 0)) &&
        HasSceneVtable(scene, kTennisSceneVtable);
    func_80185304(ctx);
    if (title) {
        g_entered_title = scene;
        std::fputs("[probe] title scene enter returned\n", stderr);
    }
    if (menu) {
        g_entered_sports_menu = scene;
        std::fputs("[probe] sports menu enter returned\n", stderr);
    }
    if (player_select) {
        g_entered_player_select = scene;
        std::fputs("[probe] player select enter returned\n", stderr);
    }
    if (tennis) {
        g_entered_tennis = scene;
        g_ios_kernel.SetRemoteButtons(0);
        g_ios_kernel.SetRemotePointer(0, 0, false);
        std::fputs("[probe] tennis scene enter returned\n", stderr);
    }
}

// Read the retail Rev 1 setup state only to time input. All choices go through
// the Wii Remote; the script never writes guest scene state.
void DrivePlayerSelectToTennis(uint32_t scene) {
    static unsigned player_select_frames = 0;
    static unsigned mii_frames = 0;
    static unsigned hand_frames = 0;
    static unsigned play_confirm_frames = 0;
    static unsigned confirm_open_frames = 0;
    static unsigned confirm_ready_frames = 0;
    ++player_select_frames;

    const auto state = Memory::Contains(scene, 72) ? read_ram<uint32_t>(scene + 68) : ~0u;
    const auto menu_ptr = Memory::Contains(scene, 136) ? read_ram<uint32_t>(scene + 132) : 0u;
    const bool mii_menu_open = menu_ptr != 0 && Memory::Contains(menu_ptr, 16) &&
                               read_ram<uint32_t>(menu_ptr + 12) >= 1u;

    if (player_select_frames == 60) g_ios_kernel.SetRemotePointer(558, 187, true);
    if (player_select_frames == 110) g_ios_kernel.SetRemoteButtons(kRemoteA);
    if (player_select_frames == 125) {
        g_ios_kernel.SetRemoteButtons(0);
        g_ios_kernel.SetRemotePointer(0, 0, false);
    }
    if (state == 6 && mii_menu_open) {
        ++mii_frames;
        if (mii_frames == 40 || mii_frames == 120) g_ios_kernel.SetRemoteButtons(kRemoteA);
        if (mii_frames == 55 || mii_frames == 135) g_ios_kernel.SetRemoteButtons(0);
    }
    if (state == 9) {
        ++hand_frames;
        if (hand_frames == 60) g_ios_kernel.SetRemoteButtons(kRemoteA);
        if (hand_frames == 75) g_ios_kernel.SetRemoteButtons(0);
    } else if (state == 10 || state == 11) {
        g_ios_kernel.SetRemoteButtons(0);
    }
    if (state == 12) {
        ++play_confirm_frames;
        constexpr uint32_t kPlayConfirmController = 0x804BF710u;
        const auto controller = read_ram<uint32_t>(kPlayConfirmController);
        const auto dialog = controller != 0 && Memory::Contains(controller, 56) ?
                            read_ram<uint32_t>(controller + 52) : 0u;
        if (dialog == 0 || !Memory::Contains(dialog, 17)) {
            return;
        }
        const auto dialog_state = read_ram<uint32_t>(dialog);
        const bool dialog_ready = read_ram<uint8_t>(dialog + 16) == 0;
        if (dialog_state == 2 && dialog_ready && ++confirm_open_frames == 30) {
            // Keep A held through the intermediate state-5 transition into state 6.
            g_ios_kernel.SetRemoteButtons(kRemoteA);
        }
        if (dialog_state == 6 && dialog_ready) {
            switch (++confirm_ready_frames) {
            case 1: case 130: case 175: g_ios_kernel.SetRemoteButtons(0); break;
            case 105: g_ios_kernel.SetRemotePointer(440, 300, true); break;
            case 120: g_ios_kernel.SetRemoteButtons(kRemoteAAndB); break;
            case 145: case 190: g_ios_kernel.SetRemotePointer(0, 0, false); break;
            case 150: g_ios_kernel.SetRemotePointer(584, 300, true); break;
            case 165: g_ios_kernel.SetRemoteButtons(kRemoteA); break;
            default: break;
            }
        }
        if (dialog_state > 6 && (play_confirm_frames % 15) == 0) {
            g_ios_kernel.SetRemoteButtons(0);
            g_ios_kernel.SetRemotePointer(0, 0, false);
        }
    }
    if (state > 12) {
        g_ios_kernel.SetRemoteButtons(0);
        g_ios_kernel.SetRemotePointer(0, 0, false);
    }
}

void WrapSceneDraw(CpuContext* ctx) {
    const uint32_t scene = ctx->gpr[3];
    const bool title = scene == g_entered_title && HasSceneVtable(scene, kTitleSceneVtable);
    const bool menu = scene == g_entered_sports_menu &&
                      HasSceneVtable(scene, kSportsMenuVtable);
    const bool player_select = scene == g_entered_player_select &&
                               HasSceneVtable(scene, kPlayerSelectVtable);
    const bool tennis = scene == g_entered_tennis &&
                        HasSceneVtable(scene, kTennisSceneVtable);
    const size_t initial_draws = g_gx.DrawCount();
    func_80185048(ctx);
    const bool drew = g_gx.DrawCount() != initial_draws;
#ifdef SPORTS_ENABLE_AURORA
    if (g_render && (title || menu || player_select || tennis) && drew) {
        using sportscompiled::probe::DrawnScene;
        const auto drawn = title ? DrawnScene::Title :
                           menu ? DrawnScene::SportsMenu :
                           player_select ? DrawnScene::PlayerSelect : DrawnScene::Tennis;
        sportscompiled::probe::MarkAuroraSceneDraw(drawn);
    }
#endif
    if (menu && (g_checkpoint == Checkpoint::PlayerSelect || IsTennisCheckpoint())) {
        // Wait for the menu animation, move down and back to the first
        // sport, then confirm. All input goes through the Wii Remote.
        static unsigned menu_frames = 0;
        switch (++menu_frames) {
        case 75: g_ios_kernel.SetRemoteButtons(kRemoteDown); break;
        case 105: g_ios_kernel.SetRemoteButtons(kRemoteUp); break;
        case 135: g_ios_kernel.SetRemoteButtons(kRemoteA); break;
        case 84: case 114: case 150: g_ios_kernel.SetRemoteButtons(0); break;
        default: break;
        }
    }
    if (player_select && drew && IsTennisCheckpoint()) {
        DrivePlayerSelectToTennis(scene);
    }
#ifdef SPORTS_ENABLE_AURORA
    const bool headless = !g_render;
#else
    constexpr bool headless = true;
#endif
    if (tennis && drew && g_checkpoint == Checkpoint::TennisSwing) {
        using namespace sportscompiled::probe;
        const unsigned tennis_frames = ++g_tennis_swing_frames;
        if (tennis_frames == 60) g_ios_kernel.SetRemoteButtons(kRemoteA);
        if (tennis_frames == 75) g_ios_kernel.SetRemoteButtons(0);
        auto accel = kRestAccel;
        for (const unsigned start : {kFirstSwingFrame, 220u, 290u}) {
            if (tennis_frames >= start && tennis_frames < start + kSwingFrames) {
                accel = SwingAccel(tennis_frames - start);
                break;
            }
        }
        g_ios_kernel.SetRemoteAccel(accel[0], accel[1], accel[2]);
        if (g_tennis_motion == TennisMotion::Observed && headless) {
            std::_Exit(0);
        }
        if (tennis_frames >= kTennisSwingFrameLimit && g_tennis_motion != TennisMotion::Observed) {
            std::fputs("[probe] Tennis KPAD motion check did not observe rest, impulse, and recovery\n", stderr);
            std::_Exit(1);
        }
    }
    if (headless) {
        if (menu && g_checkpoint == Checkpoint::SportsMenu) {
            std::fputs("[probe] sports menu draw returned after scripted Wii Remote input\n", stderr);
            std::_Exit(0);
        }
        if (player_select && drew && g_checkpoint == Checkpoint::PlayerSelect) {
            std::fputs("[probe] player select drew after scripted Wii Remote input\n", stderr);
            std::_Exit(0);
        }
        if (tennis && drew && g_checkpoint == Checkpoint::TennisScene) {
            std::fputs("[probe] tennis scene drew after scripted Wii Remote input\n", stderr);
            std::_Exit(0);
        }
    }
    if (title && !g_drew_title) {
        g_drew_title = true;
        std::fputs("[probe] title scene draw returned\n", stderr);
        if (g_checkpoint == Checkpoint::TitleScene) {
            std::_Exit(g_ios_kernel.CompletedDiscReads() != 0 ? 0 : 1);
        }
    }
}

#ifdef SPORTS_ENABLE_AURORA
void StopPresentation() {
    sportscompiled::probe::StopHostAudio();
    sportscompiled::probe::StopAurora();
}

void WrapSetTexCopyDst(CpuContext* ctx) {
    sportscompiled::probe::SetAuroraTextureCopyDestination(ctx->gpr[3] & 0xFFFFu,
        ctx->gpr[4] & 0xFFFFu, ctx->gpr[5], ctx->gpr[6] != 0);
    func_800DEEB8(ctx);
}

void OnAuroraRetrace(CpuContext* ctx) {
    using sportscompiled::probe::DrawnScene;
    // VIGetCurrentFrameBuffer in RSPE01 Rev 1 reads this SDK global.
    const uint32_t xfb = read_ram<uint32_t>(ctx->gpr[13] - 25320u);
    const bool output_enabled =
        (g_vi.ReadRegByOffset(sportscompiled::hw::VideoInterface::kVerticalTimingOffset) &
         sportscompiled::hw::VideoInterface::kActiveVideoLinesMask) != 0;
    const auto result = sportscompiled::probe::PresentAuroraXfb(xfb, output_enabled);
    if (g_keyboard_remote) {
        const auto remote = sportscompiled::probe::ReadAuroraRemoteInput();
        g_ios_kernel.SetRemoteButtons(remote.buttons);
        g_ios_kernel.SetRemotePointer(remote.camera_x, remote.camera_y, remote.pointing);
        g_ios_kernel.SetRemoteAccel(remote.accel[0], remote.accel[1], remote.accel[2]);
    }
    const bool presented = output_enabled && result.presented && result.draw_calls != 0;
    if (presented && result.scene == DrawnScene::Title) {
        static bool reported = false;
        if (!reported) {
            std::fprintf(stderr, "[probe] presented title %s 0x%08x (%u Aurora draw calls)\n",
                         g_preview_efb ? "EFB preview at VI handoff" : "XFB", xfb, result.draw_calls);
            reported = true;
        }
        if (g_checkpoint == Checkpoint::TitleHandoff) {
            StopPresentation();
            std::_Exit(0);
        }
    }
    if (g_play_audio) {
        const auto audio = sportscompiled::probe::GetHostAudioStatus();
        if (audio.failed) {
            StopPresentation();
            std::_Exit(2);
        }
        if (g_checkpoint == Checkpoint::TitlePlayback && presented && result.scene == DrawnScene::Title) {
            static unsigned title_presents_with_audio = 0;
            title_presents_with_audio += audio.consumed_frames != 0;
            if (audio.consumed_frames >= 2u * kAudioSampleRate && title_presents_with_audio >= 30 &&
                g_audio_dma_nonzero_blocks >= 4000 && g_title_ax_lists >= 100 &&
                g_audio_dma_interrupts >= 100) {
                std::fprintf(stderr,
                    "[probe] title SDL playback: %llu frames consumed, %llu dropped, "
                    "%u empty periods, %u title presents during playback\n",
                    static_cast<unsigned long long>(audio.consumed_frames),
                    static_cast<unsigned long long>(audio.dropped_frames),
                    audio.empty_periods, title_presents_with_audio);
                StopPresentation();
                std::_Exit(audio.dropped_frames == 0 && audio.empty_periods == 0 ? 0 : 1);
            }
        }
    }
    if (presented && result.scene == DrawnScene::SportsMenu) {
        static bool reported = false;
        if (!reported) {
            std::fprintf(stderr, "[probe] presented sports menu XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
            reported = true;
        }
        if (g_checkpoint == Checkpoint::SportsMenu) {
            StopPresentation();
            std::_Exit(0);
        }
    }
    if (presented && result.scene == DrawnScene::PlayerSelect) {
        static bool reported = false;
        if (!reported) {
            std::fprintf(stderr, "[probe] presented player select XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
            reported = true;
        }
        if (g_checkpoint == Checkpoint::PlayerSelect) {
            StopPresentation();
            std::_Exit(0);
        }
    }
    if (presented && result.scene == DrawnScene::Tennis) {
        static unsigned tennis_presents = 0;
        if (tennis_presents == 0) {
            std::fprintf(stderr, "[probe] presented tennis XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
        }
        ++tennis_presents;
        if (g_checkpoint == Checkpoint::TennisScene && tennis_presents >= 15) {
            StopPresentation();
            std::_Exit(0);
        }
        if (g_checkpoint == Checkpoint::TennisSwing && tennis_presents >= 15 &&
            g_tennis_motion == TennisMotion::Observed) {
            StopPresentation();
            std::_Exit(0);
        }
    }
    if (result.quit) {
        StopPresentation();
        std::_Exit(g_checkpoint == Checkpoint::None ? 0 : 1);
    }
}
#endif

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
    const bool realtime = RealtimeAudioEnabled();
    if (!realtime) {
        PumpAudioDma(*ctx);
    }
    ctx->msr = saved_msr | 0x8000u;
    const unsigned aid_before = g_audio_dma_interrupts;
    if (realtime) {
        PumpAudioDma(*ctx);
    }
    const bool dispatched = DispatchPendingInterrupts(*ctx) || g_audio_dma_interrupts != aid_before;
    ctx->msr = (ctx->msr & ~0x8000u) | (saved_msr & 0x8000u);

    const bool pumped_alarm = sportscompiled::hle::OsAlarmHle::PumpBoundAlarms(ctx);
    const bool pumped_ios = sportscompiled::hle::IosHle::PumpBoundCallbacks(ctx);
    if (dispatched || pumped_alarm || pumped_ios) {
        return; // Give the caller a chance to recheck its wait condition.
    }

    uint32_t run_queue_bits =
        ctx->gpr[13] != 0u ? MemoryInline::Read32Slow(ctx->gpr[13] - 25552u) : 0u;
    if (run_queue_bits != 0u) {
        func_800F5260(ctx);
        return;
    }
    sportscompiled::hle::ViHle::PumpBoundRetrace(ctx);
    run_queue_bits =
        ctx->gpr[13] != 0u ? MemoryInline::Read32Slow(ctx->gpr[13] - 25552u) : 0u;
    if (run_queue_bits != 0u) {
        func_800F5260(ctx);
    }
}

} // namespace

const TranslatedFunctionInfo* TranslatedFunctionRegistry::FindByAddressPtrSlow(uint32_t address) {
    if (IsRemoteCheckpoint() && address == kAddrKpadRead) {
        static const TranslatedFunctionInfo entry{
            .address = kAddrKpadRead, .rawCpuInvoker = &WrapKpadRead};
        return &entry;
    }
#ifdef SPORTS_ENABLE_AURORA
    if (g_render && address == kAddrSetTexCopyDst) {
        static const TranslatedFunctionInfo tex_copy_entry{
            .address = kAddrSetTexCopyDst, .rawCpuInvoker = &WrapSetTexCopyDst};
        return &tex_copy_entry;
    }
#endif
    if (address == kAddrMainLoop) {
        static const TranslatedFunctionInfo main_loop_entry{
            .address = kAddrMainLoop, .rawCpuInvoker = &WrapMainLoop};
        return &main_loop_entry;
    }
    if (address == kAddrMeasureEndFrame) {
        static const TranslatedFunctionInfo end_frame_entry{
            .address = kAddrMeasureEndFrame, .rawCpuInvoker = &WrapMeasureEndFrame};
        return &end_frame_entry;
    }
    if (address == kAddrSceneEnter) {
        static const TranslatedFunctionInfo scene_enter_entry{
            .address = kAddrSceneEnter, .rawCpuInvoker = &WrapSceneEnter};
        return &scene_enter_entry;
    }
    if (address == kAddrSceneDraw) {
        static const TranslatedFunctionInfo scene_draw_entry{
            .address = kAddrSceneDraw, .rawCpuInvoker = &WrapSceneDraw};
        return &scene_draw_entry;
    }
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
    if (address == sportscompiled::hw::ProcessorInterface::kRegCpFifoWrite) {
        // The SDK switches the CPU FIFO and resets the write-gather pipe when
        // it starts recording a display list. Discard its uncommitted tail.
        g_gx.ResetWriteGatherPipe();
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
    if (AudioDmaEnabled() && g_drew_title && index == kInterruptIndexDspAi) {
        ++g_audio_dma_interrupts;
    }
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

bool ReadExtractedDisc(uint64_t offset, std::span<uint8_t> out, void* user_data) {
    const auto& disc = *static_cast<const sportscompiled::hle::ExtractedDisc*>(user_data);
    if (!disc.Read(offset, out)) {
        std::fprintf(stderr, "[probe] unsupported disc read at byte offset 0x%llx (%zu bytes)\n",
                     static_cast<unsigned long long>(offset), out.size());
        return false;
    }
    if (g_ios_kernel.CompletedDiscReads() == 0) {
        std::fprintf(stderr, "[probe] first disc read at byte offset 0x%llx (%zu bytes)\n",
                     static_cast<unsigned long long>(offset), out.size());
    }
    if (!g_read_title_music) {
        const auto* file = disc.FileAt(offset);
        if (file != nullptr && file->filename() == "RP_SportsCommon_Bgm_Title.t.32.c4.brstm") {
            g_read_title_music = true;
            std::fputs("[probe] read title music stream from disc\n", stderr);
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const bool mount_disc = argc >= 3 && std::string_view(argv[1]) == "--disc-dir";
    bool valid_options = argc == 1 || (argc == 3 && mount_disc);
    if (mount_disc && argc >= 4) {
        const std::string_view option = argv[3];
        valid_options = argc == 4;
        if (option == "--check-frame") {
            g_checkpoint = Checkpoint::Frame;
        } else if (option == "--check-title-scene") {
            g_checkpoint = Checkpoint::TitleScene;
        } else if (option == "--check-audio-dma") {
            g_checkpoint = Checkpoint::AudioDma;
        } else if (option == "--check-title-audio") {
            g_checkpoint = Checkpoint::TitleAudio;
            valid_options = argc == 5 && argv[4][0] != '\0';
            if (valid_options) {
                g_title_pcm_path = argv[4];
            }
        } else if (option == "--check-remote-buttons") {
            g_checkpoint = Checkpoint::RemoteButtons;
        } else if (option == "--check-sports-menu" || option == "--check-player-select" ||
                   option == "--check-tennis-scene" || option == "--check-tennis-swing") {
            g_checkpoint = option == "--check-sports-menu" ? Checkpoint::SportsMenu :
                           option == "--check-player-select" ? Checkpoint::PlayerSelect :
                           option == "--check-tennis-scene" ? Checkpoint::TennisScene :
                           Checkpoint::TennisSwing;
#ifdef SPORTS_ENABLE_AURORA
            valid_options = true;
            for (int i = 4; i < argc; ++i) {
                const std::string_view flag = argv[i];
                if (flag == "--render" && !g_render) {
                    g_render = true;
                } else if (flag == "--audio" && !g_play_audio) {
                    g_play_audio = true;
                } else {
                    valid_options = false;
                    break;
                }
            }
            if (g_play_audio && !g_render) {
                valid_options = false;
            }
#endif
#ifdef SPORTS_ENABLE_AURORA
        } else if (option == "--preview-title" || option == "--render" ||
                   option == "--check-title-handoff" || option == "--check-title-playback") {
            g_render = true;
            g_preview_efb = option == "--preview-title";
            if (option == "--check-title-handoff") {
                g_checkpoint = Checkpoint::TitleHandoff;
            } else if (option == "--check-title-playback") {
                g_checkpoint = Checkpoint::TitlePlayback;
                g_play_audio = true;
            } else if (option == "--render") {
                valid_options = true;
                for (int i = 4; i < argc; ++i) {
                    const std::string_view flag = argv[i];
                    if (flag == "--audio" && !g_play_audio) {
                        g_play_audio = true;
                    } else if (flag == "--keyboard" && !g_keyboard_remote) {
                        g_keyboard_remote = true;
                    } else {
                        valid_options = false;
                        break;
                    }
                }
            }
#endif
        } else {
            valid_options = false;
        }
    }
    if (!valid_options) {
        std::fprintf(stderr, "Usage: %s [--disc-dir PATH [--check-frame|--check-title-scene|--check-audio-dma"
                     "|--check-title-audio WAV|--check-remote-buttons|--check-sports-menu"
                     "|--check-player-select|--check-tennis-scene|--check-tennis-swing"
#ifdef SPORTS_ENABLE_AURORA
                     " [--render [--audio]]|--preview-title|--render [--audio] [--keyboard]"
                     "|--check-title-handoff|--check-title-playback"
#endif
                     "]]\n",
                     argv[0]);
        return 2;
    }
    sportscompiled::hle::ExtractedDisc disc;
    if (mount_disc) {
        std::string error;
        if (!disc.Mount(argv[2], error)) {
            std::fprintf(stderr, "[probe] could not mount disc: %s\n", error.c_str());
            return 2;
        }
    }

    if (!initialize_guest_memory()) {
        return 2;
    }
    g_pi.SetMirrorWriteCallback(MirrorWrite32, nullptr);
    g_pi.SetPendingInterruptCallback(OnPendingInterrupt, nullptr);
    g_vi.SetMirrorWriteCallback(MirrorWrite16, nullptr);
    g_gx.SetMirrorWriteCallback(MirrorWrite16, nullptr);
    g_gx.SetDisplayListReader(ReadGxDisplayList, nullptr);
    g_gx.SetFifoMemoryWriter(WriteGxFifoMemory, nullptr);
    if (AudioDmaEnabled()) {
        g_dsp.SetAudioDmaCallbacks({DmaReadGuestRam, ObserveAudioDma, nullptr});
        g_dsp.SetAxCommandListCallback(RunAxCommandList, nullptr);
    }
    if (IsRemoteCheckpoint() || g_keyboard_remote) {
        g_ios_kernel.EnableRemoteFixture();
    }
    InitializeDataSections();
    sportscompiled::hw::SeedWiiBootState();
    if (mount_disc) {
        // The retail SDK takes its FST and arena upper bound from OSBootInfo
        // before DVDInit. Reserve the table above the MEM1 heap.
        const auto fst = disc.FileSystemTable();
        const uint32_t mem1_end = Memory::kMem1CachedBase + Memory::kMem1Size;
        const uint32_t fst_start = (mem1_end - static_cast<uint32_t>(fst.size())) & ~31u;
        if (!DmaWriteGuestRam(fst_start, fst.data(), fst.size(), nullptr)) {
            std::fputs("[probe] could not install disc filesystem table in MEM1\n", stderr);
            return 2;
        }
        write_ram<uint32_t>(0x80000034u, fst_start); // arenaHi
        write_ram<uint32_t>(0x80000038u, fst_start); // fstStart
        write_ram<uint32_t>(0x8000003Cu, static_cast<uint32_t>(fst.size()));
        g_ios_kernel.SetDiscReader(ReadExtractedDisc, &disc);
        g_disc_mounted = true;
        std::fprintf(stderr, "[probe] mounted RSPE01 Rev 1 filesystem (%zu bytes)\n", fst.size());
    }
    g_interrupt_controllers.Exi().SetMemoryCallbacks({DmaReadGuestRam, DmaWriteGuestRam, nullptr});
    sportscompiled::hle::ExiHle::Bind(&g_exi_hle);
    sportscompiled::hle::IosHle::Bind(&g_ios_hle);
    sportscompiled::hle::OsAlarmHle::Bind(&g_os_alarm_hle);
    g_os_thread_hle.SetCallbacks(&func_800EE9DC, &func_800F472C, &func_800F4998);
    sportscompiled::hle::OsThreadHle::Bind(&g_os_thread_hle);
    sportscompiled::hle::ViHle::Bind(&g_vi_hle);
#ifdef SPORTS_ENABLE_AURORA
    if (g_render) {
        if (!sportscompiled::probe::StartAurora(argv[0], SPORTS_AURORA_CACHE_DIR, g_preview_efb)) {
            return 2;
        }
        if (g_play_audio && !sportscompiled::probe::StartHostAudio()) {
            StopPresentation();
            return 2;
        }
        g_gx.SetPacketCallback(sportscompiled::probe::SubmitAuroraPacket, &g_gx);
        g_vi_hle.SetRetraceCallback(OnAuroraRetrace);
        if (g_keyboard_remote) {
            std::fputs("[probe] desktop remote: mouse=pointer, click/Z=A, X=B, Enter=A+B, arrows=D-pad, Space/R-click=swing\n", stderr);
        }
    }
#endif

    std::fprintf(stderr, "[probe] entering translated Wii Sports startup at 0x%08x\n", kEntry);
    CpuContext& cpu = GetPersistentCpuContext();
    cpu.pc = kEntry;
    InvokeDirectCpu<kEntry>(&cpu);
#ifdef SPORTS_ENABLE_AURORA
    if (g_render) {
        StopPresentation();
    }
#endif
    std::fputs("[probe] translated startup returned\n", stderr);
    return g_checkpoint == Checkpoint::None ? 0 : 1;
}
