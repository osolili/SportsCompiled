#include "startup_probe/aurora_bridge.h"

#include "aurora/aurora.h"
#include "aurora/event.h"
#include "aurora/gfx.h"
#include "dolphin/gx/GXAurora.h"
#include "dolphin/gx/GXCommandList.h"
#include "guest_abi/memory_access.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

extern "C" void aurora_end_frame_without_present();

// Pinned Aurora's GXGeometry.cpp exposes a verbatim FIFO append. The public
// GXCallDisplayList also mutates Aurora's SDK shadow state, which the guest owns.
namespace aurora::gx::fifo {
void write_raw_draw_data(const uint8_t* data, uint32_t length);
void drain();
}
namespace aurora::video {
void set_black(bool black) noexcept;
}
namespace aurora::gamepad {
// NDC in the actual presentation viewport, including letterbox and DPI.
// Pinned Aurora uses this seam for its own host WPAD backend.
bool get_mouse_pointer(float* x, float* y) noexcept;
}

namespace sportscompiled::probe {
namespace {

bool frame_open = false;
bool recorded_scene = false;
uint32_t submitted_draws = 0;
bool preview_efb_output = false;
DrawnScene efb_scene = DrawnScene::None;
DrawnScene copied_scene = DrawnScene::None;
uint32_t copied_xfb = 0;
std::array<uint32_t, 256> bp{};
uint32_t bp_mask = 0xFFFFFFu;
unsigned rejected_packets = 0;
struct TextureCopyDestination {
    uint32_t width = 0, height = 0, format = 0;
    bool mipmap = false;
} tex_copy;
struct Palette {
    uint32_t address = 0;
    uint16_t entries = 0;
    int slot = -1;
    uint32_t format = 0;
};
struct BoundArray {
    const uint8_t* data = nullptr;
    uint32_t size = 0;
};
std::array<BoundArray, 16> bound_arrays{};
std::array<Palette, 1024> palettes{};
unsigned palette_slots = 0;

uint32_t ReadBe32(const uint8_t* p) {
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

void Submit(std::span<const uint8_t> cmd) {
    aurora::gx::fifo::write_raw_draw_data(cmd.data(), static_cast<uint32_t>(cmd.size()));
}

void Reject(const char* type, uint32_t address) {
    if (++rejected_packets <= 8) {
        std::fprintf(stderr, "[aurora] unsupported or out-of-range %s at 0x%08x\n", type, address);
    }
}

const uint8_t* Resolve(uint32_t address, size_t length) {
    return length != 0 && Memory::Contains(address, length) ? Memory::GetPointer(address, length)
                                                          : nullptr;
}

// Encode Aurora's extension packets in the same big-endian stream as GX.
template <typename... Args>
void Extension(uint16_t command, Args... args) {
    std::array<uint8_t, 3 + (0 + ... + sizeof(Args))> bytes{
        GX_AURORA, static_cast<uint8_t>(command >> 8), static_cast<uint8_t>(command)};
    if constexpr (sizeof...(Args) != 0) {
        size_t i = 3;
        const auto append = [&](uint64_t value, size_t size) {
            while (size != 0) {
                bytes[i++] = static_cast<uint8_t>(value >> (8 * --size));
            }
        };
        (append(args, sizeof(args)), ...);
    }
    Submit(bytes);
}

bool BindArray(const hw::GxInterface& gx, unsigned slot, uint32_t size) {
    const uint32_t addr = gx.CpReg(0xA0 + slot) & 0x1FFFFFFFu;
    const auto* data = Resolve(addr, size);
    if (data == nullptr) {
        Reject("GX array", addr);
        return false;
    }
    auto& bound = bound_arrays[slot];
    if (bound.data == data && size <= bound.size) {
        return true;
    }
    bound = {data, size};
    Extension(GX_AURORA_LOAD_ARRAYBASE | slot, uint64_t{reinterpret_cast<uintptr_t>(data)},
              size, uint8_t{0}); // Guest arrays are big-endian.
    return true;
}

size_t TextureBytes(uint32_t image, uint32_t mode1) {
    const unsigned format = (image >> 20) & 15;
    unsigned width = (image & 1023) + 1;
    unsigned height = ((image >> 10) & 1023) + 1;
    unsigned tile_w = 4, tile_h = 4, tile_bytes = 32;
    switch (format) {
    case 0: // I4
    case 8: // C4
    case 14: // CMPR
        tile_w = tile_h = 8;
        break;
    case 1: // I8
    case 2: // IA4
    case 9: // C8
        tile_w = 8;
        break;
    case 3: // IA8
    case 4: // RGB565
    case 5: // RGB5A3
    case 10: // C14X2
        break;
    case 6: // RGBA8
        tile_bytes = 64;
        break;
    default:
        return 0;
    }
    const unsigned max_lod = ((mode1 >> 8) & 255) / 16;
    size_t total = 0;
    for (unsigned lod = 0; lod <= max_lod; ++lod) {
        total += ((width + tile_w - 1) / tile_w) * ((height + tile_h - 1) / tile_h) * tile_bytes;
        if (width == 1 && height == 1) {
            break;
        }
        width = std::max(width / 2, 1u);
        height = std::max(height / 2, 1u);
    }
    return total;
}

void BindPalette(const Palette& palette) {
    if (palette.slot < 0 || palette.entries == 0) {
        return;
    }
    const auto* data = Resolve(palette.address, palette.entries * 2u);
    if (data == nullptr) {
        Reject("GX palette", palette.address);
        return;
    }
    Extension(GX_AURORA_LOAD_TLUT_POINTER, static_cast<uint8_t>(palette.slot),
              uint64_t{reinterpret_cast<uintptr_t>(data)}, palette.format, palette.entries);
}

void SubmitBp(std::span<const uint8_t> packet) {
    const uint8_t id = packet[1];
    const uint32_t raw = ReadBe32(packet.data() + 1) & 0xFFFFFFu;
    if (id == 0xFE) {
        bp_mask = raw;
        return;
    }
    uint32_t value = bp[id] = (bp[id] & ~bp_mask) | (raw & bp_mask);
    bp_mask = 0xFFFFFFu;
    if (id == 0x65) {
        // Guest BP uses 512-byte TMEM addresses; Aurora uses logical TLUT slots.
        auto& palette = palettes[value & 1023];
        palette.address = (bp[0x64] << 5) & 0x1FFFFFFFu;
        palette.entries = static_cast<uint16_t>(((value >> 10) & 0x7FF) * 16);
        BindPalette(palette);
        return;
    }
    if (id == 0x66) {
        Extension(GX_AURORA_INVALIDATE_TEX_ALL);
        return;
    }
    if ((id & 0xFC) == 0x98 || (id & 0xFC) == 0xB8) {
        auto& palette = palettes[value & 1023];
        if (palette.slot < 0) {
            constexpr unsigned kAuroraPaletteSlots = 20;
            if (palette_slots == kAuroraPaletteSlots) {
                Reject("GX palette slot", value & 1023);
                return;
            }
            palette.slot = static_cast<int>(palette_slots++);
        }
        palette.format = (value >> 10) & 3;
        BindPalette(palette);
        value = (value & ~1023u) | static_cast<uint32_t>(palette.slot);
    }
    if (id == 0x52 && (value & (1u << 14)) == 0) {
        const uint32_t addr = (bp[0x4B] << 5) & 0x1FFFFFFFu;
        const auto* dest = Resolve(addr, 1); // Identity key, not CPU readback.
        if (dest == nullptr || tex_copy.width == 0 || tex_copy.height == 0) {
            Reject("EFB texture copy", addr);
            return;
        }
        Extension(GX_AURORA_LOAD_COPY_SRC, bp[0x49] & 1023, (bp[0x49] >> 10) & 1023,
                  (bp[0x4A] & 1023) + 1, ((bp[0x4A] >> 10) & 1023) + 1);
        Extension(GX_AURORA_LOAD_COPY_DST, tex_copy.width, tex_copy.height, tex_copy.format,
                  static_cast<uint8_t>(tex_copy.mipmap));
        Extension(GX_AURORA_LOAD_COPY_DEST, uint64_t{reinterpret_cast<uintptr_t>(dest)});
    }
    // Send resolved BP writes so a mask consumed by a filtered command never
    // leaks into a subsequent command in the downstream parser.
    const uint8_t resolved[]{packet[0], id, static_cast<uint8_t>(value >> 16),
                             static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
    const bool display_copy = id == 0x52 && (value & (1u << 14)) != 0;
    if (!display_copy || !preview_efb_output) {
        Submit(resolved);
    }
    if (display_copy) {
        copied_xfb = (bp[0x4B] << 5) & 0x1FFFFFFFu;
        copied_scene = efb_scene;
        efb_scene = DrawnScene::None;
    } else if ((id & 0xFC) == 0x94 || (id & 0xFC) == 0xB4) {
        const uint8_t group = id & 0x20;
        const uint8_t index = id & 3;
        const uint32_t addr = (value << 5) & 0x1FFFFFFFu;
        const size_t size = TextureBytes(bp[0x88 + group + index], bp[0x84 + group + index]);
        const auto* data = Resolve(addr, size);
        if (data == nullptr) {
            Reject("GX texture", addr);
        }
        Extension(GX_AURORA_LOAD_TEX_POINTER, static_cast<uint8_t>(index + (group ? 4 : 0)),
                  uint64_t{reinterpret_cast<uintptr_t>(data)});
    } else if (id == 0x45 || id == 0x48) {
        // Finish processing while the relevant guest buffers still belong to
        // this submission, before the guest PE interrupt releases them.
        aurora::gx::fifo::drain();
    }
}

} // namespace

bool StartAurora(const char* program, const char* cache_dir, bool preview_efb) {
    preview_efb_output = preview_efb;
    const AuroraConfig config{
        .appName = "SportsCompiled",
        .userPath = cache_dir,
        .cachePath = cache_dir,
        .desiredBackend = BACKEND_AUTO,
        .msaa = 1,
        .vsync = true,
        .allowCpuAdapter = true,
        .windowWidth = 640,
        .windowHeight = 480,
        .logLevel = LOG_WARNING,
    };
    char* argv[] = {const_cast<char*>(program), nullptr};
    const auto info = aurora_initialize(1, argv, &config);
    if (info.initializationStatus != AURORA_INITIALIZATION_SUCCESS) {
        std::fprintf(stderr, "[aurora] initialization failed: %s\n",
                     info.initializationError ? info.initializationError : "unknown error");
        return false;
    }
    if (preview_efb_output) {
        std::fputs("[aurora] EFB preview: display-copy filtering and clear are bypassed\n", stderr);
    }
    aurora_set_skip_unready_pipelines(false);
    frame_open = aurora_begin_frame();
    if (!frame_open) {
        StopAurora();
    }
    return frame_open;
}

void StopAurora() {
    aurora_shutdown();
    frame_open = false;
}

void SetAuroraTextureCopyDestination(uint32_t width, uint32_t height, uint32_t format, bool mipmap) {
    tex_copy = {width, height, format, mipmap};
}

void PrepareAuroraSceneDraw() {
    if (!frame_open || !recorded_scene) return;
    // The previous scene rendered without a host frame boundary. Submit it
    // before the next scene can exhaust staging. EFB and the latest XFB
    // stay available for the guest's eventual display copy and VI handoff.
    aurora_end_frame_without_present();
    if (aurora_wait_for_frame_worker_for(30'000'000)) {
        submitted_draws += aurora_get_stats()->drawCallCount;
    }
    bound_arrays.fill({});
    recorded_scene = false;
    frame_open = aurora_begin_frame();
}

void MarkAuroraSceneDraw(DrawnScene scene) {
    recorded_scene = true;
    efb_scene = scene;
}

void SubmitAuroraPacket(std::span<const uint8_t> packet, void* user) {
    if (!frame_open) {
        return;
    }
    const auto& gx = *static_cast<const hw::GxInterface*>(user);
    const auto opcode = packet[0] & 0xF8u;
    if (opcode == 0 || (opcode == 0x08 && (packet[1] & 0xF0) == 0xA0)) {
        return; // Filter NOPs and translate guest array bases at the point of use.
    }
    if (opcode == 0x48) {
        bound_arrays.fill({});
    }
    if (opcode == 0x60) {
        SubmitBp(packet);
        return;
    }
    if (opcode >= 0x20 && opcode <= 0x38) {
        const unsigned slot = 12 + (opcode - 0x20) / 8;
        const uint32_t word = ReadBe32(packet.data() + 1);
        const uint32_t size = (word >> 16) * (gx.CpReg(0xB0 + slot) & 255) +
                              (((word >> 12) & 15) + 1) * 4;
        if (!BindArray(gx, slot, size)) {
            return;
        }
    }
    if (opcode >= 0x80) {
        const auto spans = gx.IndexedArraySpans(packet);
        for (size_t i = 0; i < spans.size(); ++i) {
            if (spans[i] != 0 && !BindArray(gx, static_cast<unsigned>(i), spans[i])) {
                return;
            }
        }
    }
    Submit(packet);
}

Presentation PresentAuroraXfb(uint32_t current_xfb, bool output_enabled, uint32_t worker_timeout_us) {
    for (const auto* event = aurora_update(); event != nullptr && event->type != AURORA_NONE;
         ++event) {
        if (event->type == AURORA_EXIT) {
            return {.quit = true};
        }
    }
    if (!frame_open) return {.quit = true};
    if (copied_xfb == 0 || copied_xfb != (current_xfb & 0x1FFFFFFFu)) {
        return {};
    }
    AuroraPresentTiming before{}, after{};
    aurora_get_present_timing(&before);
    aurora::video::set_black(!output_enabled);
    aurora_end_frame();
    copied_xfb = 0;
    bound_arrays.fill({});
    const bool encoded = aurora_wait_for_frame_worker_for(worker_timeout_us);
    aurora_get_present_timing(&after);
    const uint32_t draws = encoded ? submitted_draws + aurora_get_stats()->drawCallCount : 0;
    submitted_draws = 0;
    recorded_scene = false;
    frame_open = aurora_begin_frame();
    return {.quit = !frame_open, .presented = encoded && after.totalPresentCount > before.totalPresentCount,
            .scene = copied_scene, .draw_calls = draws};
}

AuroraRemoteInput ReadAuroraRemoteInput(bool allow_tennis_swing) {
    static unsigned swing_frame = kSwingFrames;
    static bool was_swing_pressed = false;
    AuroraRemoteInput sample;
    const auto* window = aurora_get_window();
    if (window == nullptr || SDL_GetKeyboardFocus() != window) {
        swing_frame = kSwingFrames;
        was_swing_pressed = false;
        return sample;
    }

    // Keep D-pad directions in the Wii Remote's upright frame: the host
    // Right key sets WPAD_RIGHT, which selects the dialog button to its right.
    constexpr uint16_t a = 0x0800, b = 0x0400;
    constexpr struct { SDL_Scancode key; uint16_t buttons; } bindings[] = {
        {SDL_SCANCODE_LEFT, 0x0001},
        {SDL_SCANCODE_RIGHT, 0x0002},
        {SDL_SCANCODE_DOWN, 0x0004},
        {SDL_SCANCODE_UP, 0x0008},
        {SDL_SCANCODE_Z, a},
        {SDL_SCANCODE_X, b},
        {SDL_SCANCODE_RETURN, a | b},
    };
    const auto* keys = SDL_GetKeyboardState(nullptr);
    for (const auto& binding : bindings) {
        if (keys[binding.key]) {
            sample.buttons |= binding.buttons;
        }
    }
    float x = 0, y = 0;
    const uint32_t mouse_buttons = SDL_GetMouseState(nullptr, nullptr);
    if (aurora::gamepad::get_mouse_pointer(&x, &y)) {
        // Aurora coordinates increase right/down. The retail cursor moves
        // right as raw camera X falls, and down as raw camera Y rises,
        // matching the on-screen axes observed with two fixed mouse points.
        // Wii Sports sets the bottom bar height to -0.35. Retail KPAD
        // centers at (511.5, 383.5 - 512*0.35), with 512/3.125 pixels per unit.
        constexpr float radius = 512.f / 3.125f;
        sample.camera_x = static_cast<uint16_t>(std::lround(511.5f - radius * x));
        sample.camera_y = static_cast<uint16_t>(std::lround(383.5f - 512.f * 0.35f + radius * y));
        sample.pointing = true;
        if (mouse_buttons & SDL_BUTTON_LMASK) {
            sample.buttons |= a;
        }
    }

    // Trigger once on the press; holding the control does not retrigger.
    const bool swing_pressed = keys[SDL_SCANCODE_SPACE] != 0 ||
                               (mouse_buttons & SDL_BUTTON_RMASK) != 0;
    if (!allow_tennis_swing) {
        swing_frame = kSwingFrames;
    } else if (swing_pressed && !was_swing_pressed && swing_frame == kSwingFrames) {
        swing_frame = 0;
    }
    was_swing_pressed = swing_pressed;
    if (swing_frame < kSwingFrames) {
        sample.accel = SwingAccel(swing_frame++);
    }
    return sample;
}

} // namespace sportscompiled::probe
