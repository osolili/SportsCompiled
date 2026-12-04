#include "hw/ax_mixer.h"

#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstring>

namespace {

using sportscompiled::hw::AxMixer;
constexpr uint32_t kList = 0x100;
constexpr uint32_t kStudio = 0x200;
constexpr uint32_t kVoices = 0x400;
constexpr uint32_t kOutput = 0x1000;
constexpr uint32_t kAudio = 0x1800;
constexpr uint32_t kMem2 = 0x10000000;
constexpr uint32_t kVoice2 = kVoices + 0x140;

struct FakeRam {
    std::array<uint8_t, 0x3000> mem1{};
    std::array<uint8_t, 0x1000> mem2{};
    unsigned reads = 0;
    unsigned writes = 0;

    uint8_t* Data(uint32_t address, size_t length) {
        if (address <= mem1.size() && length <= mem1.size() - address)
            return mem1.data() + address;
        if (address >= kMem2 && address - kMem2 <= mem2.size() &&
            length <= mem2.size() - (address - kMem2))
            return mem2.data() + (address - kMem2);
        return nullptr;
    }

    void Put16(uint32_t address, uint16_t value) {
        auto* p = Data(address, 2);
        assert(p);
        p[0] = static_cast<uint8_t>(value >> 8);
        p[1] = static_cast<uint8_t>(value);
    }

    void Put32(uint32_t address, uint32_t value) {
        Put16(address, static_cast<uint16_t>(value >> 16));
        Put16(address + 2, static_cast<uint16_t>(value));
    }

    uint16_t Get16(uint32_t address) {
        const auto* p = Data(address, 2);
        assert(p);
        return static_cast<uint16_t>((uint16_t{p[0]} << 8) | p[1]);
    }

    uint32_t Get32(uint32_t address) {
        return (uint32_t{Get16(address)} << 16) | Get16(address + 2);
    }

    int16_t Output(unsigned index, bool right = false) {
        return std::bit_cast<int16_t>(Get16(kOutput + index * 4 + (right ? 0 : 2)));
    }

    AxMixer MakeMixer() {
        return AxMixer({
            [](uint32_t address, uint8_t* output, size_t length, void* opaque) {
                auto& ram = *static_cast<FakeRam*>(opaque);
                ++ram.reads;
                const auto* data = ram.Data(address, length);
                if (!data)
                    return false;
                std::memcpy(output, data, length);
                return true;
            },
            [](uint32_t address, const uint8_t* input, size_t length, void* opaque) {
                auto& ram = *static_cast<FakeRam*>(opaque);
                ++ram.writes;
                auto* data = ram.Data(address, length);
                if (!data)
                    return false;
                std::memcpy(data, input, length);
                return true;
            },
            this,
        });
    }
};

void MakeList(FakeRam& ram, uint16_t master = 0x8000, uint32_t pb = kVoices) {
    // Same command sequence as the retail title: SETUP, ADD_TO_LR, PROCESS,
    // AUX A, COMPRESSOR, WM_OUTPUT, OUTPUT, END. No game data.
    const uint16_t commands[] = {
        0, 0x8000, kStudio,
        1, 0x8000, 0x600,
        4, static_cast<uint16_t>(pb >> 16), static_cast<uint16_t>(pb),
        5, 0x8000, 0x8000, 0x900, 0x8000, 0x900,
        10, 32768, 10, 0x8000, 0x800,
        13, 0, 0, 0, 0, 0, 0, 0, 0,
        11, master, 0x8000, 0x600, 0xc000, kOutput,
        14,
    };
    for (unsigned i = 0; i < std::size(commands); ++i)
        ram.Put16(kList + i * 2, commands[i]);
}

void MakeVoice(FakeRam& ram, uint32_t pb, uint16_t format, uint32_t current, uint32_t end) {
    ram.Put16(pb + 0x08, 2);      // No SRC.
    ram.Put32(pb + 0x0c, 1);      // Main left.
    ram.Put16(pb + 0x10, 1);      // Running.
    ram.Put16(pb + 0x14, 0x8000); // Full channel and envelope volume.
    ram.Put16(pb + 0x6a, 0x8000);
    ram.Put16(pb + 0x70, format);
    ram.Put32(pb + 0x76, end);
    ram.Put32(pb + 0x7a, current);
    ram.Put16(pb + 0x9e, format == 10 ? 0x0800 : 0x0100);
}

void TestTitleShapePcm16Streaming() {
    FakeRam ram;
    auto mixer = ram.MakeMixer();
    MakeList(ram, 0x8000, 0x80000000u | kVoices);
    MakeVoice(ram, kVoices, 10, kAudio / 2, kAudio / 2 + 255);
    MakeVoice(ram, kVoice2, 10, kMem2 / 2, kMem2 / 2 + 255);
    ram.Put32(kVoices, 0x80000000u | kVoice2);
    ram.Put32(kVoice2 + 0x0c, 2);
    ram.Put16(kVoice2 + 0x18, 0x8000);
    for (auto pb : {kVoices, kVoice2}) {
        ram.Put16(pb + 0x08, 0);
        ram.Put16(pb + 0x12, 1); // Stream.
        ram.Put16(pb + 0x6e, 1);
        ram.Put32(pb + 0xa6, 0x00010000);
        ram.Put32(pb + 0x72, ram.Get32(pb + 0x7a));
    }
    for (int i = 0; i < 256; ++i) {
        ram.Put16(kAudio + i * 2, static_cast<uint16_t>(1000 + 6 * i));
        ram.Put16(kMem2 + i * 2, static_cast<uint16_t>(-1000 + 4 * i));
    }

    AxMixer::CommandListCallback(kList, AxMixer::kCommandListBytes, &mixer);
    assert(ram.Get32(kVoices + 0x7a) == kAudio / 2 + 96);
    assert(ram.Get32(kVoice2 + 0x7a) == kMem2 / 2 + 96);
    assert(ram.Get16(kVoices + 0xb2) == 1570);
    assert(ram.Output(0) == 0 && ram.Output(1) == 0);
    // Raw DMA words are right then left; the first two samples are SRC history.
    assert(ram.Get32(kOutput + 8) == 0xfc1803e8u);
    assert(ram.Output(95) == 1558 && ram.Output(95, true) == -628);

    assert(mixer.Process(0xc0000000u | kList, AxMixer::kCommandListBytes));
    assert(ram.Output(0) == 1564 && ram.Output(0, true) == -624);
    assert(ram.Output(95) == 2134 && ram.Output(95, true) == -244);
    assert(ram.Get32(kVoices + 0x7a) == kAudio / 2 + 192);
    assert(ram.Get32(kVoice2 + 0x7a) == kMem2 / 2 + 192);

    assert(mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.Get32(kVoices + 0x7a) == kAudio / 2 + 32);
    assert(ram.Get32(kVoice2 + 0x7a) == kMem2 / 2 + 32);
    assert(ram.Output(65) == 2530 && ram.Output(66) == 1000);
    assert(ram.Get16(kVoices + 0x52) == 1174);
    assert(ram.Get16(kVoice2 + 0x5a) == static_cast<uint16_t>(-884));
}

void TestPcm8StopAndStudioRamp() {
    FakeRam ram;
    auto mixer = ram.MakeMixer();
    MakeList(ram, 0x4000);
    MakeVoice(ram, kVoices, 25, kAudio, kAudio + 1);
    ram.Put32(kVoices + 0x72, 0x1300); // Guest zero-buffer address on stop.
    *ram.Data(kAudio, 1) = 0x80;
    *ram.Data(kAudio + 1, 1) = 0x7f;
    ram.Put32(kStudio + 6, 1000);
    ram.Put16(kStudio + 10, static_cast<uint16_t>(-10));
    assert(mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.Output(0) == -16384 && ram.Output(0, true) == 500);
    assert(ram.Output(1) == 16256 && ram.Output(1, true) == 495);
    assert(ram.Output(2) == 0 && ram.Output(95, true) == 25);
    assert(ram.Get16(kVoices + 0x10) == 0);
    assert(ram.Get32(kVoices + 0x7a) == 0x1300);
}

void TestAdpcmHeaderAndLoopContext() {
    FakeRam ram;
    auto mixer = ram.MakeMixer();
    MakeList(ram);
    MakeVoice(ram, kVoices, 0, kAudio * 2 + 15, kAudio * 2 + 18);
    ram.Put16(kVoices + 0x6e, 1);
    ram.Put32(kVoices + 0x72, kAudio * 2 + 15);
    ram.Put16(kVoices + 0x82, 2048); // Predictor #1 uses yn1, no yn2.
    ram.Put16(kVoices + 0xb4, 0x10); // Loop predictor #1, scale 1.
    ram.Put16(kVoices + 0xb6, 100);
    *ram.Data(kAudio + 7, 1) = 0x51; // Last nibble of first block: +1.
    *ram.Data(kAudio + 8, 1) = 0x12; // Next block: predictor #1, scale 4.
    *ram.Data(kAudio + 9, 1) = 0xe0; // First nibble: -2.
    assert(mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.Output(0) == 1 && ram.Output(1) == -7);
    assert(ram.Output(2) == 101 && ram.Output(3) == 93);
    assert(ram.Output(94) == 101 && ram.Output(95) == 93);
    assert(ram.Get16(kVoices + 0xa0) == 0x10 && ram.Get16(kVoices + 0xa2) == 100);
    assert(ram.Get32(kVoices + 0x7a) == kAudio * 2 + 15);
}

void TestFractionalSrcAndVolumes() {
    FakeRam ram;
    auto mixer = ram.MakeMixer();
    MakeList(ram);
    MakeVoice(ram, kVoices, 10, kAudio / 2, kAudio / 2 + 200);
    ram.Put16(kVoices + 0x08, 1);
    ram.Put32(kVoices + 0xa6, 0x00008001);
    for (int i = 0; i < 4; ++i)
        ram.Put16(kVoices + 0xac + i * 2, static_cast<uint16_t>(100 + 100 * i));
    for (int i = 0; i < 200; ++i)
        ram.Put16(kAudio + i * 2, static_cast<uint16_t>(500 + 100 * i));
    assert(mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.Output(0) == 150 && ram.Output(1) == 200 && ram.Output(2) == 250);
    assert(ram.Get32(kVoices + 0x7a) == kAudio / 2 + 48);
    assert(ram.Get16(kVoices + 0xaa) == 96);
    assert(mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.Output(0) == 4950);
    assert(ram.Get32(kVoices + 0x7a) == kAudio / 2 + 96);
    assert(ram.Get16(kVoices + 0xaa) == 192);

    // In bypass mode, each sample consumes input and the PB holds both ramp ends.
    MakeVoice(ram, kVoices, 10, kAudio / 2, kAudio / 2);
    ram.Put16(kAudio, 0x4000);
    ram.Put16(kVoices + 0x6e, 1);
    ram.Put32(kVoices + 0x72, kAudio / 2);
    ram.Put32(kVoices + 0x0c, 5);
    ram.Put16(kVoices + 0x14, 0x4000);
    ram.Put16(kVoices + 0x16, 0x0080);
    ram.Put16(kVoices + 0x6a, 0x4000);
    ram.Put16(kVoices + 0x6c, static_cast<uint16_t>(-128));
    assert(mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.Output(0) == 4096);
    assert(ram.Output(1) == 4095); // Opposite ramps have a quadratic product.
    assert(ram.Get16(kVoices + 0x6a) == 0x1000);
    assert(ram.Get16(kVoices + 0x14) == 0x7000);
}

void TestClippingAndBounds() {
    FakeRam ram;
    auto mixer = ram.MakeMixer();
    MakeList(ram, 0x8000, 0);
    ram.Put32(kStudio, 50000);
    ram.Put32(kStudio + 6, static_cast<uint32_t>(-50000));
    assert(mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.Output(0) == 32767 && ram.Output(0, true) == -32768);

    assert(!mixer.Process(kList, 126));
    assert(ram.writes == 1);

    MakeList(ram);
    ram.Put16(kList + 35 * 2, 0xffff); // Malformed END.
    assert(!mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.writes == 1);

    MakeList(ram);
    ram.Put32(kVoices, 0x80000000u | kVoices); // Cycle across aliases.
    assert(!mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.writes == 1);

    ram.Put32(kVoices, 0);
    MakeVoice(ram, kVoices, 10, 0x80000000, 0x80000000); // Halfword overflow.
    assert(!mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.writes == 1);

    MakeVoice(ram, kVoices, 10, kAudio / 2, kAudio / 2 + 100);
    ram.Put16(kVoices + 0x08, 0);
    ram.Put32(kVoices + 0xa6, 0xffffffff); // Invalid, unbounded SRC ratio.
    assert(!mixer.Process(kList, AxMixer::kCommandListBytes));
    assert(ram.writes == 1);
}

} // namespace

int main() {
    TestTitleShapePcm16Streaming();
    TestPcm8StopAndStudioRamp();
    TestAdpcmHeaderAndLoopContext();
    TestFractionalSrcAndVolumes();
    TestClippingAndBounds();
}
