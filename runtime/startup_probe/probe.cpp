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
#include "startup_probe/baseball_hit.h"
#include "startup_probe/boxing_hit.h"
#include "startup_probe/golf_shot.h"
#include "startup_probe/host_audio.h"
#include "startup_probe/remote_motion.h"
#include "startup_probe/tennis_target_check.h"
#include "startup_probe/stock_remotes.h"
#include "startup_probe/wiimote_linux.h"
#include "tennis/match_mod.h"
#ifdef SPORTS_ENABLE_AURORA
#include "startup_probe/aurora_bridge.h"
#include "startup_probe/frame_timing.h"
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MKW_GUEST_FLAT_FIXED_PAGE_SIZE
// The probe owns the guest mappings in place of WiiCompiled's memory runtime.
// initialize_guest_memory checks the page size before translated code runs.
bool GuestFlat::g_requiresCheckedAccess = false;
#endif

namespace {

constexpr uint32_t kEntry = 0x80006124u;
constexpr uint32_t kAddrMainLoop = 0x801838F8u;
constexpr uint32_t kAddrMeasureEndFrame = 0x800AC038u; // ProcessMeter virtual thunk
constexpr uint32_t kMainLoopEndFrameReturn = 0x80183A60u;
constexpr uint32_t kAddrSceneEnter = 0x80185304u;
constexpr uint32_t kAddrSceneDraw = 0x80185048u;
constexpr uint32_t kAddrKpadRead = 0x800C9604u;
constexpr uint32_t kAddrWpadCreateKey = 0x800D64D0u;
constexpr uint32_t kAddrTennisAction = 0x8021C9D4u;
constexpr uint32_t kAddrTennisContact = 0x8021C1D4u;
constexpr uint32_t kTitleSceneVtable = 0x803C2680u; // RSPE01 Rev 1
constexpr uint32_t kSportsMenuVtable = 0x803C2DC8u;
constexpr uint32_t kPlayerSelectVtable = 0x803C1FD8u;
constexpr uint32_t kTennisSceneVtable = 0x803C3730u;
constexpr uint32_t kBaseballSceneVtable = 0x803C4FD8u;
constexpr uint32_t kBowlingSceneVtable = 0x803CA2E4u;
constexpr uint32_t kGolfSceneVtable = 0x803C7718u;
constexpr uint32_t kGolfCourseSelectVtable = 0x803C7F88u;
constexpr uint32_t kBoxingSceneVtable = 0x803C8A00u;
constexpr uintptr_t kFlatBase = GuestFlat::kFixedFlatGuestBase;
constexpr int kBoundary = 20;
constexpr size_t kMem2Size = 0x04000000u;
constexpr uint32_t kMmioMirrorBase = 0xCC000000u;
constexpr size_t kMmioMirrorSize = 0x00004000u; // CP, PE, VI, PI pages
constexpr uint32_t kRegWgPipe = 0xCC008000u;
constexpr uint32_t kAddrEnableInterrupts = 0x800F18D4u;
constexpr uint32_t kAddrRestoreInterrupts = 0x800F18E8u;
constexpr uint32_t kAddrSleepThread = 0x800F5260u;
constexpr uint32_t kDisplayWaitReturn = 0x800AD910u; // EGG::AsyncDisplay::syncTick
constexpr uint32_t kAddrDspAddTask = 0x80138C10u;

constexpr uint32_t kInterruptIndexDspAi = 5u;
constexpr uint32_t kInterruptIndexDspAram = 6u;
constexpr uint32_t kInterruptIndexDsp = 7u;
constexpr uint32_t kInterruptIndexAi = 8u;
constexpr uint32_t kInterruptIndexPeToken = 18u;
constexpr uint32_t kInterruptIndexPeFinish = 19u;

struct GuestRam {
    uint32_t base;
    size_t size;
    size_t text_end = 0;
};

constexpr size_t kMem1TextEnd = 0x355080; // last RSPE01 Rev 1 text section end, relative to MEM1
constexpr GuestRam kRam[] = {
    {Memory::kMem1PhysicalBase, Memory::kMem1Size, kMem1TextEnd},
    {Memory::kMem1CachedBase, Memory::kMem1Size, kMem1TextEnd},
    {Memory::kMem1UncachedBase, Memory::kMem1Size, kMem1TextEnd},
    {Memory::kMem2PhysicalBase, kMem2Size},
    {Memory::kMem2CachedBase, kMem2Size},
    {Memory::kMem2UncachedBase, kMem2Size},
};

// The flat mapping accelerates translated loads. Stack saves, indirect
// stores and CPU helpers also consult these 1 MiB page tables. Populate
// the physical, cached and uncached views only after mmap has succeeded.
void InstallRamPages() {
    using namespace MemoryInline;
    // Both RSPE01 Rev 1 text sections lie in the first 4 MiB of MEM1.
    // Leave these pages on the path that checks exact write guards.
    for (const auto& [base, size, text_end] : kRam) {
        for (size_t offset = 0; offset < size; offset += kPageSize) {
            const auto address = base + offset;
            const auto page = address >> kPageShift;
            const auto left = size - offset;
            const auto length = static_cast<uint32_t>(std::min<size_t>(kPageSize, left));
            g_pageTable[page] = {reinterpret_cast<uint8_t*>(kFlatBase + address), length};
            // A biased load can reach seven bytes into the next page.
            // At the end of each view, use the checked page entry instead.
            if (left < kPageSize + kMaxFastScalarSize - 1) continue;
            g_fullPageBias[page] = g_fullReadablePageBias[page] = kFlatBase + 1;
            if (offset >= text_end)
                g_fullWritablePageBias[page] = kFlatBase + 1;
        }
    }
}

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
    RemoteButtons, SportsMenu, PlayerSelect, TennisScene, TennisSwing, TennisMatch, TennisServe,
    TennisRally, TennisPoint, TennisGame, BaseballScene, BaseballHit, BowlingScene, BowlingRoll,
    GolfScene, GolfShot, BoxingScene, BoxingHit
};
Checkpoint g_checkpoint = Checkpoint::None;
bool g_verify_tennis_targets = false;
#ifdef SPORTS_TENNIS_MOD
namespace match_mod = sportscompiled::tennis::mod;
match_mod::Mode g_mod_mode = match_mod::Mode::Off;
match_mod::Options g_mod_options;
#endif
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
uint32_t g_entered_other_sport = 0;
uint32_t g_entered_golf_course = 0;
unsigned g_tennis_swing_frames = 0;
bool g_tennis_serve_motion_sent = false;
uint32_t g_tennis_serve_player = 0;
bool g_tennis_serve_contact = false;
bool g_tennis_point_scored = false;
bool g_tennis_game_finished = false;
enum class TennisMotion { WaitingForRest, WaitingForImpulse, WaitingForRecovery, Observed };
TennisMotion g_tennis_motion = TennisMotion::WaitingForRest;
constexpr unsigned kFirstSwingFrame = 160;
constexpr unsigned kTennisSwingFrameLimit = 360;

bool IsTennisServeCheckpoint() {
    return g_checkpoint == Checkpoint::TennisServe ||
           g_checkpoint == Checkpoint::TennisRally ||
           g_checkpoint == Checkpoint::TennisPoint ||
           g_checkpoint == Checkpoint::TennisGame;
}

bool IsTennisMatchCheckpoint() {
    return g_checkpoint == Checkpoint::TennisMatch || IsTennisServeCheckpoint();
}

bool IsTennisCheckpoint() {
    return g_checkpoint == Checkpoint::TennisScene ||
           g_checkpoint == Checkpoint::TennisSwing ||
           IsTennisMatchCheckpoint();
}

bool IsBaseballCheckpoint() {
    return g_checkpoint == Checkpoint::BaseballScene || g_checkpoint == Checkpoint::BaseballHit;
}

bool IsBowlingCheckpoint() {
    return g_checkpoint == Checkpoint::BowlingScene || g_checkpoint == Checkpoint::BowlingRoll;
}

bool IsGolfCheckpoint() {
    return g_checkpoint == Checkpoint::GolfScene || g_checkpoint == Checkpoint::GolfShot;
}

bool IsBoxingCheckpoint() {
    return g_checkpoint == Checkpoint::BoxingScene || g_checkpoint == Checkpoint::BoxingHit;
}

bool IsOtherSportSceneCheck() {
    return g_checkpoint == Checkpoint::BaseballScene || g_checkpoint == Checkpoint::BowlingScene ||
           g_checkpoint == Checkpoint::GolfScene || g_checkpoint == Checkpoint::BoxingScene;
}

bool IsTimedCheckpoint() {
    return g_checkpoint == Checkpoint::TennisGame || g_checkpoint == Checkpoint::BowlingRoll ||
           g_checkpoint == Checkpoint::BaseballHit || g_checkpoint == Checkpoint::GolfShot ||
           g_checkpoint == Checkpoint::BoxingHit;
}

bool IsSportSceneCheckpoint() {
    return IsTennisCheckpoint() ||
           IsBaseballCheckpoint() ||
           IsBowlingCheckpoint() ||
           IsGolfCheckpoint() || IsBoxingCheckpoint();
}

bool IsMenuCheckpoint() {
    return g_checkpoint == Checkpoint::SportsMenu ||
           g_checkpoint == Checkpoint::PlayerSelect || IsSportSceneCheckpoint();
}

bool IsRemoteCheckpoint() {
    return g_checkpoint == Checkpoint::RemoteButtons || IsMenuCheckpoint();
}
bool g_play_audio = false;
constexpr auto kNtscFramePeriod = std::chrono::nanoseconds{16'683'333};
constexpr auto kMaxAudioCatchup = std::chrono::nanoseconds{96'000'000};
auto g_audio_time_available = kMaxAudioCatchup;
bool AudioDmaEnabled() {
    return g_play_audio || g_checkpoint == Checkpoint::AudioDma || g_checkpoint == Checkpoint::TitleAudio;
}
bool RealtimeAudioEnabled() {
    return g_play_audio && g_drew_title;
}
bool DispatchPendingInterrupts(CpuContext& cpu);

#ifdef SPORTS_ENABLE_AURORA
constexpr uint32_t kAddrSetTexCopyDst = 0x800DEEB8u;
constexpr uint32_t kAddrRendering = 0x801AF7F8u;
bool g_render = false;
bool g_fullscreen = false;
bool g_frame_stats = false;
bool g_uncapped = false;
bool g_half_rate = false;
bool g_skip_rendering = false;
bool g_skip_setup = false;
double g_draw_ms = 0;
sportscompiled::probe::FrameTiming g_timing;
#ifdef SPORTS_TENNIS_MOD
sportscompiled::probe::FrameTiming g_minute;
#endif
auto g_timing_scene = sportscompiled::probe::DrawnScene::None;
void StopPresentation();
bool g_preview_efb = false;
bool g_keyboard_tennis_play = false;
sportscompiled::probe::StockRemotes g_stock_remotes;
#endif
bool g_keyboard_remote = false;
bool g_nunchuk = false;
sportscompiled::probe::BoxingHit g_boxing_hit;
std::vector<std::string> g_wiimote_specs;
std::string g_nand_dir;

bool InteractiveRemoteEnabled() noexcept {
    return g_keyboard_remote || !g_wiimote_specs.empty();
}

size_t InteractiveRemoteCount() noexcept {
    return std::max<size_t>(1, g_wiimote_specs.size());
}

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

std::chrono::steady_clock::time_point g_last_audio_update{};

bool PumpAudioDma(CpuContext& cpu) {
    if (!AudioDmaEnabled()) {
        return false;
    }
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (g_last_audio_update == steady_clock::time_point{}) g_last_audio_update = now;
    static bool advancing = false;
    if (advancing) {
        return false;
    }
    constexpr auto slice = nanoseconds{1'000'000};
    const bool realtime = RealtimeAudioEnabled();
    // Keep the startup and headless clocks unchanged. Live title audio must
    // keep up across frame presents; service interrupts between slices.
    auto elapsed = std::min(duration_cast<nanoseconds>(now - g_last_audio_update),
                            realtime ? g_audio_time_available : slice);
    g_last_audio_update = now;
    if (realtime) g_audio_time_available -= elapsed;
    advancing = true;
    bool dispatched = false;
    while (elapsed > nanoseconds::zero()) {
        const auto step = std::min(elapsed, slice);
        g_dsp.AdvanceAudioDma(static_cast<uint32_t>(step.count()));
        elapsed -= step;
        if (realtime && DispatchPendingInterrupts(cpu)) {
            dispatched = true;
        }
    }
    advancing = false;
    return dispatched;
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
    // This runtime maps whole RAM banks and a single 16 KiB read-only
    // MMIO mirror. It never changes permissions on individual Wii pages.
    // A larger host page would expose registers outside that mirror.
    const auto page_size = ::sysconf(_SC_PAGESIZE);
    if (page_size != 4096 && page_size != 16384) {
        std::fprintf(stderr, "[probe] guest memory requires 4 KiB or 16 KiB host pages (got %ld)\n", page_size);
        return false;
    }
    static_assert(kFlatBase % 16384 == 0 && kMmioMirrorBase % 16384 == 0 && kMmioMirrorSize == 16384);
    static_assert([] {
        for (const auto& region : kRam)
            if (region.base % MemoryInline::kPageSize || region.size % MemoryInline::kPageSize) return false;
        return true;
    }());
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
    InstallRamPages();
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
    T value;
    std::memcpy(&value, memory, sizeof(value));
    return MemoryInline::MaybeByteSwap(value);
}

template <typename T>
void write_ram(uint32_t address, T value) {
    auto* out = Memory::GetPointer(address, sizeof(T));
    const auto swapped = MemoryInline::MaybeByteSwap(value);
    std::memcpy(out, &swapped, sizeof(swapped));
}

// Exercise the mapped views before loading guest data for the fixture run.
bool CheckRamPages() {
    using namespace MemoryInline;
    for (const auto& view : kRam) {
        const uint32_t end = view.base + static_cast<uint32_t>(view.size);
        auto* bytes = Memory::GetPointer(view.base, view.size);
        if (GetPointerFast(end - 8, 8) != bytes + view.size - 8 ||
            GetPointerFast(end - 7, 8) || GetPointerFast(end, 1)) return false;
        const uint32_t offset = kPageSize * 6 + 7;
        const uint32_t alias = view.base & 0x3FFFFFFF;
        constexpr uint64_t word = 0x0123456789ABCDEF;
        if (!TryWriteGuestScalar(view.base + offset, word) ||
            read_ram<uint64_t>(alias + offset) != word || bytes[offset] != 1) return false;
        write_ram<uint64_t>(alias + offset, 0);
        const uint32_t cross = view.base + kPageSize - 3;
        write_ram<uint64_t>(cross, word);
        uint64_t value = 0;
        if (!TryReadGuestScalar(cross, value) || value != word ||
            TryWriteGuestScalar(cross, word) || TryReadGuestScalar(end - 7, value)) return false;
        write_ram<uint64_t>(cross, 0);
        uint8_t* ptr;
        if (TryGetWritablePointerFast(end - 7, 8, ptr)) return false;
        if (view.text_end && g_fullWritablePageBias[view.base >> kPageShift]) return false;
    }
    if (GetPointerFast(kMmioMirrorBase, 1) || GetPointerFast(kRegWgPipe, 4)) return false;
    std::fprintf(stderr, "[probe] Verified six guest RAM views and their boundaries on %ld-byte pages\n",
                 ::sysconf(_SC_PAGESIZE));
    return true;
}

} // namespace

// WiiCompiled's generic translation path uses the identity address map.
// This selects that ABI slot; it does not identify this DOL as a PAL release.
extern "C" const uint8_t kMkwGuestRegion = static_cast<uint8_t>(GuestRegion::Id::Pal);
extern "C" void InitializeDataSections();

#ifndef SPORTS_GUEST_FUNCTIONS_INC
#define SPORTS_GUEST_FUNCTIONS_INC "guest_functions.inc"
#endif

#define PROBE_FUNCTION(address, symbol, ...) extern "C" void symbol(CpuContext*);
#include SPORTS_GUEST_FUNCTIONS_INC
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
        // Audio and video share the Wii clock. Accumulate a small jitter
        // allowance, but don't generate seconds of audio interrupts while
        // a slow host is still rendering one guest frame.
        g_audio_time_available = std::min(kMaxAudioCatchup, g_audio_time_available + kNtscFramePeriod);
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

void WrapWpadCreateKey(CpuContext* ctx) {
    const unsigned channel = ctx->gpr[3];
    func_800D64D0(ctx);
    // RSPE01 Rev 1 WPAD creates two eight-byte translation tables for
    // this channel. Mirror them into its virtual extension before WPAD
    // uploads the key. The physical device supplies plain report bytes.
    if (channel >= g_ios_kernel.RemoteFixtureCount()) return;
    const auto wpad = read_ram<uint32_t>(0x8040F630u + channel * 4);
    sportscompiled::hle::Nunchuk::Tables tables{};
    constexpr size_t kTables = 2340;
    if (!wpad || !Memory::Contains(wpad, kTables + tables.size())) return;
    for (unsigned i = 0; i < tables.size(); ++i) tables[i] = read_ram<uint8_t>(wpad + kTables + i);
    g_ios_kernel.SetNunchukTables(channel, tables);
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
    if (g_checkpoint == Checkpoint::BoxingHit && read_ram<uint8_t>(samples + 0x5C) == 1 &&
        Memory::Contains(samples, 0x78)) {
        g_boxing_hit.Motion(std::bit_cast<float>(read_ram<uint32_t>(samples + 0x18)),
                            std::bit_cast<float>(read_ram<uint32_t>(samples + 0x74)));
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
    const bool menu = (InteractiveRemoteEnabled() ||
                       (IsMenuCheckpoint() && g_remote_sample == RemoteSample::Done)) &&
                       HasSceneVtable(scene, kSportsMenuVtable);
    const bool player_select = (InteractiveRemoteEnabled() ||
        ((g_checkpoint == Checkpoint::PlayerSelect || IsSportSceneCheckpoint()) &&
         g_entered_sports_menu != 0)) &&
        HasSceneVtable(scene, kPlayerSelectVtable);
    const bool tennis = (InteractiveRemoteEnabled() ||
        (IsTennisCheckpoint() && g_entered_player_select != 0)) &&
        HasSceneVtable(scene, kTennisSceneVtable);
    const bool baseball = (InteractiveRemoteEnabled() ||
        (IsBaseballCheckpoint() && g_entered_player_select != 0)) &&
        HasSceneVtable(scene, kBaseballSceneVtable);
    const bool bowling = (InteractiveRemoteEnabled() ||
        (IsBowlingCheckpoint() && g_entered_player_select != 0)) &&
        HasSceneVtable(scene, kBowlingSceneVtable);
    const bool golf_course = (InteractiveRemoteEnabled() ||
        (IsGolfCheckpoint() && g_entered_player_select != 0)) &&
        HasSceneVtable(scene, kGolfCourseSelectVtable);
    const bool golf = (InteractiveRemoteEnabled() ||
        (IsGolfCheckpoint() && g_entered_player_select != 0)) &&
        HasSceneVtable(scene, kGolfSceneVtable);
    const bool boxing = (InteractiveRemoteEnabled() ||
        (IsBoxingCheckpoint() && g_entered_player_select != 0)) &&
        HasSceneVtable(scene, kBoxingSceneVtable);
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
    if (golf_course) {
        g_entered_golf_course = scene;
        g_ios_kernel.SetRemoteButtons(0);
        g_ios_kernel.SetRemotePointer(0, 0, false);
        std::fputs("[probe] golf course select scene enter returned\n", stderr);
    }
    if (tennis || baseball || bowling || golf || boxing) {
        if (tennis) {
            g_entered_tennis = scene;
        } else {
            g_entered_other_sport = scene;
        }
        g_ios_kernel.SetRemoteButtons(0);
        g_ios_kernel.SetRemotePointer(0, 0, false);
        const char* name = tennis ? "tennis" :
                           baseball ? "baseball" :
                           bowling ? "bowling" : golf ? "golf" : "boxing";
        std::fprintf(stderr, "[probe] %s scene enter returned\n", name);
    } else if (g_entered_player_select != 0 && !title && !menu && !player_select &&
               !golf_course && Memory::Contains(scene, 4)) {
        std::fprintf(stderr, "[probe] scene 0x%08x (vtable 0x%08x) enter returned\n", scene,
                     read_ram<uint32_t>(scene));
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

using TennisState = sportscompiled::tennis::MatchState;

TennisState ReadTennisState(uint32_t scene) {
    // RSPE01 Rev 1: Tennis context -> phase/match manager -> phase, point, and game counts.
    constexpr uint32_t kTennisContextOffset = 0x9C;
    constexpr uint32_t kPhaseManagerOffset = 0x24;
    constexpr uint32_t kTeam0PointsOffset = 0x308;
    constexpr uint32_t kTeam1PointsOffset = 0x30C;
    // The team records are 0x14 bytes apart. The word at +0x328 is
    // shared between teams (1 after a game, 3 after the match).
    constexpr uint32_t kTeam0GamesOffset = 0x2D8;
    constexpr uint32_t kTeam1GamesOffset = 0x2EC;
    constexpr uint32_t kCurrentPhaseOffset = 0x7C;
    constexpr uint32_t kCourtPlayPhase = 8;
    constexpr uint32_t kRallyPhase = 9;
    TennisState out;
    if (!Memory::Contains(scene, kTennisContextOffset + 4)) return out;
    const uint32_t context = read_ram<uint32_t>(scene + kTennisContextOffset);
    if (context == 0 || !Memory::Contains(context, kPhaseManagerOffset + 4)) return out;
    const uint32_t manager = read_ram<uint32_t>(context + kPhaseManagerOffset);
    if (manager == 0 || !Memory::Contains(manager, kTeam1PointsOffset + 4)) return out;
    out.phase = read_ram<uint32_t>(manager + kCurrentPhaseOffset);
    out.team0_points = read_ram<uint32_t>(manager + kTeam0PointsOffset);
    out.team1_points = read_ram<uint32_t>(manager + kTeam1PointsOffset);
    out.team0_games = read_ram<uint32_t>(manager + kTeam0GamesOffset);
    out.team1_games = read_ram<uint32_t>(manager + kTeam1GamesOffset);
    out.in_play = out.phase == kCourtPlayPhase || out.phase == kRallyPhase;
    return out;
}

bool DriveTennisServeInputs(unsigned wait_frames) {
    // A tosses the ball. A separate motion sweep after the toss lockout
    // drives the retail serve action; no button is held during the sweep.
    using namespace sportscompiled::probe;
    constexpr unsigned kTossFrame = 60;
    constexpr unsigned kStrikeFrame = kTossFrame + 27;
    if (wait_frames == kTossFrame) g_ios_kernel.SetRemoteButtons(kRemoteA);
    if (wait_frames == kTossFrame + 12) g_ios_kernel.SetRemoteButtons(0);
    const auto accel = wait_frames < kStrikeFrame ? kRestAccel : SwingAccel(wait_frames - kStrikeFrame);
    g_ios_kernel.SetRemoteAccel(accel[0], accel[1], accel[2]);
    return wait_frames == kStrikeFrame;
}

// RSPE01 Rev 1. The collision dispatcher checks the ball's previous hitter
// at +0x1DC and excludes that hitter's team before testing racket overlap.
constexpr uint32_t kBallLastHitter = 0x1DC;
constexpr uint32_t kBallDepth = 0x10;
enum class RallyStage { Serve, OpponentReturn, HumanReturn, CrossNet, Complete };
struct CourtPosition {
    float x, z;
};
struct TennisRally {
    RallyStage stage = RallyStage::Serve;
    uint32_t ball = 0;
    uint32_t opponent = 0;
    uint32_t returner = 0;
    std::array<uint32_t, 4> swinging_players{};
    float home_direction = 1.0f;
    unsigned serve_frames = 0;
    unsigned swing_frame = sportscompiled::probe::kSwingFrames;
    unsigned swings = 0;
    bool backhand = false;
    std::optional<CourtPosition> previous_position;
    bool saw_rally_phase = false;
};
TennisRally g_rally;

float BallDepth(uint32_t ball) {
    return std::bit_cast<float>(read_ram<uint32_t>(ball + kBallDepth));
}

std::optional<CourtPosition> ReturnPlayerPosition(bool front) {
    // RSPE01 Rev 1. The four-player roster lives at Tennis context +0x18.
    // The server starts in back and its doubles partner is two slots away.
    const auto context = read_ram<uint32_t>(g_entered_tennis + 0x9C);
    if (!context || !Memory::Contains(context, 0x1C)) return {};
    const auto roster = read_ram<uint32_t>(context + 0x18);
    const auto server_slot = read_ram<uint32_t>(g_tennis_serve_player + 0x40);
    if (server_slot >= 4 || !roster || !Memory::Contains(roster, 20)) return {};
    const auto slot = front ? (server_slot ^ 2u) : server_slot;
    const auto player = read_ram<uint32_t>(roster + 4 + slot * 4);
    if (!player || !Memory::Contains(player, 16)) return {};
    const auto movement = read_ram<uint32_t>(player + 12);
    if (!movement || !Memory::Contains(movement, 20)) return {};
    return CourtPosition{std::bit_cast<float>(read_ram<uint32_t>(movement + 8)),
                         std::bit_cast<float>(read_ram<uint32_t>(movement + 16))};
}

// Express world X/Z in the same court-relative coordinates as the players.
sportscompiled::probe::RemoteAccel RallySwing(float depth) {
    using namespace sportscompiled::probe;
    const float x = std::bit_cast<float>(read_ram<uint32_t>(g_rally.ball + 8)) * g_rally.home_direction;
    const auto previous = g_rally.previous_position;
    g_rally.previous_position = CourtPosition{x, depth};
    if (g_rally.swings < 2 && g_rally.swing_frame >= kSwingFrames && previous) {
        const auto player = ReturnPlayerPosition(g_rally.swings == 0);
        if (!player) return kRestAccel;
        // Allow for report delivery, motion classification and the racket animation.
        constexpr float lead_frames = 10.0f;
        const float dz = depth - previous->z;
        if (dz > 0 && depth + dz * lead_frames >= player->z - 4.0f) {
            ++g_rally.swings;
            g_rally.swing_frame = 0;
            g_rally.swinging_players.fill(0);
            g_rally.backhand = x + (x - previous->x) * lead_frames < player->x;
        }
    }
    if (g_rally.swing_frame >= kSwingFrames) return kRestAccel;
    auto accel = SwingAccel(g_rally.swing_frame++);
    if (g_rally.backhand) accel[0] = static_cast<uint8_t>(2 * kRestAccel[0] - accel[0]);
    return accel;
}

void DriveTennisRally(const TennisState& state) {
    using namespace sportscompiled::probe;
    static unsigned match_frames = 0;
    if (g_rally.stage == RallyStage::Complete) return;
    if (++match_frames > 3000 || state.phase == 12) {
        std::fputs("[probe] Tennis rally ended without a motion-driven return across the net\n", stderr);
        std::_Exit(1);
    }
    // A missed volley or an opponent's out ball can end the point. A later
    // serve must establish its own three contacts, even if the game reuses the ball.
    if (g_rally.saw_rally_phase && state.phase != 9) {
        std::fputs("[probe] Tennis rally ended before the return crossed the net; starting a new point\n", stderr);
        g_rally = {};
        g_tennis_serve_player = 0;
        g_tennis_serve_contact = false;
        g_tennis_serve_motion_sent = false;
        g_ios_kernel.SetRemoteButtons(0);
    }
    if (state.phase == 8 && g_rally.stage == RallyStage::Serve) {
        if (DriveTennisServeInputs(++g_rally.serve_frames)) g_tennis_serve_motion_sent = true;
        return;
    }
    RemoteAccel accel = kRestAccel;
    if (state.phase == 9) {
        g_rally.saw_rally_phase = true;
        if (g_rally.ball != 0) {
            const float depth = BallDepth(g_rally.ball) * g_rally.home_direction;
            if (g_rally.stage == RallyStage::HumanReturn) {
                accel = RallySwing(depth);
            } else if (g_rally.stage == RallyStage::CrossNet && depth < 0.0f &&
                       read_ram<uint32_t>(g_rally.ball + kBallLastHitter) == g_rally.returner) {
                g_rally.stage = RallyStage::Complete;
                std::fputs("[probe] Tennis human return crossed the net on the same ball\n", stderr);
                if (g_verify_tennis_targets && !sportscompiled::probe::CheckTennisTargetCoverage()) {
                    std::_Exit(1);
                }
            }
        }
    }
    g_ios_kernel.SetRemoteAccel(accel[0], accel[1], accel[2]);
}

#ifdef SPORTS_TENNIS_MOD
bool g_mod_pause = false;
void CheckModExit(match_mod::Result result) {
    if (result == match_mod::Result::Pause) g_mod_pause = true;
    if (result != match_mod::Result::Failed && result != match_mod::Result::Quit) return;
#ifdef SPORTS_ENABLE_AURORA
    if (g_render) StopPresentation();
#endif
    std::_Exit(result == match_mod::Result::Quit ? 0 : 1);
}
#endif

void DriveTennisMatch(const TennisState& state) {
    static unsigned frames = 0;
    static unsigned play_frames = 0;
    static unsigned post_contact_frames = 0;
    static unsigned reserve_wait_frames = 0;
    static bool saw_rally = false;
    bool select_single_game = true;
#ifdef SPORTS_TENNIS_MOD
    static unsigned replay_frames = 0;
    if (replay_frames && state.phase == 0) {
        g_ios_kernel.SetRemoteButtons(0);
        frames = play_frames = replay_frames = 0;
    }
    // The mod feeds the lobby choice directly to the match-length menu.
    select_single_game = g_mod_mode == match_mod::Mode::Off;
#endif
    ++frames;
    // A long frame during the opening animation can swallow an IR click.
    // Retry only while the match-length menu is still open (phase zero).
    // Finish releasing the previous click even if the menu just closed.
    if (select_single_game && !play_frames && frames >= 180) {
        switch ((frames - 180) % 120) {
        case 0:
            if (state.phase == 0) {
                if (frames > 180) std::fputs("[probe] Tennis retrying match selection\n", stderr);
                g_ios_kernel.SetRemotePointer(615, 326, true);
            }
            break;
        case 25:
            if (state.phase == 0) g_ios_kernel.SetRemoteButtons(kRemoteA);
            break;
        case 39: g_ios_kernel.SetRemoteButtons(0); break;
        case 55: g_ios_kernel.SetRemotePointer(0, 0, false); break;
        default: break;
        }
    }
    if (state.in_play) ++play_frames;
    if (frames >= 1400 && play_frames == 0) {
        std::fprintf(stderr, "[probe] Tennis did not reach on-court play after match selection (phase %u)\n",
                     state.phase);
        std::_Exit(1);
    }
    if (!IsTennisServeCheckpoint()) return;
#ifdef SPORTS_TENNIS_MOD
    if (g_mod_mode != match_mod::Mode::Off) {
        const auto result = match_mod::Frame(state);
        CheckModExit(result);
        if (result == match_mod::Result::Finished) g_tennis_game_finished = true;
        if (result == match_mod::Result::Rematch || replay_frames) {
            // The mod supplies Play Again to the original results handler.
            // Wait for a new scene before driving the match-length screen.
            if (++replay_frames > 900) {
                std::fprintf(stderr, "[probe] Tennis did not return to match setup (phase %u).\n", state.phase);
                std::_Exit(1);
            }
        }
        return;
    }
#endif
    if (g_checkpoint == Checkpoint::TennisRally) {
        DriveTennisRally(state);
        return;
    }

    using namespace sportscompiled::probe;
    if (g_tennis_serve_contact) {
        if (g_checkpoint == Checkpoint::TennisGame && !g_tennis_game_finished) {
            if (state.phase >= 12 && (state.team0_games + state.team1_games) >= 1) {
                g_tennis_game_finished = true;
                g_ios_kernel.SetRemoteAccel(kRestAccel[0], kRestAccel[1], kRestAccel[2]);
                g_ios_kernel.SetRemoteButtons(0);
                std::fprintf(stderr, "[probe] Tennis completed Single Game (games %u-%u, score %u-%u, phase %u)\n",
                             state.team0_games, state.team1_games, state.team0_points, state.team1_points,
                             state.phase);
                return;
            }
            // Deuce can add several complete points. Allow time for each
            // point and the results sequence, while still detecting stalls.
            static unsigned last_score = 0;
            const auto score = state.team0_points + state.team1_points + state.team0_games + state.team1_games;
            if (score > last_score) {
                last_score = score;
                post_contact_frames = 0;
            }
            if (++post_contact_frames >= 3600 || frames >= 36000) {
                std::fprintf(stderr,
                             "[probe] Tennis did not complete Single Game results within frame limit (games %u-%u, score %u-%u, phase %u)\n",
                             state.team0_games, state.team1_games, state.team0_points,
                             state.team1_points, state.phase);
                std::_Exit(1);
            }
        }
    }
    if (!state.in_play) return;

    if (!g_tennis_serve_contact) {
        if (DriveTennisServeInputs(play_frames)) g_tennis_serve_motion_sent = true;
        if (play_frames >= 180) {
            std::fputs("[probe] Tennis did not register a motion-driven serve\n", stderr);
            std::_Exit(1);
        }
        return;
    }
    if (g_checkpoint == Checkpoint::TennisGame && !g_tennis_game_finished) {
        if (state.phase == 8) {
            DriveTennisServeInputs(++reserve_wait_frames);
        } else {
            reserve_wait_frames = 0;
            g_ios_kernel.SetRemoteAccel(kRestAccel[0], kRestAccel[1], kRestAccel[2]);
        }
        return;
    }
    g_ios_kernel.SetRemoteAccel(kRestAccel[0], kRestAccel[1], kRestAccel[2]);
    if (g_checkpoint != Checkpoint::TennisPoint || g_tennis_point_scored) return;
    saw_rally = saw_rally || state.phase == 9;
    if (saw_rally && state.phase == 8 && (state.team0_points + state.team1_points) >= 1) {
        g_tennis_point_scored = true;
        std::fprintf(stderr, "[probe] Tennis completed a point (score %u-%u)\n",
                     state.team0_points, state.team1_points);
        return;
    }
    if (++post_contact_frames >= 600) {
        std::fputs("[probe] Tennis did not complete a point after serve contact\n", stderr);
        std::_Exit(1);
    }
}

void WrapTennisAction(CpuContext* ctx) {
    // LR for a serve action requested by the retail motion classifier path.
    constexpr uint32_t kMotionServeReturn = 0x8021A168u;
    const auto player = ctx->gpr[3];
    if (g_tennis_serve_motion_sent && ctx->lr == kMotionServeReturn && ctx->gpr[4] == 2 &&
        player != 0 && Memory::Contains(player, 0x34) && read_ram<uint32_t>(player + 0x30) == 1) {
        g_tennis_serve_player = player;
    }
    // The stock one-player motion classifier can request the same stroke
    // for both teammates. Remember every candidate until collision picks one.
    if (g_checkpoint == Checkpoint::TennisRally && g_rally.stage == RallyStage::HumanReturn &&
        g_rally.swing_frame > 0 && g_rally.swing_frame < sportscompiled::probe::kSwingFrames &&
        ((ctx->lr == 0x8021A380u && ctx->gpr[4] == 0) ||
         (ctx->lr == 0x8021A390u && ctx->gpr[4] == 1)) &&
        player != 0 && Memory::Contains(player, 0x44) && read_ram<uint32_t>(player + 0x30) == 1) {
        const auto slot = read_ram<uint32_t>(player + 0x40);
        if (slot < g_rally.swinging_players.size()) g_rally.swinging_players[slot] = player;
    }
    func_8021C9D4(ctx);
}

void WrapTennisContact(CpuContext* ctx) {
    // Retail collision dispatch calls this only after a racket/ball overlap.
    constexpr uint32_t kCollisionContactReturn = 0x802228B4u;
    const auto player = ctx->gpr[3];
    const auto ball = ctx->gpr[4];
    const bool serve = !g_tennis_serve_contact && g_tennis_serve_player != 0 &&
                       player == g_tennis_serve_player && ctx->lr == kCollisionContactReturn &&
                       Memory::Contains(player, 0xCC) && read_ram<uint32_t>(player + 0xBC) == 1 &&
                       ball != 0 && ball == read_ram<uint32_t>(player + 0xC8);
    const bool track = g_checkpoint == Checkpoint::TennisRally && ctx->lr == kCollisionContactReturn &&
                       player != 0 && Memory::Contains(player, 0xCC) &&
                       ball != 0 && Memory::Contains(ball, kBallLastHitter + 4);
    if (g_verify_tennis_targets && track) {
        sportscompiled::probe::VerifyTennisContactTarget(player, ball);
    }
    const auto previous = track ? read_ram<uint32_t>(ball + kBallLastHitter) : 0u;
    func_8021C1D4(ctx);
    if (serve) {
        g_tennis_serve_contact = true;
        std::fputs("[probe] Tennis registered racket contact on a motion-driven human serve\n", stderr);
    }
    if (!track || read_ram<uint32_t>(ball + kBallLastHitter) != player) return;
    const auto slot = read_ram<uint32_t>(player + 0x40);
    if (serve) {
        g_rally.ball = ball;
        g_rally.home_direction = BallDepth(ball) < 0.0f ? -1.0f : 1.0f;
        g_rally.stage = RallyStage::OpponentReturn;
        std::fprintf(stderr, "[probe] Tennis rally serve: slot %u, ball 0x%08x\n", slot, ball);
    } else if (ball == g_rally.ball && ReadTennisState(g_entered_tennis).phase == 9) {
        if (g_rally.stage == RallyStage::OpponentReturn && previous == g_tennis_serve_player &&
            read_ram<uint32_t>(player + 0x30) == 0) {
            g_rally.opponent = player;
            g_rally.stage = RallyStage::HumanReturn;
            std::fprintf(stderr, "[probe] Tennis opponent returned serve: slot %u, ball 0x%08x\n", slot, ball);
        } else if (g_rally.stage == RallyStage::HumanReturn && previous == g_rally.opponent &&
                   g_rally.swing_frame < sportscompiled::probe::kSwingFrames &&
                   slot < g_rally.swinging_players.size() && g_rally.swinging_players[slot] == player &&
                   BallDepth(ball) * g_rally.home_direction > 0.0f) {
            g_rally.returner = player;
            g_rally.stage = RallyStage::CrossNet;
            std::fprintf(stderr, "[probe] Tennis motion-driven human return: slot %u, ball 0x%08x\n", slot, ball);
        }
    }
}

std::optional<sportscompiled::probe::BaseballPosition> ReadBaseballPosition(uint32_t scene) {
    // RSPE01 Rev 1 constructs the baseball field and ball after the
    // player card. Check both vtables before using the position vector.
    const auto field = [](uint32_t object, uint32_t offset) {
        return object && Memory::Contains(object, offset + 4) ? read_ram<uint32_t>(object + offset) : 0u;
    };
    const auto view = field(scene, 0xA0);
    const auto match = field(view, 0x2C);
    const auto play = field(match, 0x88);
    if (field(play, 0x28) != 0x803C519Cu) return std::nullopt;
    const auto ball = field(play, 0x118);
    if (field(ball, 0x28) != 0x803C5CE8u || !Memory::Contains(ball, 0x16C)) return std::nullopt;
    return sportscompiled::probe::BaseballPosition{std::bit_cast<float>(field(ball, 0x160)),
                                                 std::bit_cast<float>(field(ball, 0x164)),
                                                 std::bit_cast<float>(field(ball, 0x168))};
}

bool DriveBaseballHit(uint32_t scene) {
    using namespace sportscompiled::probe;
    static BaseballHit batting;
    static unsigned frames = 0, swings = 0, hit_frame = 0;
    if (++frames > 4800 && !hit_frame) {
        std::fprintf(stderr, "[probe] Baseball timed out after %u swings\n", swings);
        std::_Exit(1);
    }
    if (frames > 1200 && !hit_frame) {
        const auto ball = ReadBaseballPosition(scene);
        switch (batting.Observe(ball)) {
        case BaseballHit::Event::Swing:
            ++swings;
            std::fprintf(stderr, "[probe] Baseball swing %u at an incoming pitch\n", swings);
            break;
        case BaseballHit::Event::Contact:
            std::fputs("[probe] Baseball pitch reversed near home plate\n", stderr);
            break;
        case BaseballHit::Event::Hit:
            hit_frame = frames;
            std::fprintf(stderr, "[probe] Baseball hit into the field (swings %u, ball %.1f, %.1f, %.1f)\n",
                         swings, ball->x, ball->y, ball->z);
            break;
        case BaseballHit::Event::None: break;
        }
    }
    const auto buttons = frames % 60 < 12 ? (frames % 120 < 12 ? kRemoteAAndB : kRemoteA) : 0u;
    g_ios_kernel.SetRemoteButtons(buttons);
    const auto accel = frames < 320 ? kRestAccel : batting.Acceleration();
    g_ios_kernel.SetRemoteAccel(accel[0], accel[1], accel[2]);
    return hit_frame && frames - hit_frame >= 32;
}

bool DriveGolfShot(uint32_t sda) {
    using namespace sportscompiled::probe;
    static GolfShot drive;
    static unsigned frames = 0, next_stroke = 0;
    if (++frames > 2000 && !next_stroke) {
        std::fputs("[probe] Golf timed out waiting for a new lie on stroke two\n", stderr);
        std::_Exit(1);
    }
    g_ios_kernel.SetRemoteButtons(GolfButtons(frames));
    const auto accel = GolfAcceleration(frames);
    g_ios_kernel.SetRemoteAccel(accel[0], accel[1], accel[2]);

    // RSPE01 Rev 1. Follow the golf manager's active golfer, checking
    // both vtables and the player identity before reading the lie.
    if (!next_stroke && sda >= 23216 && Memory::Contains(sda - 23216, 4)) {
        const auto manager = read_ram<uint32_t>(sda - 23216);
        if (manager && Memory::Contains(manager, 0x338) && read_ram<uint32_t>(manager) == 0x803C7DD0u) {
            const auto player = read_ram<uint32_t>(manager + 0x334);
            if (player == manager + 4 && read_ram<uint32_t>(player) == 0x803C7DA0u) {
                const GolfLie lie{read_ram<uint32_t>(player + 0x78),
                                  std::bit_cast<float>(read_ram<uint32_t>(player + 0x54)),
                                  std::bit_cast<float>(read_ram<uint32_t>(player + 0x5C))};
                if (drive.Observe(frames, lie)) {
                    std::fprintf(stderr, "[probe] Golf advanced to stroke two at a new lie (%.1f, %.1f)\n",
                                 lie.x, lie.z);
                    next_stroke = frames;
                }
            }
        }
    }
    return next_stroke && frames - next_stroke >= 75;
}

bool DriveBoxingHit(uint32_t scene) {
    static unsigned frames = 0, round_frame = 0, confirmed = 0;
    if (++frames > 3000 && !confirmed) {
        std::fprintf(stderr, "[probe] Boxing timed out waiting for both hands and a landed hit (%u round frames)\n",
                     round_frame);
        std::_Exit(1);
    }
    if (g_boxing_hit.Started()) ++round_frame;
    const auto input = sportscompiled::probe::BoxingControls(frames, round_frame);
    g_ios_kernel.SetRemoteButtons(input.buttons);
    g_ios_kernel.SetRemoteAccel(input.remote[0], input.remote[1], input.remote[2]);
    g_ios_kernel.SetNunchukSample(0, input.nunchuk);
    if (confirmed) return frames - confirmed >= 48;

    // RSPE01 Rev 1, one-player Boxing. The second fighter is the red
    // opponent. Guard each object while the scene constructs the ring.
    if (!Memory::Contains(scene, 0xB0)) return false;
    const auto round = read_ram<uint32_t>(scene + 0xAC);
    const auto fighters = read_ram<uint32_t>(scene + 0x9C);
    if (!round || !Memory::Contains(round, 0xF0) || read_ram<uint32_t>(round + 0xEC) != 0x803C8AF4u ||
        !fighters || !Memory::Contains(fighters, 0x41C) ||
        read_ram<uint32_t>(fighters + 0x408) != 0x803C89C8u) return false;
    const auto opponent = read_ram<uint32_t>(fighters + 0x418);
    if (!opponent || !Memory::Contains(opponent, 0xDC) || read_ram<uint32_t>(opponent) != 0x803C8DD0u ||
        read_ram<uint32_t>(opponent + 0xB0) != 0x803C9058u) return false;
    const auto meter = read_ram<uint32_t>(opponent + 0xD8);
    if (!meter || !Memory::Contains(meter, 0x34) || read_ram<uint32_t>(meter + 0x30) != 0x803C9CE8u)
        return false;
    const auto health = std::bit_cast<float>(read_ram<uint32_t>(meter + 8));
    if (g_boxing_hit.Observe(read_ram<uint8_t>(round + 4), health)) {
        std::fprintf(stderr, "[probe] Boxing detected Wii Remote and Nunchuk motion, opponent at %.1f%% health\n",
                     100.f * health);
        confirmed = frames;
    }
    return false;
}

// RSPE01 Rev 1. The scorekeeper stores the first player's first roll at
// +0x74 (standing-pin mask), +0x84 (rack size), and +0xB0 (roll recorded).
// Drive only remote input. The retail game owns the ball and scorecard.
bool DriveBowlingRoll(uint32_t scene) {
    constexpr unsigned kApproachPhase = 2, kResultPhase = 4;
    static unsigned frames = 0;
    static unsigned previous_phase = ~0u;
    static unsigned phase_frames = 0;
    static bool released = false;
    static bool saw_empty_score = false;
    static bool scored = false;
    if (++frames > 1500) {
        std::fprintf(stderr, "[probe] Bowling first roll timed out (phase %u, B released %u)\n",
                     previous_phase, static_cast<unsigned>(released));
        std::_Exit(1);
    }
    if (!Memory::Contains(scene, 0xB8)) return false;
    const auto game = read_ram<uint32_t>(scene + 0xB4);
    if (game == 0 || !Memory::Contains(game, 0x40)) return false;
    const auto phase = read_ram<uint32_t>(game + 0x3C);
    if (phase != previous_phase) {
        previous_phase = phase;
        phase_frames = 0;
    }
    ++phase_frames;

    const auto scorecard = read_ram<uint32_t>(game + 0x14);
    if (scorecard != 0 && Memory::Contains(scorecard, 0xB1)) {
        const auto recorded = read_ram<uint8_t>(scorecard + 0xB0);
        if (phase == kApproachPhase && recorded == 0) saw_empty_score = true;
        if (!scored && released && saw_empty_score && phase == kResultPhase && recorded == 1 &&
            read_ram<uint32_t>(scorecard + 0x84) == 10) {
            const auto standing = read_ram<uint32_t>(scorecard + 0x74) & 0x3FFu;
            const int pins_down = 10 - std::popcount(standing);
            if (pins_down == 0) {
                std::fputs("[probe] Bowling recorded the roll, but all ten pins are still standing\n", stderr);
                std::_Exit(1);
            }
            std::fprintf(stderr, "[probe] Bowling scored the first roll: %d pins down\n", pins_down);
            scored = true;
        }
    }

    using namespace sportscompiled::probe;
    uint16_t buttons = 0;
    auto accel = kRestAccel;
    if (phase <= 1 && phase_frames % 60 < 12) {
        // Confirm the remote strap prompt with A+B, then the player card with A.
        buttons = (phase == 0 || (phase_frames / 60) % 2 == 0) ? kRemoteAAndB : kRemoteA;
    }
    if (phase == kApproachPhase) {
        constexpr unsigned kHoldB = 60, kSwing = 68, kReleaseB = 150;
        if (phase_frames >= kHoldB && phase_frames < kReleaseB) buttons = 0x0400;
        if (phase_frames == kReleaseB) released = true;
        if (phase_frames >= kSwing && phase_frames <= kReleaseB + 15) {
            // Keep a lateral tilt while sweeping the Y/Z axes through the release.
            constexpr RemoteAccel sweep[] = {
                {0x60, 0xC0, 0x60}, {0x60, 0xA0, 0x40}, {0x60, 0x60, 0x60}, {0x60, 0x40, 0x80},
                {0x60, 0x40, 0xC0}, {0x60, 0x60, 0xF0}, {0x60, 0x90, 0xE0}, {0x60, 0xB0, 0xA0}};
            accel = sweep[((phase_frames - kSwing) / 4) % std::size(sweep)];
        }
    }
    g_ios_kernel.SetRemoteButtons(buttons);
    g_ios_kernel.SetRemoteAccel(accel[0], accel[1], accel[2]);
    return scored;
}

#ifdef SPORTS_ENABLE_AURORA
void WaitForRemotes(bool paused) {
    using namespace sportscompiled::probe;
    if (!g_stock_remotes.Missing()) return;
    g_stock_remotes.Poll(true);
    if (!g_stock_remotes.Missing()) return;
    std::fprintf(stderr, "[wiimote] %s, waiting for player mask 0x%x\n",
                 paused ? "game paused" : "starting", g_stock_remotes.Missing());
    if (paused) {
        g_timing.Break();
        PrepareAuroraSceneDraw();
    }
    if (g_play_audio) PauseHostAudio(true);
    do {
        const auto next = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
        auto draw = paused ? +[] { DrawRemoteWait(g_stock_remotes.Missing(), g_stock_remotes.Count(), true, g_nunchuk); }
                           : +[] { DrawRemoteWait(g_stock_remotes.Missing(), g_stock_remotes.Count(), false, g_nunchuk); };
        if (!PresentAuroraLobby(draw)) {
            StopPresentation();
            std::_Exit(0);
        }
        std::this_thread::sleep_until(next);
        g_stock_remotes.Poll(true);
    } while (g_stock_remotes.Missing());
    std::fputs("[wiimote] all requested remotes ready\n", stderr);
    if (g_play_audio) PauseHostAudio(false);
    g_last_audio_update = std::chrono::steady_clock::now();
}
#endif

void WrapSceneDraw(CpuContext* ctx) {
#ifdef SPORTS_ENABLE_AURORA
    if (g_render && g_stock_remotes.Missing()) WaitForRemotes(true);
#endif
#ifdef SPORTS_TENNIS_MOD
    if (g_mod_pause) {
        // Let the last scene reach its own XFB before presenting a pause
        // screen. Keep elapsed wall time out of game and audio clocks.
        g_mod_pause = false;
#ifdef SPORTS_ENABLE_AURORA
        g_timing.Break();
        match_mod::SetTiming(0, g_timing.Seconds());
        if (g_render) sportscompiled::probe::PrepareAuroraSceneDraw();
        if (g_play_audio) sportscompiled::probe::PauseHostAudio(true);
#endif
        CheckModExit(match_mod::WaitForResume());
#ifdef SPORTS_ENABLE_AURORA
        if (g_play_audio) sportscompiled::probe::PauseHostAudio(false);
#endif
        g_last_audio_update = std::chrono::steady_clock::now();
    }
#endif
    const uint32_t scene = ctx->gpr[3];
    const bool title = scene == g_entered_title && HasSceneVtable(scene, kTitleSceneVtable);
    const bool menu = scene == g_entered_sports_menu &&
                      HasSceneVtable(scene, kSportsMenuVtable);
    const bool player_select = scene == g_entered_player_select &&
                               HasSceneVtable(scene, kPlayerSelectVtable);
    const bool tennis = scene == g_entered_tennis &&
                        HasSceneVtable(scene, kTennisSceneVtable);
    const bool golf_course = scene != 0 && scene == g_entered_golf_course;
    const bool other_sport = scene != 0 && scene == g_entered_other_sport &&
        (HasSceneVtable(scene, kBaseballSceneVtable) || HasSceneVtable(scene, kBowlingSceneVtable) ||
         HasSceneVtable(scene, kGolfSceneVtable) || HasSceneVtable(scene, kBoxingSceneVtable));
    const bool match_check = tennis && IsTennisMatchCheckpoint();
    const auto tennis_state = tennis ? ReadTennisState(scene) : TennisState{};
    const bool in_play = tennis && tennis_state.in_play;
    const bool bowling_scored = other_sport && g_checkpoint == Checkpoint::BowlingRoll &&
                                DriveBowlingRoll(scene);
    const bool baseball_hit = other_sport && g_checkpoint == Checkpoint::BaseballHit &&
                              DriveBaseballHit(scene);
    const bool golf_shot = other_sport && g_checkpoint == Checkpoint::GolfShot &&
                           DriveGolfShot(ctx->gpr[13]);
    const bool boxing_hit = other_sport && g_checkpoint == Checkpoint::BoxingHit && DriveBoxingHit(scene);
    const bool completed = bowling_scored || baseball_hit || golf_shot || boxing_hit;
#ifdef SPORTS_ENABLE_AURORA
    // Keep the guest's controller, physics, animation, audio, and scene
    // lifecycle at 59.94 Hz. Only the renderer's draw pass is optional.
    static bool skip_next = false;
    const bool eligible = g_half_rate && (in_play || (other_sport && !completed));
    // The mod draws a full-screen lobby over scripted setup. Give each
    // scene a real first draw, then refresh the hidden menu periodically.
    static uint32_t setup_scene = 0;
    static unsigned setup_updates = 0;
    const bool hidden = g_skip_setup && (!tennis || tennis_state.phase < 6);
    if (!hidden || scene != setup_scene) {
        setup_scene = scene;
        setup_updates = 0;
    }
    const bool skip = hidden ? setup_updates++ % 24 != 0 : eligible && skip_next;
    skip_next = eligible && !skip;
    g_skip_rendering = skip;
    const auto draw_start = std::chrono::steady_clock::now();
    if (g_render && !skip) sportscompiled::probe::PrepareAuroraSceneDraw();
#else
    constexpr bool skip = false;
#endif
    const size_t initial_draws = g_gx.DrawCount();
    func_80185048(ctx);
    const bool drew = g_gx.DrawCount() != initial_draws;
#ifdef SPORTS_ENABLE_AURORA
    g_skip_rendering = false;
    g_draw_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - draw_start).count();
    if (g_keyboard_remote) {
        g_keyboard_tennis_play = in_play;
    }
    if (skip) {
        using sportscompiled::probe::DrawnScene;
        sportscompiled::probe::MarkAuroraSceneDraw(hidden ? DrawnScene::Hidden : DrawnScene::Skipped);
    } else if (g_render && (title || menu || player_select || tennis || other_sport) && drew) {
        using sportscompiled::probe::DrawnScene;
        const auto drawn = title ? DrawnScene::Title :
                           menu ? DrawnScene::SportsMenu :
                           player_select ? DrawnScene::PlayerSelect :
                           bowling_scored ? DrawnScene::BowlingRoll :
                           baseball_hit ? DrawnScene::BaseballHit :
                           golf_shot ? DrawnScene::GolfShot :
                           boxing_hit ? DrawnScene::BoxingHit :
                           other_sport && HasSceneVtable(scene, kBaseballSceneVtable) ? DrawnScene::Baseball :
                           other_sport && HasSceneVtable(scene, kGolfSceneVtable) ? DrawnScene::Golf :
                           other_sport && HasSceneVtable(scene, kBoxingSceneVtable) ? DrawnScene::Boxing :
                           other_sport ? DrawnScene::Bowling :
                           in_play ? DrawnScene::TennisMatch : DrawnScene::Tennis;
        sportscompiled::probe::MarkAuroraSceneDraw(drawn);
    }
#endif
    if (menu && (g_checkpoint == Checkpoint::PlayerSelect || IsSportSceneCheckpoint())) {
        // Wait for the menu animation, step through the sport column cleanly, then confirm.
        static unsigned menu_frames = 0;
        ++menu_frames;
        if (IsBaseballCheckpoint() ||
            IsBowlingCheckpoint() ||
            IsGolfCheckpoint() || IsBoxingCheckpoint()) {
            const unsigned downs = IsBaseballCheckpoint() ? 1u :
                                   IsBowlingCheckpoint() ? 2u : IsGolfCheckpoint() ? 3u : 4u;
            const unsigned step = (menu_frames >= 75u) ? (menu_frames - 75u) / 30u : downs;
            const unsigned phase = (menu_frames >= 75u) ? (menu_frames - 75u) % 30u : 99u;
            if (menu_frames >= 75u && step < downs) {
                if (phase == 0u) g_ios_kernel.SetRemoteButtons(kRemoteDown);
                if (phase == 9u) g_ios_kernel.SetRemoteButtons(0);
            } else if (menu_frames == 75u + downs * 30u) {
                g_ios_kernel.SetRemoteButtons(kRemoteA);
            } else if (menu_frames == 90u + downs * 30u) {
                g_ios_kernel.SetRemoteButtons(0);
            }
        } else {
            switch (menu_frames) {
            case 75: g_ios_kernel.SetRemoteButtons(kRemoteDown); break;
            case 105: g_ios_kernel.SetRemoteButtons(kRemoteUp); break;
            case 135: g_ios_kernel.SetRemoteButtons(kRemoteA); break;
            case 84: case 114: case 150: g_ios_kernel.SetRemoteButtons(0); break;
            default: break;
            }
        }
    }
    if (player_select && (drew || skip) && IsSportSceneCheckpoint()) {
        DrivePlayerSelectToTennis(scene);
    }
    if (golf_course && drew && IsGolfCheckpoint()) {
        static unsigned course_frames = 0;
        switch (++course_frames) {
        case 60: case 140: g_ios_kernel.SetRemoteButtons(kRemoteA); break;
        case 75: case 155: g_ios_kernel.SetRemoteButtons(0); break;
        default: break;
        }
    }
#ifdef SPORTS_ENABLE_AURORA
    const bool headless = !g_render;
#else
    constexpr bool headless = true;
#endif
#ifdef SPORTS_TENNIS_MOD
    if (g_mod_mode != match_mod::Mode::Off && !tennis && (drew || skip)) {
        using match_mod::Setup;
        CheckModExit(match_mod::Loading(g_entered_player_select ? Setup::Players :
                                       g_entered_sports_menu ? Setup::Sport :
                                       g_entered_title ? Setup::Title : Setup::Startup));
    }
#endif
    if (match_check && (drew || skip)) {
        DriveTennisMatch(tennis_state);
        if (in_play) {
            static bool reported = false;
            if (!reported) {
                std::fputs("[probe] Tennis reached on-court play\n", stderr);
                reported = true;
            }
            const bool done = g_checkpoint == Checkpoint::TennisMatch ||
                              (g_checkpoint == Checkpoint::TennisServe && g_tennis_serve_contact) ||
                              (g_checkpoint == Checkpoint::TennisRally && g_rally.stage == RallyStage::Complete) ||
                              (g_checkpoint == Checkpoint::TennisPoint && g_tennis_point_scored);
            if (headless && done) {
                std::_Exit(0);
            }
        }
        if (headless && g_checkpoint == Checkpoint::TennisGame && g_tennis_game_finished) {
            std::_Exit(0);
        }
    }
    if (tennis && drew && g_checkpoint == Checkpoint::TennisSwing) {
        using namespace sportscompiled::probe;
        const unsigned tennis_frames = ++g_tennis_swing_frames;
        if (tennis_frames == 60) g_ios_kernel.SetRemoteButtons(kRemoteA);
        if (tennis_frames == 75) g_ios_kernel.SetRemoteButtons(0);
        auto accel = kRestAccel;
        for (const unsigned start : {kFirstSwingFrame, 220u, 290u}) {
            if (tennis_frames >= start && tennis_frames < start + 4) {
                // This earlier checkpoint tests motion transport in setup,
                // where a full sweep would also drive racket animations.
                accel = {0xD0, 0xA8, 0xD6};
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
        if (completed && drew) std::_Exit(0);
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
        // The first scene draw is often a solid black transition quad.
        // Require sustained scene geometry before declaring a successful entry.
        static unsigned sport_draws = 0;
        if (other_sport && drew && g_gx.DrawCount() - initial_draws >= 10 && ++sport_draws >= 45 &&
            IsOtherSportSceneCheck()) {
            std::fputs("[probe] sport scene drew after scripted Wii Remote input\n", stderr);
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
void ReportFrameTiming() {
    using sportscompiled::probe::DrawnScene;
    const char* sport = g_timing_scene == DrawnScene::Baseball ? "Baseball" :
                        g_timing_scene == DrawnScene::Bowling ? "Bowling" :
                        g_timing_scene == DrawnScene::Golf ? "Golf" :
                        g_timing_scene == DrawnScene::Boxing ? "Boxing" : "Tennis";
    const auto t = g_timing.Take();
    if (t.intervals == 0) return;
    std::fprintf(stderr, "[probe] %s present intervals (%zu): p50 %.1f ms, p95 %.1f ms, max %.1f ms\n",
                 sport, t.intervals, t.median_ms, t.p95_ms, t.max_ms);
    std::fprintf(stderr, "[probe] %.2f s of play, %.2f FPS, %.2f game frames/s, %u over 33.3 ms, %u over 50 ms\n",
                 t.seconds, t.fps, t.game_hz, t.over_33ms, t.over_50ms);
    std::fprintf(stderr, "[probe] per present: draw %.2f ms, present %.2f ms, GX storage %.2f MiB (peak %.2f MiB)\n",
                 t.mean_draw_ms, t.mean_present_ms, t.mean_storage_mib, t.peak_storage_mib);
    std::fprintf(stderr, "[probe] surface wait: mean %.2f ms, max %.2f ms\n", t.mean_surface_ms, t.peak_surface_ms);
    if (t.slowest.split) {
        const auto& frame = t.slowest.frame;
        std::fprintf(stderr, "[probe] longest interval at game frame %u, match %u point %u frame %u, "
                     "%.2f ms before submission, %.2f ms after, draw %.2f ms, surface wait %.2f ms, %u draws\n",
                     frame.game_frame, frame.match, frame.point, frame.match_frame, t.slowest.before_submit_ms,
                     t.slowest.after_submit_ms, frame.draw_ms, frame.surface_ms, frame.draw_calls);
    }
    std::fprintf(stderr, "[probe] per present: %.1f draws, GX uniforms %.3f MiB (peak %.3f MiB)\n",
                 t.mean_draw_calls, t.mean_uniform_mib, t.peak_uniform_mib);
    std::fprintf(stderr, "[probe] %llu game updates across %zu present intervals, largest gap %u updates\n",
                 static_cast<unsigned long long>(t.game_updates), t.intervals, t.largest_gap);
    if (g_play_audio) {
        std::fprintf(stderr, "[probe] in-play audio: %llu dropped frames, %u empty periods\n",
                     static_cast<unsigned long long>(t.dropped_audio_frames), t.empty_audio_periods);
    }
}

void StopPresentation() {
    ReportFrameTiming();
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
    using namespace std::chrono;
    // VIGetCurrentFrameBuffer in RSPE01 Rev 1 reads this SDK global.
    const uint32_t current_xfb = read_ram<uint32_t>(ctx->gpr[13] - 25320u);
    const bool output_enabled =
        (g_vi.ReadRegByOffset(sportscompiled::hw::VideoInterface::kVerticalTimingOffset) &
         sportscompiled::hw::VideoInterface::kActiveVideoLinesMask) != 0;
    // A scripted check needs the completed frame to verify its scene, even
    // when a software Vulkan driver is still compiling a cold pipeline.
    const auto worker_timeout_us = g_checkpoint == Checkpoint::None ? 100'000u : 30'000'000u;
    const auto present_start = steady_clock::now();
    sportscompiled::probe::DrawOverlay overlay = nullptr;
#ifdef SPORTS_TENNIS_OVERLAY
    if (g_mod_mode != match_mod::Mode::Off) overlay = match_mod::DrawOverlay;
#endif
    const auto result = sportscompiled::probe::PresentAuroraXfb(current_xfb, output_enabled,
                                                              worker_timeout_us, g_title_frames, g_draw_ms, overlay);
    const auto present_end = steady_clock::now();
#ifdef SPORTS_TENNIS_MOD
    // PresentAuroraXfb returns the previous display copy. Preserve its
    // location when the next guest update starts a new point or match.
    static match_mod::MatchFrame queued;
    const auto completed = queued;
    if (result.submitted && g_mod_mode != match_mod::Mode::Off) queued = match_mod::CurrentFrame();
#endif
    if (result.submitted) g_draw_ms = 0;
    const auto xfb = result.xfb;
    const bool skipped = result.scene == DrawnScene::Skipped;
    const bool bowling_frame = result.scene == DrawnScene::Bowling || result.scene == DrawnScene::BowlingRoll;
    const bool baseball_frame = result.scene == DrawnScene::Baseball || result.scene == DrawnScene::BaseballHit;
    const bool golf_frame = result.scene == DrawnScene::Golf || result.scene == DrawnScene::GolfShot;
    const bool boxing_frame = result.scene == DrawnScene::Boxing || result.scene == DrawnScene::BoxingHit;
    const bool playing = skipped || result.scene == DrawnScene::TennisMatch || bowling_frame || baseball_frame ||
                         golf_frame || boxing_frame;
    if ((result.presented || skipped) && !g_uncapped &&
        (g_checkpoint == Checkpoint::None || g_checkpoint == Checkpoint::TitlePlayback ||
         (playing && IsTimedCheckpoint()))) {
        // IOS waits can pump multiple retraces. Pace each display copy
        // once, including the deliberate omissions in half-rate mode.
        static auto next = steady_clock::time_point::min();
        static uint32_t last_frame = 0;
        const auto now = steady_clock::now();
        const auto frames = std::clamp(g_title_frames - last_frame, 1u, 2u);
        last_frame = g_title_frames;
        if (next == steady_clock::time_point::min() || now > next + 3 * kNtscFramePeriod) {
            next = now;
        } else {
            next += frames * kNtscFramePeriod;
            if (now < next) std::this_thread::sleep_until(next);
        }
    }
    if (InteractiveRemoteEnabled()) {
        g_stock_remotes.Poll(false);
        const size_t count = g_ios_kernel.RemoteFixtureCount();
        for (size_t slot = 0; slot < count; ++slot) {
            sportscompiled::probe::AuroraRemoteInput remote;
            const bool use_keyboard = slot == 0u && g_keyboard_remote;
            if (use_keyboard) {
                remote = sportscompiled::probe::ReadAuroraRemoteInput(
                    g_keyboard_tennis_play, g_ios_kernel.BarPosition() == sportscompiled::hle::IosKernel::SensorBar::Above);
            }
            if (slot < g_wiimote_specs.size()) {
                const auto& input = g_stock_remotes[slot];
                if (!input.samples.empty()) {
                    for (const auto& sample : input.samples) {
                        if (g_nunchuk) {
                            if (!sample.has_nunchuk) continue;
                            g_ios_kernel.SetNunchukSample(slot, sample.nunchuk);
                        }
                        const uint16_t buttons = sample.buttons | remote.buttons;
                        const auto ir = !sample.ir_visible && use_keyboard && remote.pointing
                            ? sportscompiled::hle::BtHciDevice::EncodePointerIr(remote.camera_x, remote.camera_y, true)
                            : sample.raw_ir;
                        g_ios_kernel.PushRemoteInputSample(slot, buttons, sample.accel, ir);
                    }
                    continue;
                }
                if (input.ready) {
                    if (use_keyboard && remote.buttons != 0u) {
                        g_ios_kernel.SetRemoteButtons(slot, remote.buttons);
                    }
                    continue;
                }
            }
            g_ios_kernel.SetRemoteButtons(slot, remote.buttons);
            g_ios_kernel.SetRemotePointer(slot, remote.camera_x, remote.camera_y, remote.pointing);
            g_ios_kernel.SetRemoteAccel(slot, remote.accel[0], remote.accel[1], remote.accel[2]);
        }
    }
    const bool presented = result.output_enabled && result.presented && result.draw_calls != 0;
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
    sportscompiled::probe::HostAudioStatus audio;
    if (g_play_audio) {
        audio = sportscompiled::probe::GetHostAudioStatus();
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
    const bool other_sport = result.scene == DrawnScene::Baseball || result.scene == DrawnScene::Golf ||
                             result.scene == DrawnScene::Bowling || result.scene == DrawnScene::Boxing;
    const bool measure = (g_frame_stats || IsTimedCheckpoint() || g_checkpoint == Checkpoint::TennisRally) &&
                         playing && !skipped;
    if (result.presented) {
        if (presented && measure) {
            const auto scene = bowling_frame ? DrawnScene::Bowling :
                               baseball_frame ? DrawnScene::Baseball :
                               golf_frame ? DrawnScene::Golf :
                               boxing_frame ? DrawnScene::Boxing : result.scene;
            if (g_timing_scene != scene) {
                ReportFrameTiming();
                g_timing.Break();
                g_timing_scene = scene;
            }
            const steady_clock::time_point presented_at{nanoseconds(result.presented_at_ns)};
            sportscompiled::probe::FrameTiming::Sample sample{
                presented_at, result.game_frame, result.draw_ms,
                duration<double, std::milli>(present_end - present_start).count(),
                result.storage_bytes, audio, result.surface_ms, result.uniform_bytes, result.draw_calls,
                steady_clock::time_point{nanoseconds(result.submitted_at_ns)}};
#ifdef SPORTS_TENNIS_MOD
            sample.match = completed.match;
            sample.point = completed.point;
            sample.match_frame = completed.frame;
#endif
            g_timing.Present(sample);
#ifdef SPORTS_TENNIS_MOD
            if (g_mod_mode != match_mod::Mode::Off) {
                match_mod::SetTiming(g_timing.RecentFps(), g_timing.Seconds());
                if (g_mod_options.minutes) {
                    g_minute.Present(sample);
                    if (g_minute.Seconds() >= 60.) {
                        const auto period = g_minute.Take();
                        std::fprintf(stderr, "[six] At %.2f active seconds, last minute %.2f FPS, %.2f Hz, "
                                     "p95 %.1f ms, max %.1f ms, %u over 33.3 ms, %u over 50 ms\n",
                                     g_timing.Seconds(), period.fps, period.game_hz, period.p95_ms, period.max_ms,
                                     period.over_33ms, period.over_50ms);
                    }
                }
            }
#endif
            if (g_frame_stats && g_timing.Size() >= 300) ReportFrameTiming();
        } else {
            g_timing.Break();
#ifdef SPORTS_TENNIS_MOD
            g_minute.Break();
#endif
        }
    }
    if (presented && result.scene == DrawnScene::BoxingHit) {
        std::fprintf(stderr, "[probe] presented Boxing after a hit (%u Aurora draw calls)\n",
                     result.draw_calls);
        StopPresentation();
        std::_Exit(0);
    }
    if (presented && result.scene == DrawnScene::GolfShot) {
        std::fprintf(stderr, "[probe] presented Golf after a drive (%u Aurora draw calls)\n",
                     result.draw_calls);
        StopPresentation();
        std::_Exit(0);
    }
    if (presented && result.scene == DrawnScene::BaseballHit) {
        std::fprintf(stderr, "[probe] presented Baseball after a hit (%u Aurora draw calls)\n",
                     result.draw_calls);
        StopPresentation();
        std::_Exit(0);
    }
    if (presented && result.scene == DrawnScene::BowlingRoll) {
        std::fprintf(stderr, "[probe] presented Bowling after the first roll (%u Aurora draw calls)\n",
                     result.draw_calls);
        StopPresentation();
        std::_Exit(0);
    }
    if (presented && (result.scene == DrawnScene::Tennis || other_sport)) {
        static DrawnScene last_scene = DrawnScene::None;
        static unsigned sport_presents = 0;
        if (result.scene != last_scene) {
            sport_presents = 0;
            last_scene = result.scene;
        }
        // Do not accept a blank display copy during the fade from player
        // select. Count substantial presents, including at half rate.
        if (!other_sport || result.draw_calls >= 10) ++sport_presents;
        const unsigned first_visible = other_sport ? (g_half_rate ? 30u : 60u) : 1u;
        if (sport_presents == first_visible && (!other_sport || result.draw_calls >= 10)) {
            const char* label = result.scene == DrawnScene::Baseball ? "baseball" :
                                result.scene == DrawnScene::Bowling ? "bowling" :
                                result.scene == DrawnScene::Golf ? "golf" :
                                result.scene == DrawnScene::Boxing ? "boxing" : "tennis";
            std::fprintf(stderr, "[probe] presented %s XFB 0x%08x (%u Aurora draw calls)\n",
                         label, xfb, result.draw_calls);
        }
        if ((g_checkpoint == Checkpoint::TennisScene || IsOtherSportSceneCheck()) &&
            sport_presents >= first_visible + 14) {
            StopPresentation();
            std::_Exit(0);
        }
        if (g_checkpoint == Checkpoint::TennisSwing && sport_presents >= 15 &&
            g_tennis_motion == TennisMotion::Observed) {
            StopPresentation();
            std::_Exit(0);
        }
    }
    if (presented && result.scene == DrawnScene::TennisMatch) {
        static unsigned match_presents = 0;
        static unsigned serve_presents = 0;
        static unsigned point_presents = 0;
        static unsigned rally_presents = 0;
        if (++match_presents == 1) {
            std::fprintf(stderr, "[probe] presented on-court Tennis XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
        }
        if (g_tennis_serve_contact && ++serve_presents == 1) {
            std::fprintf(stderr, "[probe] presented Tennis serve XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
        }
        if (g_rally.stage == RallyStage::Complete && ++rally_presents == 1) {
            std::fprintf(stderr, "[probe] presented Tennis rally return XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
        }
        if (g_tennis_point_scored && ++point_presents == 1) {
            std::fprintf(stderr, "[probe] presented Tennis post-point XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
        }
        if ((g_checkpoint == Checkpoint::TennisMatch && match_presents >= 15) ||
            (g_checkpoint == Checkpoint::TennisServe && serve_presents >= 6) ||
            (g_checkpoint == Checkpoint::TennisRally && rally_presents >= 6) ||
            (g_checkpoint == Checkpoint::TennisPoint && point_presents >= 6)) {
            StopPresentation();
            std::_Exit(0);
        }
    }
    if (presented && result.scene == DrawnScene::Tennis &&
        g_checkpoint == Checkpoint::TennisGame && g_tennis_game_finished) {
        static unsigned game_presents = 0;
        if (++game_presents == 1) {
            std::fprintf(stderr, "[probe] presented Tennis results XFB 0x%08x (%u Aurora draw calls)\n",
                         xfb, result.draw_calls);
        }
        if (game_presents >= 6) {
            StopPresentation();
            std::_Exit(0);
        }
    }
    if (result.quit) {
        StopPresentation();
#ifdef SPORTS_TENNIS_MOD
        if (g_mod_mode == match_mod::Mode::Remotes) std::_Exit(0);
#endif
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

void WrapDspAddTask(CpuContext* ctx) {
    func_80138C10(ctx);
    // AX polls its init flag immediately after submitting the boot task.
    // Service the DSP reply even if another PI source already held IRQ high.
    DispatchPendingInterrupts(*ctx);
}

void WrapSleepThread(CpuContext* ctx) {
    // AsyncDisplay sleeps on its own queue (+88), then assumes the display
    // tick (+108) advanced. Unlike a generic wait, it never retries a wake
    // from an unrelated alarm or audio interrupt. Returning early here
    // leaves both XFBs busy and costs a complete displayed frame.
    const bool display_wait = ctx->lr == kDisplayWaitReturn;
    const auto tick = ctx->gpr[3] + 20;
    const auto before = display_wait ? read_ram<uint32_t>(tick) : 0;
    // Real Wii OS enables MSR.EE inside SelectThread while putting the thread to sleep,
    // allowing pending PI/PE/DSP interrupts (e.g. GXDrawDone PE_FINISH) to fire and wake it.
    const uint32_t saved_msr = ctx->msr;
    const bool realtime = RealtimeAudioEnabled();
    if (!realtime) {
        PumpAudioDma(*ctx);
    }
    ctx->msr = saved_msr | 0x8000u;
    const unsigned aid_before = g_audio_dma_interrupts;
    const bool pumped_irq = realtime ? PumpAudioDma(*ctx) : false;
    const bool dispatched = pumped_irq || DispatchPendingInterrupts(*ctx) ||
                            g_audio_dma_interrupts != aid_before;
    ctx->msr = (ctx->msr & ~0x8000u) | (saved_msr & 0x8000u);

    const bool pumped_alarm = sportscompiled::hle::OsAlarmHle::PumpBoundAlarms(ctx);
    const bool pumped_ios = sportscompiled::hle::IosHle::PumpBoundCallbacks(ctx);
    if (display_wait) {
        if (read_ram<uint32_t>(tick) != before) return;
    } else if (dispatched || pumped_alarm || pumped_ios) {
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

constexpr TranslatedFunctionInfo kTranslations[] = {
#define PROBE_FUNCTION(guest, symbol, ...) \
    {.address = 0x##guest##u, __VA_OPT__(.nonvolatileFprWriteMask = __VA_ARGS__,) .rawCpuInvoker = symbol},
#include SPORTS_GUEST_FUNCTIONS_INC
#undef PROBE_FUNCTION
};

} // namespace

// The probe chooses its hooks once during option parsing. Publishing that
// choice enables WiiCompiled's direct-call and indirect-address caches.
void TranslatedFunctionRegistry::Finalize() {
    // Resolve every indirect entry through the same hooks as a direct call.
    // WiiCompiled's hash table uses open addressing and requires empty slots.
    constexpr uint32_t count = std::size(kTranslations);
    constexpr auto size = std::bit_ceil(2u * count);
    static std::array<RawDispatchRecord, count> records{};
    static std::array<RawDispatchHashSlot, size> slots{};
    static const RawDispatchHashTable table{slots.data(), size - 1, 32u - std::countr_zero(size)};
    for (unsigned i = 0; i < count; ++i) {
        const auto address = kTranslations[i].address;
        const auto* info = FindByAddressPtrSlow(address);
        records[i] = {address, info->rawCpuInvoker, NonvolatileFprGuardMaskFor(info),
                      ShouldPreserveNonvolatileGprsForRawCpuCall(info)};
        auto index = RawDispatchHashIndex(table, address);
        while (slots[index].record) index = (index + 1) & table.mask;
        slots[index] = {address, &records[i]};
    }
    rawDispatchTable_.store(&table, std::memory_order_release);
    lookupPublished_.store(true, std::memory_order_release);
}

const TranslatedFunctionInfo* TranslatedFunctionRegistry::FindByAddressPtrSlow(uint32_t address) {
    using namespace sportscompiled;
#ifdef SPORTS_TENNIS_MOD
    if (g_mod_mode != match_mod::Mode::Off) {
        if (const auto* entry = match_mod::Lookup(address)) return entry;
    }
#endif
    if (const auto* target = probe::NativeTargetEntry(address, g_verify_tennis_targets)) return target;
    if (IsTennisServeCheckpoint()) {
        if (address == kAddrTennisAction) {
            static const TranslatedFunctionInfo entry{
                .address = kAddrTennisAction, .rawCpuInvoker = &WrapTennisAction};
            return &entry;
        }
        if (address == kAddrTennisContact) {
            static const TranslatedFunctionInfo entry{
                .address = kAddrTennisContact, .rawCpuInvoker = &WrapTennisContact};
            return &entry;
        }
    }
    if (g_nunchuk && address == kAddrWpadCreateKey) {
        static const TranslatedFunctionInfo entry{
            .address = kAddrWpadCreateKey, .rawCpuInvoker = &WrapWpadCreateKey};
        return &entry;
    }
    if (IsRemoteCheckpoint() && address == kAddrKpadRead) {
        static const TranslatedFunctionInfo entry{
            .address = kAddrKpadRead, .rawCpuInvoker = &WrapKpadRead};
        return &entry;
    }
#ifdef SPORTS_ENABLE_AURORA
    if ((g_half_rate || g_skip_setup) && address == kAddrRendering) {
        static const TranslatedFunctionInfo rendering_entry{
            .address = kAddrRendering, .rawCpuInvoker = [](CpuContext* cpu) {
                if (!g_skip_rendering) func_801AF7F8(cpu);
            }};
        return &rendering_entry;
    }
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
        static const TranslatedFunctionInfo entry{
            .address = kAddrEnableInterrupts, .rawCpuInvoker = &WrapEnableInterrupts};
        return &entry;
    }
    if (address == kAddrRestoreInterrupts) {
        static const TranslatedFunctionInfo entry{
            .address = kAddrRestoreInterrupts, .rawCpuInvoker = &WrapRestoreInterrupts};
        return &entry;
    }
    if (address == kAddrSleepThread) {
        static const TranslatedFunctionInfo entry{
            .address = kAddrSleepThread, .rawCpuInvoker = &WrapSleepThread};
        return &entry;
    }
    if (address == kAddrDspAddTask) {
        static const TranslatedFunctionInfo entry{
            .address = kAddrDspAddTask, .rawCpuInvoker = &WrapDspAddTask};
        return &entry;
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
    if (hle == nullptr && (address == 0x80269610u || address == 0x802DBC10u)) {
        // Standalone trailing blr stubs swallowed by unsplit ogws symbols.
        hle = +[](CpuContext*) {};
    }
    if (hle != nullptr) {
        // A cached pointer must identify this handler for the rest of the
        // process. One shared scratch record would alias unrelated IOS calls.
        static std::map<uint32_t, TranslatedFunctionInfo> handlers;
        static std::mutex mutex;
        std::lock_guard lock(mutex);
        return &handlers.try_emplace(address, TranslatedFunctionInfo{
            .address = address, .rawCpuInvoker = hle}).first->second;
    }
    const auto* begin = std::begin(kTranslations);
    const auto* end = std::end(kTranslations);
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

int CheckWiimotes(std::vector<std::string> specs, bool nunchuk) {
    using namespace sportscompiled::probe;
    using namespace std::chrono;
    if (specs.empty()) specs.emplace_back("auto");
    StockRemotes remotes;
    if (!remotes.Open(specs, false, nunchuk)) return 2;
    std::fputs("[wiimote] Aim at the powered sensor bar, press A+B together, then tilt each remote.\n", stderr);
    if (nunchuk) std::fputs("[wiimote] On each Nunchuk press C+Z together and tilt the Nunchuk.\n", stderr);
    struct Check {
        bool buttons = false, two_dots = false, motion = false, saw_one = false;
        bool extension_buttons = false, extension_motion = false;
        std::optional<RemoteAccel> baseline, extension_baseline;
        bool Complete(bool extension) const {
            return buttons && two_dots && motion && (!extension || (extension_buttons && extension_motion));
        }
    };
    auto moved = [](std::optional<RemoteAccel>& baseline, RemoteAccel current) {
        if (!baseline) baseline = current;
        for (size_t i = 0; i < current.size(); ++i)
            if (std::abs(int(current[i]) - int((*baseline)[i])) >= 12) return true;
        return false;
    };
    std::vector<Check> checks(specs.size());
    const auto deadline = steady_clock::now() + seconds{30};
    while (steady_clock::now() < deadline) {
        remotes.Poll(true);
        for (size_t slot = 0; slot < remotes.Count(); ++slot) {
            const auto& input = remotes[slot];
            auto& check = checks[slot];
            if (!input.ready) {
                check = {};
                continue;
            }
            const auto player = slot + 1;
            for (const auto& sample : input.samples) {
                if (!check.buttons && (sample.buttons & kRemoteAAndB) == kRemoteAAndB) {
                    check.buttons = true;
                    std::fprintf(stderr, "[wiimote] P%zu A+B received\n", player);
                }
                if (!check.two_dots && sample.has_ir) {
                    const auto visible = ReadIrDots(sample.raw_ir);
                    if (!check.saw_one && visible.count == 1) {
                        check.saw_one = true;
                        std::fprintf(stderr, "[wiimote] P%zu one IR dot visible. Aim toward the center of the bar.\n",
                                     player);
                    } else if (visible.count >= 2) {
                        check.two_dots = true;
                        const auto a = visible.dots[0], b = visible.dots[1];
                        std::fprintf(stderr, "[wiimote] P%zu two IR dots visible at (%u, %u) and (%u, %u)\n",
                                     player, a.x, a.y, b.x, b.y);
                        if (visible.count > 2) std::fputs("[wiimote] Extra IR lights in view. Check for glare.\n", stderr);
                    }
                }
                if (!check.motion && sample.has_accel && moved(check.baseline, sample.accel)) {
                    check.motion = true;
                    std::fprintf(stderr, "[wiimote] P%zu accelerometer changed\n", player);
                }
                if (nunchuk && sample.has_nunchuk) {
                    const auto& data = sample.nunchuk;
                    if (!check.extension_buttons && (data[5] & 3u) == 0) {
                        check.extension_buttons = true;
                        std::fprintf(stderr, "[wiimote] P%zu C+Z received\n", player);
                    }
                    if (!check.extension_motion && moved(check.extension_baseline, {data[2], data[3], data[4]})) {
                        check.extension_motion = true;
                        std::fprintf(stderr, "[wiimote] P%zu Nunchuk accelerometer changed\n", player);
                    }
                }
            }
        }
        if (std::all_of(checks.begin(), checks.end(), [=](const auto& c) { return c.Complete(nunchuk); })) return 0;
        std::this_thread::sleep_for(milliseconds{5});
    }
    for (size_t i = 0; i < checks.size(); ++i) {
        const auto& c = checks[i];
        if (!c.Complete(nunchuk))
            std::fprintf(stderr, "[wiimote] P%zu timed out: connected=%d A+B=%d two-IR-dots=%d motion=%d\n",
                         i + 1, remotes[i].client.IsConnected(), c.buttons, c.two_dots, c.motion);
        if (nunchuk && !c.Complete(true))
            std::fprintf(stderr, "[wiimote] P%zu Nunchuk: C+Z=%d motion=%d\n",
                         i + 1, c.extension_buttons, c.extension_motion);
    }
    return 1;
}

} // namespace

int main(int argc, char** argv) {
#ifdef SPORTS_ENABLE_AURORA
    if (argc == 2 && std::string_view(argv[1]) == "--check-audio-output")
        return sportscompiled::probe::CheckAudioOutput() ? 0 : 1;
#endif
    if (argc == 2 && std::string_view(argv[1]) == "--check-tennis-targets") {
        g_verify_tennis_targets = true;
        if (!initialize_guest_memory()) return 2;
        if (!CheckRamPages()) {
            std::fputs("[probe] guest RAM view check failed\n", stderr);
            return 2;
        }
        TranslatedFunctionRegistry::Finalize();
        // Direction fixtures use the local trigonometry and shot tables.
        InitializeDataSections();
        return sportscompiled::probe::CheckTennisTargetFixtures(g_gx) ? 0 : 1;
    }
    if (argc >= 2 && argc <= 6 && (std::string_view(argv[1]) == "--check-wiimote" ||
                                  std::string_view(argv[1]) == "--check-nunchuk")) {
        return CheckWiimotes({argv + 2, argv + argc}, std::string_view(argv[1]) == "--check-nunchuk");
    }
    const bool mount_disc = argc >= 3 && std::string_view(argv[1]) == "--disc-dir";
    using SensorBar = sportscompiled::hle::IosKernel::SensorBar;
    std::optional<SensorBar> sensor_bar;
    bool valid_options = argc == 1 || (argc == 3 && mount_disc);
    auto parse_nand_flag = [&](int& i, std::string_view flag) -> bool {
        if (flag == "--nand-dir" && g_nand_dir.empty() && i + 1 < argc && argv[i + 1][0] != '\0') {
            g_nand_dir = argv[++i];
            return true;
        }
        if (flag.rfind("--nand-dir=", 0) == 0 && g_nand_dir.empty() && flag.size() > 11u) {
            g_nand_dir = std::string(flag.substr(11u));
            return true;
        }
        return false;
    };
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
                   option == "--check-tennis-scene" || option == "--check-tennis-swing" ||
                   option == "--check-tennis-match" || option == "--check-tennis-serve" ||
                   option == "--check-tennis-targets" || option == "--check-tennis-rally" ||
                   option == "--check-tennis-point" || option == "--check-tennis-game" ||
#ifdef SPORTS_TENNIS_MOD
                   option == "--check-six-player" || option == "--six-player" ||
#endif
                   option == "--check-baseball-scene" || option == "--check-baseball-hit" ||
                   option == "--check-bowling-scene" ||
                   option == "--check-bowling-roll" || option == "--check-golf-scene" ||
                   option == "--check-golf-shot" || option == "--check-boxing-scene" ||
                   option == "--check-boxing-hit") {
            g_verify_tennis_targets = option == "--check-tennis-targets";
#ifdef SPORTS_TENNIS_MOD
            if (option == "--check-six-player") g_mod_mode = match_mod::Mode::Scripted;
            if (option == "--six-player") g_mod_mode = match_mod::Mode::Remotes;
#endif
            g_checkpoint = option == "--check-sports-menu" ? Checkpoint::SportsMenu :
#ifdef SPORTS_TENNIS_MOD
                           g_mod_mode != match_mod::Mode::Off ? Checkpoint::TennisGame :
#endif
                           option == "--check-player-select" ? Checkpoint::PlayerSelect :
                           option == "--check-tennis-scene" ? Checkpoint::TennisScene :
                           option == "--check-tennis-swing" ? Checkpoint::TennisSwing :
                           option == "--check-tennis-match" ? Checkpoint::TennisMatch :
                           option == "--check-tennis-serve" ? Checkpoint::TennisServe :
                           (g_verify_tennis_targets || option == "--check-tennis-rally") ? Checkpoint::TennisRally :
                           option == "--check-tennis-point" ? Checkpoint::TennisPoint :
                           option == "--check-tennis-game" ? Checkpoint::TennisGame :
                           option == "--check-baseball-scene" ? Checkpoint::BaseballScene :
                           option == "--check-baseball-hit" ? Checkpoint::BaseballHit :
                           option == "--check-bowling-scene" ? Checkpoint::BowlingScene :
                           option == "--check-bowling-roll" ? Checkpoint::BowlingRoll :
                           option == "--check-golf-shot" ? Checkpoint::GolfShot :
                           option == "--check-boxing-hit" ? Checkpoint::BoxingHit :
                           option == "--check-boxing-scene" ? Checkpoint::BoxingScene :
                           Checkpoint::GolfScene;
            g_nunchuk = IsBoxingCheckpoint();
            valid_options = true;
#ifdef SPORTS_TENNIS_MOD
            bool chose_length = false, chose_players = false;
            size_t device_count = 0;
#endif
            for (int i = 4; i < argc; ++i) {
                const std::string_view flag = argv[i];
#ifdef SPORTS_TENNIS_MOD
                if (g_mod_mode != match_mod::Mode::Off) {
                    if (g_mod_mode == match_mod::Mode::Remotes && flag == "--wiimote" &&
                        device_count < g_mod_options.devices.size() && i + 1 < argc &&
                        argv[i + 1][0] != '-' && argv[i + 1][0] != '\0') {
                        g_mod_options.devices[device_count++] = argv[++i];
                        continue;
                    }
                    if (g_mod_mode == match_mod::Mode::Remotes && flag == "--players" &&
                        !chose_players && i + 1 < argc) {
                        const std::string_view count = argv[++i];
                        if (count.size() != 1 || count[0] < '1' || count[0] > '6') {
                            valid_options = false;
                            break;
                        }
                        g_mod_options.players = count[0] - '0';
                        chose_players = true;
                        continue;
                    }
                    if (flag == "--best-of" && !chose_length && i + 1 < argc) {
                        const std::string_view length = argv[++i];
                        if (length != "1" && length != "3" && length != "5") {
                            valid_options = false;
                            break;
                        }
                        g_mod_options.best_of = length[0] - '0';
                        chose_length = true;
                        continue;
                    }
                    if (flag == "--rotate" && !g_mod_options.rotate) {
                        g_mod_options.rotate = true;
                        continue;
                    }
                    if (flag == "--no-rumble" && g_mod_mode == match_mod::Mode::Remotes && g_mod_options.rumble) {
                        g_mod_options.rumble = false;
                        continue;
                    }
#ifdef SPORTS_TENNIS_OVERLAY
                    if (g_mod_mode == match_mod::Mode::Scripted && flag == "--minutes" &&
                        !g_mod_options.minutes && i + 1 < argc) {
                        const std::string_view text = argv[++i];
                        const auto end = text.data() + text.size();
                        const auto result = std::from_chars(text.data(), end, g_mod_options.minutes);
                        if (result.ec != std::errc{} || result.ptr != end || !g_mod_options.minutes) {
                            valid_options = false;
                            break;
                        }
                        continue;
                    }
                    if (flag == "--match-menu" && g_mod_mode == match_mod::Mode::Remotes && !g_mod_options.match_menu) {
                        g_mod_options.match_menu = true;
                        continue;
                    }
                    if (flag == "--fps" && !g_mod_options.show_fps) {
                        g_mod_options.show_fps = true;
                        continue;
                    }
#endif
                    if (flag == "--rally-csv" && !g_mod_options.rally_csv) {
                        g_mod_options.rally_csv = true;
                        continue;
                    }
                    if (g_mod_mode == match_mod::Mode::Scripted && flag == "--check-rematch" &&
                        !g_mod_options.check_rematch) {
                        g_mod_options.check_rematch = true;
                        continue;
                    }
                }
#endif
                if (parse_nand_flag(i, flag)) continue;
#ifdef SPORTS_ENABLE_AURORA
                if (flag == "--render" && !g_render) {
                    g_render = true;
                } else if (flag == "--fullscreen" && !g_fullscreen) {
                    g_fullscreen = true;
#ifdef SPORTS_TENNIS_MOD
                } else if (flag == "--frame-stats" && !g_frame_stats &&
                           g_mod_mode == match_mod::Mode::Remotes) {
                    g_frame_stats = true;
#endif
                } else if (flag == "--audio" && !g_play_audio) {
                    g_play_audio = true;
                } else if (flag == "--uncapped" && !g_uncapped && IsTimedCheckpoint()) {
                    g_uncapped = true;
                } else if (flag == "--half-rate" && !g_half_rate &&
                           (IsTennisMatchCheckpoint() || IsBaseballCheckpoint() ||
                            IsBowlingCheckpoint() || IsGolfCheckpoint() || IsBoxingCheckpoint())) {
                    g_half_rate = true;
                } else {
                    valid_options = false;
                    break;
                }
#else
                valid_options = false;
                break;
#endif
            }
#ifdef SPORTS_TENNIS_MOD
            if (device_count > g_mod_options.players) valid_options = false;
#endif
#ifdef SPORTS_ENABLE_AURORA
#ifdef SPORTS_TENNIS_MOD
            if (g_uncapped && g_mod_mode == match_mod::Mode::Remotes) valid_options = false;
            if (!g_render && (g_mod_options.show_fps || g_mod_options.match_menu || g_mod_options.minutes))
                valid_options = false;
#endif
            if ((g_play_audio || g_uncapped || g_half_rate || g_fullscreen || g_frame_stats) && !g_render) {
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
                    } else if (flag == "--fullscreen" && !g_fullscreen) {
                        g_fullscreen = true;
                    } else if (flag == "--frame-stats" && !g_frame_stats) {
                        g_frame_stats = true;
                    } else if (flag == "--half-rate" && !g_half_rate) {
                        g_half_rate = true;
                    } else if (flag == "--keyboard" && !g_keyboard_remote) {
                        g_keyboard_remote = true;
                    } else if (flag == "--nunchuk" && !g_nunchuk) {
                        g_nunchuk = true;
                    } else if (flag == "--sensor-bar" && !sensor_bar && i + 1 < argc) {
                        const std::string_view position = argv[++i];
                        if (position == "above") sensor_bar = SensorBar::Above;
                        else if (position == "below") sensor_bar = SensorBar::Below;
                        else {
                            std::fputs("[probe] --sensor-bar expects above or below\n", stderr);
                            return 2;
                        }
                    } else if (flag == "--wiimote" &&
                               g_wiimote_specs.size() < sportscompiled::hle::BtHciDevice::kMaxRemotes) {
                        std::string spec = "auto";
                        if (i + 1 < argc && argv[i + 1][0] != '-') {
                            spec = argv[++i];
                        }
                        g_wiimote_specs.push_back(std::move(spec));
                    } else if (flag.rfind("--wiimote=", 0) == 0 &&
                               g_wiimote_specs.size() < sportscompiled::hle::BtHciDevice::kMaxRemotes) {
                        g_wiimote_specs.emplace_back(flag.substr(10));
                    } else if (parse_nand_flag(i, flag)) {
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
    if (g_nunchuk && !IsBoxingCheckpoint() && g_wiimote_specs.empty()) {
        std::fputs("[probe] --nunchuk requires a Wii Remote. Add --wiimote auto.\n", stderr);
        return 2;
    }
    if (!valid_options) {
        std::fprintf(stderr, "Usage: %s --check-tennis-targets | "
#ifdef SPORTS_ENABLE_AURORA
                     "--check-audio-output | "
#endif
                     "(--check-wiimote|--check-nunchuk) [auto|/dev/hidrawX|MAC]...\n       %s [--disc-dir PATH [--check-frame|--check-title-scene|--check-audio-dma"
                     "|--check-title-audio WAV|--check-remote-buttons|--check-sports-menu"
                     "|--check-player-select|--check-tennis-scene|--check-tennis-swing"
                     "|--check-tennis-match|--check-tennis-serve|--check-tennis-rally|--check-tennis-targets|--check-tennis-point|--check-tennis-game"
#ifdef SPORTS_TENNIS_MOD
                     "|(--six-player [--players 1-6] [--wiimote SPEC]... [--no-rumble]|--check-six-player [--check-rematch]) [--best-of 1|3|5] [--rotate] [--rally-csv]"
#ifdef SPORTS_TENNIS_OVERLAY
                     " [--fps] [--match-menu] [--minutes N]"
#endif
#endif
                     "|--check-baseball-scene|--check-baseball-hit|--check-bowling-scene|--check-bowling-roll|--check-golf-scene|--check-golf-shot|--check-boxing-scene|--check-boxing-hit"
#ifdef SPORTS_ENABLE_AURORA
                     " [--render [--audio] [--fullscreen] [--uncapped] [--half-rate]]|--preview-title|--render [--audio] [--fullscreen] [--frame-stats] [--half-rate] [--keyboard] [--wiimote [auto|/dev/hidrawX|MAC]]... [--nunchuk] [--sensor-bar above|below] [--nand-dir PATH]"
                     "|--check-title-handoff|--check-title-playback"
#endif
                     "]]\n",
                     argv[0], argv[0]);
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
    if (IsRemoteCheckpoint() || InteractiveRemoteEnabled()) {
        g_ios_kernel.EnableRemoteFixture(InteractiveRemoteCount(), sensor_bar.value_or(SensorBar::Below));
        if (g_nunchuk) {
            for (size_t slot = 0; slot < InteractiveRemoteCount(); ++slot) g_ios_kernel.EnableNunchuk(slot);
        }
    }
    if (!g_nand_dir.empty()) {
        if (!g_ios_kernel.SetNandDirectory(g_nand_dir)) {
            std::fprintf(stderr, "[probe] could not mount NAND directory '%s'\n", g_nand_dir.c_str());
            return 2;
        }
        std::fprintf(stderr, "[probe] mounted persistent NAND at %s\n", g_nand_dir.c_str());
    }
#ifdef SPORTS_TENNIS_MOD
    // The generated initializer logs its sections to cout. Keep stdout
    // available for a clean stream of per-player rows in this mode.
    if (g_mod_options.rally_csv) std::cout.rdbuf(std::cerr.rdbuf());
#endif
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
        const char* cache_dir = std::getenv("SPORTS_AURORA_CACHE_DIR");
        if (cache_dir == nullptr && ::access(SPORTS_AURORA_CACHE_DIR, W_OK) == 0) {
            cache_dir = SPORTS_AURORA_CACHE_DIR;
        }
        // With no local build cache, Aurora uses SDL's per-user directory.
        void (*initialize_overlay)() = g_wiimote_specs.empty() ? nullptr :
                                        sportscompiled::probe::InitializeRemoteOverlay;
#ifdef SPORTS_TENNIS_OVERLAY
        if (g_mod_mode != match_mod::Mode::Off) initialize_overlay = match_mod::InitializeOverlay;
#endif
        if (!sportscompiled::probe::StartAurora(argv[0], cache_dir, g_preview_efb, g_fullscreen, g_uncapped,
                                               initialize_overlay)) {
            return 2;
        }
        if (g_play_audio && !sportscompiled::probe::StartHostAudio()) {
            if (g_checkpoint != Checkpoint::None) {
                StopPresentation();
                return 2;
            }
            std::fputs("[probe] continuing muted because SDL audio playback could not open\n", stderr);
            g_play_audio = false;
        }
        g_gx.SetPacketCallback(sportscompiled::probe::SubmitAuroraPacket, &g_gx,
                               sportscompiled::probe::SubmitAuroraGeometry, /*skip_padding=*/true);
        g_vi_hle.SetRetraceCallback(OnAuroraRetrace);
        if (g_keyboard_remote) {
            std::fputs("[probe] desktop remote: mouse=pointer, click/Z=A, X=B, Enter=A+B, arrows=D-pad, Space/R-click=swing\n", stderr);
        }
        if (!g_stock_remotes.Open(g_wiimote_specs, g_keyboard_remote, g_nunchuk)) {
            StopPresentation();
            return 2;
        }
        WaitForRemotes(false);
    }
#endif

#ifdef SPORTS_TENNIS_MOD
    match_mod::PresentLobby lobby = nullptr;
#ifdef SPORTS_TENNIS_OVERLAY
    if (g_render && g_mod_mode != match_mod::Mode::Off) {
        g_skip_setup = true;
        lobby = [] { return sportscompiled::probe::PresentAuroraLobby(match_mod::DrawOverlay); };
    }
#endif
    if (g_mod_mode != match_mod::Mode::Off)
        CheckModExit(match_mod::Start(g_mod_mode, g_mod_options, lobby));
#endif
    std::fprintf(stderr, "[probe] entering translated Wii Sports startup at 0x%08x\n", kEntry);
    TranslatedFunctionRegistry::Finalize();
    CpuContext& cpu = GetPersistentCpuContext();
    cpu.pc = kEntry;
    InvokeDirectCpu<kEntry>(&cpu);
#ifdef SPORTS_ENABLE_AURORA
    g_stock_remotes.Close();
    if (g_render) {
        StopPresentation();
    }
#endif
    std::fputs("[probe] translated startup returned\n", stderr);
    return g_checkpoint == Checkpoint::None ? 0 : 1;
}
