#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/gfx.h>
#include <dolphin/gx.h>

#include <SDL3/SDL.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <png.h>

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

extern "C" void aurora_end_frame_without_present();

// The pinned Aurora exports this entry point but does not publish a header
// declaration. It appends bytes unchanged, with no host GX state flush.
namespace aurora::gx::fifo {
void write_raw_draw_data(const uint8_t* data, uint32_t length);
}
namespace aurora::video {
void set_black(bool black) noexcept;
}

namespace {
constexpr unsigned kWidth = 640;
constexpr unsigned kHeight = 480;
using Rgb = std::array<uint8_t, 3>;

void be32(std::vector<uint8_t>& bytes, uint32_t value) {
    for (unsigned shift : {24, 16, 8, 0}) {
        bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
}

void bp(std::vector<uint8_t>& bytes, uint8_t reg, uint32_t value) {
    bytes.push_back(0x61);  // Load BP register: address and 24-bit payload.
    be32(bytes, static_cast<uint32_t>(reg) << 24 | value);
}

void triangle(std::vector<uint8_t>& bytes, Rgb color) {
    bytes.insert(bytes.end(), {0x90, 0x00, 0x03});  // GX_TRIANGLES, VAT 0, three vertices.
    constexpr float positions[][2] = {{-0.8f, -0.75f}, {0.8f, -0.75f}, {0.0f, 0.8f}};
    for (const auto& position : positions) {
        be32(bytes, std::bit_cast<uint32_t>(position[0]));
        be32(bytes, std::bit_cast<uint32_t>(position[1]));
        be32(bytes, 0);  // Z = 0.0f
        bytes.insert(bytes.end(), color.begin(), color.end());
        bytes.push_back(255);
    }
}

std::vector<uint8_t> copy_then_draw_stream() {
    std::vector<uint8_t> bytes;
    bp(bytes, 0x49, 0);                                     // Source starts at (0, 0).
    bp(bytes, 0x4a, ((kHeight - 1) << 10) | (kWidth - 1));  // Source extent minus one.
    bp(bytes, 0x4d, kWidth * 2 / 32);                       // Destination stride, 32-byte units.
    bp(bytes, 0x4e, 256);                                   // Unity vertical scale, 8 fractional bits.
    bp(bytes, 0x52, (1 << 14) | (1 << 11));                 // Copy to XFB, then clear the EFB.
    // The second draw must not reach the window. Without the XFB copy,
    // Aurora's EFB presentation fallback would show the green triangle.
    triangle(bytes, {24, 230, 46});
    return bytes;
}

void setup_gx() {
    GXInit(nullptr, 0);
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, GX_DIRECT);
    GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

    const float projection[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1, 0}, {0, 0, 0, 1}};
    GXSetProjection(projection, GX_ORTHOGRAPHIC);
    GXSetViewport(0, 0, kWidth, kHeight, 0, 1);
    GXSetScissor(0, 0, kWidth, kHeight);
    GXSetCullMode(GX_CULL_NONE);
    GXSetNumChans(1);
    GXSetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHT_NULL, GX_DF_NONE, GX_AF_NONE);
    GXSetNumTexGens(0);
    GXSetNumTevStages(1);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
    GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    GXSetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GXSetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
    GXSetColorUpdate(GX_TRUE);
    GXSetCopyClear({16, 28, 54, 255}, GX_MAX_Z24);
    GXFlush();
}

uint8_t channel(unsigned long pixel, unsigned long mask) {
    if (mask == 0) {
        return 0;
    }
    const int shift = std::countr_zero(mask);
    return static_cast<uint8_t>(((pixel & mask) >> shift) * 255 / (mask >> shift));
}

Rgb rgb_at(XImage& image, int x, int y) {
    const auto pixel = XGetPixel(&image, x, y);
    return {channel(pixel, image.red_mask), channel(pixel, image.green_mask), channel(pixel, image.blue_mask)};
}

void destroy_image(XImage* image) { XDestroyImage(image); }
using Image = std::unique_ptr<XImage, decltype(&destroy_image)>;

Image capture_window(Display* display, Window window) {
    XWindowAttributes attrs{};
    if (!XGetWindowAttributes(display, window, &attrs) || attrs.map_state != IsViewable
        || attrs.width != kWidth || attrs.height != kHeight) {
        return {nullptr, destroy_image};
    }
    return {XGetImage(display, window, 0, 0, kWidth, kHeight, AllPlanes, ZPixmap), destroy_image};
}

bool matches_fixture(XImage& image) {
    const auto [r, g, b] = rgb_at(image, image.width / 2, image.height / 2);
    const auto corner = rgb_at(image, image.width / 16, image.height / 16);
    return r > 180 && g < 95 && b < 95 && corner[0] < 100;
}

bool write_screenshot(XImage& image, const std::string& path) {
    std::vector<uint8_t> pixels;
    pixels.reserve(static_cast<size_t>(image.width) * image.height * 3);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const auto rgb = rgb_at(image, x, y);
            pixels.insert(pixels.end(), rgb.begin(), rgb.end());
        }
    }
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = image.width;
    png.height = image.height;
    png.format = PNG_FORMAT_RGB;
    const bool success = png_image_write_to_file(&png, path.c_str(), false, pixels.data(), 0, nullptr);
    if (!success) {
        std::fprintf(stderr, "PNG write failed: %s\n", png.message);
    }
    png_image_free(&png);
    return success;
}

struct AuroraSession {
    ~AuroraSession() { aurora_shutdown(); }
};

int run(int argc, char** argv, const std::filesystem::path& output) {
    const auto cache = (output / "cache").string();
    const auto user = output.string();
    AuroraConfig config{};
    config.appName = "SportsCompiled | synthetic GX smoke";
    config.userPath = user.c_str();
    config.cachePath = cache.c_str();
    config.desiredBackend = BACKEND_VULKAN;
    config.vsync = true;
    config.allowCpuAdapter = true;  // Mesa's software Vulkan is sufficient under Xvfb.
    config.disableCopyFilter = true;
    config.windowWidth = kWidth;
    config.windowHeight = kHeight;
    const auto info = aurora_initialize(argc, argv, &config);
    if (info.initializationStatus != AURORA_INITIALIZATION_SUCCESS) {
        std::fprintf(stderr, "Aurora initialization failed: %s\n",
                     info.initializationError ? info.initializationError : "unknown error");
        return 1;
    }
    const AuroraSession session;
    if (info.backend != BACKEND_VULKAN || !info.window) {
        std::fputs("Smoke requires Aurora's Vulkan backend and a real window.\n", stderr);
        return 1;
    }

    const auto props = SDL_GetWindowProperties(info.window);
    const auto window = static_cast<Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    const std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
    if (!window || !display) {
        std::fputs("Smoke requires an X11 SDL window; set SDL_VIDEODRIVER=x11 and use an X server.\n", stderr);
        return 1;
    }

    std::vector<uint8_t> first;
    triangle(first, {240, 40, 32});
    const auto second = copy_then_draw_stream();
    bool configured = false;
    bool copy_frame = false;
    // A cold software Vulkan pipeline can take several seconds under QEMU.
    const auto deadline = SDL_GetTicks() + 60'000;
    Image last_image{nullptr, destroy_image};
    while (SDL_GetTicks() < deadline) {
        for (auto event = aurora_update(); event && event->type != AURORA_NONE; ++event) {
            if (event->type == AURORA_EXIT) {
                std::fputs("Window closed before the fixture was verified.\n", stderr);
                return 1;
            }
        }
        if (!aurora_begin_frame()) {
            SDL_Delay(10);
            continue;
        }
        if (!configured) {
            setup_gx();
            AuroraSetDrawsBlocking(true);
            configured = true;
        }
        // The guest can draw in one host frame, then copy that EFB at the
        // beginning of the next. Host frame start must not erase the triangle.
        const auto& bytes = copy_frame ? second : first;
        aurora::gx::fifo::write_raw_draw_data(bytes.data(), static_cast<uint32_t>(bytes.size()));
        aurora::video::set_black(!copy_frame);  // Only the copied frame can show red.
        AuroraPresentTiming before{};
        aurora_get_present_timing(&before);
        aurora_end_frame_without_present();
        if (!aurora_wait_for_frame_worker_for(30'000'000)) {
            std::fputs("Aurora render worker did not finish in time.\n", stderr);
            return 1;
        }

        AuroraPresentTiming timing{};
        aurora_get_present_timing(&timing);
        const auto draws = aurora_get_stats()->drawCallCount;
        if (timing.totalPresentCount != before.totalPresentCount) {
            std::fputs("An unselected frame reached the window.\n", stderr);
            return 1;
        }
        if (copy_frame) {
            // VI selects the red XFB one host frame after its copy. By now
            // the EFB contains the green triangle.
            if (!aurora_begin_frame()) return 1;
            aurora_end_frame();
            if (!aurora_wait_for_frame_worker_for(30'000'000)) return 1;
            aurora_get_present_timing(&timing);
        }
        if (copy_frame && draws > 0 && timing.totalPresentCount > before.totalPresentCount) {
            last_image = capture_window(display.get(), window);
            if (last_image && matches_fixture(*last_image)) {
                const auto screenshot = (output / "aurora-smoke.png").string();
                if (!write_screenshot(*last_image, screenshot)) {
                    return 1;
                }
                std::printf("Aurora GX smoke passed: %u GX draws, frames presented %llu; %s\n", draws,
                            static_cast<unsigned long long>(timing.totalPresentCount), screenshot.c_str());
                return 0;
            }
        }
        copy_frame = !copy_frame;
    }
    if (last_image) {
        const auto [r, g, b] = rgb_at(*last_image, last_image->width / 2, last_image->height / 2);
        std::fprintf(stderr, "Last window center: RGB(%u, %u, %u)\n", unsigned(r), unsigned(g), unsigned(b));
    }
    std::fputs("Did not observe the expected XFB result in the X11 window.\n", stderr);
    return 1;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "Usage: %s <artifact-directory>\n", argv[0]);
        return 2;
    }
    const std::filesystem::path output(argv[1]);
    std::error_code error;
    std::filesystem::create_directories(output / "cache", error);
    if (error) {
        std::fprintf(stderr, "Cannot create artifact directory: %s\n", error.message().c_str());
        return 2;
    }
    return run(argc, argv, output);
}
