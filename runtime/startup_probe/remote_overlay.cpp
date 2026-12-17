#include "startup_probe/aurora_bridge.h"

#include <aurora/imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unistd.h>

namespace sportscompiled::probe {

void InitializeRemoteOverlay() {
    for (const char* font : {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                             "/usr/share/fonts/truetype/liberation2/LiberationSans-Bold.ttf"}) {
        if (::access(font, R_OK) == 0 && ImGui::GetIO().Fonts->AddFontFromFileTTF(font, 40)) break;
    }
}

void DrawRemoteWait(unsigned missing, unsigned count, bool paused, bool nunchuk) {
    auto* draw = ImGui::GetForegroundDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = std::min(display.x / 640.f, display.y / 480.f);
    if (scale <= 0) return;
    auto at = [=](float x, float y) {
        return ImVec2{display.x / 2 + scale * (x - 320), display.y / 2 + scale * (y - 240)};
    };
    constexpr auto white = IM_COL32(249, 252, 255, 255);
    constexpr auto dim = IM_COL32(158, 187, 211, 255);
    constexpr auto blue = IM_COL32(95, 203, 255, 255);
    constexpr auto green = IM_COL32(119, 235, 193, 255);
    auto text = [&](float x, float y, float height, ImU32 color, const char* label) {
        const float px = scale * height;
        auto* font = ImGui::GetFont();
        auto p = at(x, y);
        p.x = std::round(p.x - font->CalcTextSizeA(px, 4096, 0, label).x / 2);
        p.y = std::round(p.y - px / 2);
        draw->AddText(font, px, p, color, label);
    };
    draw->AddRectFilled({0, 0}, display, IM_COL32(12, 34, 55, 255));
    text(320, 67, 16, blue, paused ? "GAME PAUSED" : "SPORTSCOMPILED");
    text(320, 108, 32, white, count == 1 ? "Connect your Wii Remote" : "Connect your Wii Remotes");
    for (unsigned i = 0; i < count; ++i) {
        const auto x = 320.f + 134.f * (float(i) - (count - 1) * .5f);
        const bool waiting = missing & (1u << i);
        draw->AddRectFilled(at(x - 60, 160), at(x + 60, 306), IM_COL32(24, 54, 83, 255), 12 * scale);
        char label[16];
        std::snprintf(label, sizeof(label), "Player %u", i + 1);
        text(x, 194, 19, white, label);
        for (unsigned j = 0; j < 4; ++j) {
            float left = x - 33 + j * 18.f;
            draw->AddRectFilled(at(left, 226), at(left + 12, 238),
                                i == j ? blue : IM_COL32(63, 93, 119, 255), scale);
        }
        text(x, 272, 16, waiting ? dim : green, waiting ? "Waiting" : "Ready");
    }
    text(320, 360, 18, white, nunchuk ? "Plug in a Nunchuk and wake each remote."
                                      : "Wake the paired remotes, then release the buttons.");
    text(320, 394, 16, dim, paused ? "Play resumes when everyone is ready."
                                 : "Point at the powered sensor bar to use the menus.");
}

} // namespace sportscompiled::probe
