#pragma once

#include "hw/gx_interface.h"
#include "startup_probe/remote_motion.h"

namespace sportscompiled::probe {

bool StartAurora(const char* program, const char* cache_dir, bool preview_efb);
void StopAurora();

// Receives complete guest GX packets, with CALL_DL already expanded.
void SubmitAuroraPacket(std::span<const uint8_t> packet, void* gx);
void SetAuroraTextureCopyDestination(uint32_t width, uint32_t height, uint32_t format, bool mipmap);
enum class DrawnScene { None, Title, SportsMenu, PlayerSelect, Tennis, TennisMatch, BowlingRoll };
void PrepareAuroraSceneDraw();
void MarkAuroraSceneDraw(DrawnScene scene);

struct Presentation {
    bool quit = false;
    bool presented = false;
    DrawnScene scene = DrawnScene::None;
    uint32_t draw_calls = 0;
};

// Aurora holds one display-copy texture. Present only once VI has committed
// the corresponding guest XFB, never merely because the guest issued a draw.
Presentation PresentAuroraXfb(uint32_t current_xfb, bool output_enabled, uint32_t worker_timeout_us);

struct AuroraRemoteInput {
    uint16_t buttons = 0;
    uint16_t camera_x = 0;
    uint16_t camera_y = 0;
    bool pointing = false;
    RemoteAccel accel = kRestAccel;
};

// Read the focused Aurora window after its SDL event pump.
AuroraRemoteInput ReadAuroraRemoteInput(bool allow_tennis_swing);

} // namespace sportscompiled::probe
