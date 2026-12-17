#pragma once

#include "hw/gx_interface.h"
#include "startup_probe/remote_motion.h"

namespace sportscompiled::probe {

bool StartAurora(const char* program, const char* cache_dir, bool preview_efb, bool fullscreen, bool uncapped,
                 void (*initialize_overlay)() = nullptr);
void StopAurora();
void InitializeRemoteOverlay();
void DrawRemoteWait(unsigned missing, unsigned count, bool paused, bool nunchuk);

// Receives complete guest GX packets, with CALL_DL already expanded.
void SubmitAuroraPacket(std::span<const uint8_t> packet, void* gx);
bool SubmitAuroraGeometry(std::span<const uint8_t> commands, const hw::GxInterface::ArraySpans& spans,
                          void* gx);
void SetAuroraTextureCopyDestination(uint32_t width, uint32_t height, uint32_t format, bool mipmap);
enum class DrawnScene {
    None, Title, SportsMenu, PlayerSelect, Tennis, TennisMatch, Baseball, BaseballHit, Bowling, BowlingRoll,
    Golf, GolfShot, Boxing, BoxingHit,
    Skipped, Hidden,
};
void PrepareAuroraSceneDraw();
void MarkAuroraSceneDraw(DrawnScene scene);

struct Presentation {
    bool quit = false;
    bool submitted = false;
    bool presented = false;
    bool output_enabled = false;
    uint32_t xfb = 0;
    DrawnScene scene = DrawnScene::None;
    uint32_t draw_calls = 0;
    uint64_t storage_bytes = 0;
    uint64_t uniform_bytes = 0;
    uint32_t game_frame = 0;
    double draw_ms = 0;
    uint64_t submitted_at_ns = 0;
    uint64_t presented_at_ns = 0;
    double surface_ms = 0;
};

// Submit only the display copy committed by VI. The result describes the
// preceding submission, once the renderer confirms that it was presented.
using DrawOverlay = void (*)();
Presentation PresentAuroraXfb(uint32_t current_xfb, bool output_enabled, uint32_t worker_timeout_us,
                              uint32_t game_frame, double draw_ms, DrawOverlay overlay = nullptr);
// Present a host-only screen before entering the guest.
bool PresentAuroraLobby(DrawOverlay draw);

struct AuroraRemoteInput {
    uint16_t buttons = 0;
    uint16_t camera_x = 0;
    uint16_t camera_y = 0;
    bool pointing = false;
    RemoteAccel accel = kRestAccel;
};

// Read the focused Aurora window after its SDL event pump.
AuroraRemoteInput ReadAuroraRemoteInput(bool allow_tennis_swing, bool bar_above);

} // namespace sportscompiled::probe
