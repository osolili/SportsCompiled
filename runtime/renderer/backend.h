#pragma once

#include <aurora/aurora.h>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string_view>

namespace sportscompiled::renderer {

// Mesa 25.0.7 V3DV lacks the dynamic descriptor array indexing required
// by the pinned Dawn library on both boards. Prefer hardware OpenGL ES.
inline bool IsPi4Or5() {
    auto* file = std::fopen("/proc/device-tree/model", "rb");
    if (!file) return false;
    char model[128]{};
    const auto n = std::fread(model, 1, sizeof(model), file);
    std::fclose(file);
    const std::string_view board{model, n};
    return board.starts_with("Raspberry Pi 4") || board.starts_with("Raspberry Pi 5") ||
           board.starts_with("Raspberry Pi Compute Module 4") ||
           board.starts_with("Raspberry Pi Compute Module 5");
}

inline std::optional<AuroraBackend> RequestedBackend() {
    const char* env = std::getenv("SPORTS_GPU");
    if (!env && IsPi4Or5()) return BACKEND_OPENGLES;
    const std::string_view name = env ? env : "auto";
    if (name.empty() || name == "auto") return BACKEND_AUTO;
    if (name == "vulkan") return BACKEND_VULKAN;
    if (name == "gles") return BACKEND_OPENGLES;
    std::fputs("SPORTS_GPU expects auto, vulkan or gles.\n", stderr);
    return {};
}

inline bool CheckBackend(AuroraBackend requested, AuroraBackend active) {
    if (active != BACKEND_VULKAN && active != BACKEND_OPENGLES) {
        std::fputs("No usable renderer. Check your Vulkan or OpenGL ES driver.\n", stderr);
        return false;
    }
    if (requested != BACKEND_AUTO && requested != active) {
        std::fputs("Could not use the requested graphics driver. Try SPORTS_GPU=auto.\n", stderr);
        return false;
    }
    return true;
}

} // namespace sportscompiled::renderer
