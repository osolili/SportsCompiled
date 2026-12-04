#pragma once

#include <cstddef>
#include <cstdint>

namespace sportscompiled::hw {

// Synchronous, dry stereo mixer for the Wii Sports USA Rev 1 AX DSP ABI.
// One command list advances the guest PBs and produces 96 frames at 32 kHz.
// No host audio device, game assets, or DSP ROM coefficients are required.
// Supports PCM8/16 and DSP ADPCM, main L/R plus their studio depop ramps, and
// bypass/linear SRC (up to 8x; four-tap SRC selectors use linear interpolation).
// Writes signed big-endian right then left to the guest AI DMA buffer. No
// surround, aux effects/returns, compressor, ITD, voice filters, or Wii Remote audio.
class AxMixer {
public:
    static constexpr uint16_t kCommandListBytes = 128;
    static constexpr std::size_t kFrameSamples = 96;
    static constexpr std::size_t kOutputBytes = kFrameSamples * 4;

    struct RamCallbacks {
        // Addresses are physical MEM1/MEM2. Transfer the entire span, or
        // return false. Write spans are valid only until the callback returns.
        bool (*read)(uint32_t, uint8_t*, std::size_t, void*) = nullptr;
        bool (*write)(uint32_t, const uint8_t*, std::size_t, void*) = nullptr;
        void* user_data = nullptr;
    };

    explicit AxMixer(RamCallbacks ram) noexcept : ram_(ram) {}

    // Returns false if the list is malformed or guest RAM access fails.
    // Validated lists can partially update RAM if a later callback fails.
    [[nodiscard]] bool Process(uint32_t address, uint16_t byte_count) noexcept;
    static void CommandListCallback(uint32_t address, uint16_t byte_count,
                                    void* mixer) noexcept;

private:
    RamCallbacks ram_;
};

} // namespace sportscompiled::hw
