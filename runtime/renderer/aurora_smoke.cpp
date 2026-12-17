#include <aurora/aurora.h>
#include "backend.h"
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
enum class Input { Direct, Indexed, Lit };

void be32(std::vector<uint8_t>& bytes, uint32_t value) {
    for (unsigned shift : {24, 16, 8, 0}) {
        bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
}

void bp(std::vector<uint8_t>& bytes, uint8_t reg, uint32_t value) {
    bytes.push_back(0x61);  // Load BP register: address and 24-bit payload.
    be32(bytes, static_cast<uint32_t>(reg) << 24 | value);
}

constexpr float kPositions[][2] = {{-0.8f, -0.75f}, {0.8f, -0.75f}, {0.0f, 0.8f}};
// 546 * 15 = 8190. The first float crosses both a word boundary and
// the 8192-byte row boundary of the OpenGL ES attribute texture.
constexpr unsigned kFirstPosition = 546, kStride = 15;
constexpr unsigned kLitPosition = 1365; // 1365 * 6 also starts at 8190.

void append_position(std::vector<uint8_t>& bytes, unsigned index) {
    be32(bytes, std::bit_cast<uint32_t>(kPositions[index][0]));
    be32(bytes, std::bit_cast<uint32_t>(kPositions[index][1]));
    be32(bytes, 0);
}

void triangle(std::vector<uint8_t>& bytes, Rgb color, Input input, uint8_t matrix) {
    bytes.insert(bytes.end(), {0x90, 0x00, 0x03});  // GX_TRIANGLES, VAT 0, three vertices.
    for (unsigned i = 0; i < 3; ++i) {
        if (input == Input::Lit) {
            // Eight-byte stream with a big-endian index across two words.
            // Three matrix bytes precede the position, then an indexed
            // normal and a white RGB565 material. Only the lights differ.
            bytes.insert(bytes.end(), {matrix, 0, 0, uint8_t((kLitPosition + i) >> 8),
                                       uint8_t(kLitPosition + i), 0, 255, 255});
            continue;
        }
        if (input == Input::Indexed) {
            bytes.push_back(matrix);
            bytes.push_back((kFirstPosition + i) >> 8);
            bytes.push_back((kFirstPosition + i) & 255);
        } else {
            append_position(bytes, i);
        }
        bytes.insert(bytes.end(), color.begin(), color.end());
        bytes.push_back(255);
    }
}

std::vector<uint8_t> copy_then_draw_stream(Input input) {
    std::vector<uint8_t> bytes;
    bp(bytes, 0x49, 0);                                     // Source starts at (0, 0).
    bp(bytes, 0x4a, ((kHeight - 1) << 10) | (kWidth - 1));  // Source extent minus one.
    bp(bytes, 0x4d, kWidth * 2 / 32);                       // Destination stride, 32-byte units.
    bp(bytes, 0x4e, 256);                                   // Unity vertical scale, 8 fractional bits.
    bp(bytes, 0x52, (1 << 14) | (1 << 11));                 // Copy to XFB, then clear the EFB.
    // The second draw must not reach the window. Without the XFB copy,
    // Aurora's EFB presentation fallback would show the green triangle.
    triangle(bytes, {24, 230, 46}, input, GX_PNMTX5);
    return bytes;
}

void setup_lights() {
    GXSetVtxDesc(GX_VA_TEX1MTXIDX, GX_DIRECT);
    GXSetVtxDesc(GX_VA_TEX2MTXIDX, GX_DIRECT);
    GXSetVtxDesc(GX_VA_NRM, GX_INDEX8);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_S16, 14);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_NRM, GX_NRM_XYZ, GX_S16, 14);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGB, GX_RGB565, 0);
    static const auto positions = [] {
        std::vector<uint8_t> data(kLitPosition * 6, 0);
        for (const auto& xy : kPositions) {
            for (float value : {xy[0], xy[1], 0.f}) {
                const auto raw = static_cast<uint16_t>(static_cast<int16_t>(value * 16384));
                data.push_back(raw >> 8);
                data.push_back(raw & 255);
            }
        }
        return data;
    }();
    static constexpr uint8_t normal[]{0, 0, 0, 0, 0x40, 0};
    GXSetArray(GX_VA_POS, positions.data(), positions.size(), 6, false);
    GXSetArray(GX_VA_NRM, normal, sizeof(normal), 6, false);
    const auto light = [](GXLightID slot, GXColor color) {
        GXLightObj object{};
        GXInitLightPos(&object, 0, 0, 10000);
        GXInitLightColor(&object, color);
        GXLoadLightObjImm(&object, slot);
    };
    // Neither of the active pairs occupies consecutive slots. Light 0
    // makes an accidental lookup of the first GX light visible in green.
    light(GX_LIGHT0, {0, 255, 0, 255});
    // The 8-bit material product rounds low channels down by one.
    light(GX_LIGHT2, {207, 8, 0, 255});
    light(GX_LIGHT6, {0, 8, 207, 255});
    light(GX_LIGHT7, {33, 33, 33, 0});
    GXSetChanAmbColor(GX_COLOR0A0, {0, 0, 0, 0});
}

void setup_gx(Input input) {
    GXInit(nullptr, 0);
    GXClearVtxDesc();
    GXSetVtxDesc(GX_VA_POS, input == Input::Direct ? GX_DIRECT : GX_INDEX16);
    if (input != Input::Direct) GXSetVtxDesc(GX_VA_PNMTXIDX, GX_DIRECT);
    if (input == Input::Indexed) {
        static const auto positions = [] {
            std::vector<uint8_t> data(kFirstPosition * kStride, 0);
            for (unsigned i = 0; i < 3; ++i) {
                append_position(data, i);
                data.insert(data.end(), 3, 0);
            }
            return data;
        }();
        GXSetArray(GX_VA_POS, positions.data(), positions.size(), kStride, false);
    }
    GXSetVtxDesc(GX_VA_CLR0, GX_DIRECT);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GXSetVtxAttrFmt(GX_VTXFMT0, GX_VA_CLR0, GX_CLR_RGBA, GX_RGBA8, 0);

    const float projection[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1, 0}, {0, 0, 0, 1}};
    GXSetProjection(projection, GX_ORTHOGRAPHIC);
    // Slot zero puts the triangle offscreen. Use two nonconsecutive
    // matrices to test both changing the current slot and reading indices
    // from the vertex stream. Reusing the first matrix misses the red probe.
    const auto transform = [](unsigned slot, float x) {
        float matrix[3][4] = {{1, 0, 0, x}, {0, 1, 0, 0}, {0, 0, 1, 0}};
        GXLoadPosMtxImm(matrix, slot);
        GXLoadNrmMtxImm(matrix, slot);
    };
    transform(GX_PNMTX0, 4.f);
    transform(GX_PNMTX7, -.25f);
    transform(GX_PNMTX5, .25f);
    GXSetViewport(0, 0, kWidth, kHeight, 0, 1);
    GXSetScissor(0, 0, kWidth, kHeight);
    GXSetCullMode(GX_CULL_NONE);
    GXSetNumChans(1);
    GXSetChanCtrl(GX_COLOR0A0, GX_DISABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHT_NULL, GX_DF_NONE, GX_AF_NONE);
    if (input == Input::Lit) setup_lights();
    GXSetNumTexGens(0);
    GXSetNumTevStages(2);
    GXSetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR0A0);
    // Write RGB to register 2 and alpha to PREV. The next stage scales
    // RGB by the untouched A2, as in the Tennis player material. Losing
    // the initial register alpha turns the expected red triangle black.
    GXSetTevColor(GX_TEVREG2, {0, 0, 0, 255});
    GXSetTevOp(GX_TEVSTAGE0, GX_PASSCLR);
    GXSetTevColorOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVREG2);
    GXSetTevOrder(GX_TEVSTAGE1, GX_TEXCOORD_NULL, GX_TEXMAP_NULL, GX_COLOR_NULL);
    GXSetTevColorIn(GX_TEVSTAGE1, GX_CC_ZERO, GX_CC_C2, GX_CC_A2, GX_CC_ZERO);
    GXSetTevAlphaIn(GX_TEVSTAGE1, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_APREV);
    GXSetTevColorOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
    GXSetTevAlphaOp(GX_TEVSTAGE1, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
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
    const auto matches = [](const Rgb& actual, const Rgb& expected) {
        for (unsigned c = 0; c < 3; ++c) {
            if (actual[c] + 5 < expected[c] || actual[c] > expected[c] + 5) return false;
        }
        return true;
    };
    return matches(rgb_at(image, image.width * 5 / 8, image.height / 2), {240, 40, 32}) &&
           matches(rgb_at(image, image.width * 3 / 8, image.height / 2), {32, 40, 240}) &&
           rgb_at(image, image.width / 16, image.height / 16)[0] < 100;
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

int run(int argc, char** argv, const std::filesystem::path& output, Input input) {
    const auto cache = (output / "cache").string();
    const auto user = output.string();
    AuroraConfig config{};
    config.appName = "SportsCompiled | synthetic GX smoke";
    config.userPath = user.c_str();
    config.cachePath = cache.c_str();
    const auto backend = sportscompiled::renderer::RequestedBackend();
    if (!backend) return 2;
    config.desiredBackend = *backend;
    config.vsync = true;
    config.allowCpuAdapter = true;  // Allow Mesa software rendering under Xvfb.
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
    if (!sportscompiled::renderer::CheckBackend(*backend, info.backend) || !info.window) return 1;

    const auto props = SDL_GetWindowProperties(info.window);
    const auto window = static_cast<Window>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    const std::unique_ptr<Display, decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr), XCloseDisplay);
    if (!window || !display) {
        std::fputs("Smoke requires an X11 SDL window; set SDL_VIDEODRIVER=x11 and use an X server.\n", stderr);
        return 1;
    }

    std::vector<uint8_t> first;
    std::vector<uint8_t> left;
    triangle(first, {240, 40, 32}, input, GX_PNMTX5);
    triangle(left, {32, 40, 240}, input, GX_PNMTX7);
    const auto second = copy_then_draw_stream(input);
    bool configured = false;
    bool copy_frame = false;
    // A cold software pipeline can take several seconds under QEMU.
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
            setup_gx(input);
            AuroraSetDrawsBlocking(true);
            configured = true;
        }
        // The guest can draw in one host frame, then copy that EFB at the
        // beginning of the next. Host frame start must not erase the triangle.
        if (!copy_frame) {
            // Separate draws force a nonzero base for the second vertex
            // stream. A stale offset repeats blue on the right half.
            if (input == Input::Direct) GXSetCurrentMtx(GX_PNMTX7);
            if (input == Input::Lit)
                GXSetChanCtrl(GX_COLOR0A0, GX_ENABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHT6 | GX_LIGHT7,
                              GX_DF_CLAMP, GX_AF_NONE);
            GXSetScissor(0, 0, kWidth / 2, kHeight);
            GXFlush();
            aurora::gx::fifo::write_raw_draw_data(left.data(), static_cast<uint32_t>(left.size()));
            if (input == Input::Direct) GXSetCurrentMtx(GX_PNMTX5);
            if (input == Input::Lit)
                GXSetChanCtrl(GX_COLOR0A0, GX_ENABLE, GX_SRC_REG, GX_SRC_VTX, GX_LIGHT2 | GX_LIGHT7,
                              GX_DF_CLAMP, GX_AF_NONE);
            GXSetScissor(kWidth / 2, 0, kWidth / 2, kHeight);
            GXFlush();
        }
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
        for (int x : {3, 5}) {
            const auto [r, g, b] = rgb_at(*last_image, last_image->width * x / 8, last_image->height / 2);
            std::fprintf(stderr, "Last window at %d/8: RGB(%u, %u, %u)\n", x, unsigned(r), unsigned(g), unsigned(b));
        }
    }
    std::fputs("Did not observe the expected XFB result in the X11 window.\n", stderr);
    return 1;
}
}  // namespace

int main(int argc, char** argv) {
    Input input = Input::Direct;
    if (argc == 3 && std::string_view(argv[2]) == "--indexed") input = Input::Indexed;
    else if (argc == 3 && std::string_view(argv[2]) == "--lit") input = Input::Lit;
    else if (argc != 2) {
        std::fprintf(stderr, "Usage: %s <artifact-directory> [--indexed|--lit]\n", argv[0]);
        return 2;
    }
    const std::filesystem::path output(argv[1]);
    std::error_code error;
    std::filesystem::create_directories(output / "cache", error);
    if (error) {
        std::fprintf(stderr, "Cannot create artifact directory: %s\n", error.message().c_str());
        return 2;
    }
    return run(argc, argv, output, input);
}
