#include "hw/ax_mixer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>

namespace sportscompiled::hw {
namespace {

// Wire layout: ogws e5a4d369, revolution/AX/{AXPB.h, AXSPB.h, AXCL.c}.
// Playback details checked against the Rev 1 ISA (DSPCode.c: command table at
// 0x0d04, voice SRC at 0x071a/0x076b/0x07c0, and OUTPUT at 0x060b).
constexpr size_t kPbBytes = 0x140;
constexpr size_t kVoiceLimit = 96;
constexpr uint32_t kMaxSrcRatio = 8u << 16;
constexpr unsigned kFrames = AxMixer::kFrameSamples;

enum PbField : size_t {
    Next = 0x00, SrcSelect = 0x08, MixControl = 0x0c, State = 0x10,
    Type = 0x12, VolumeL = 0x14, DeltaL = 0x16, VolumeR = 0x18,
    DeltaR = 0x1a, DepopL = 0x52, DepopR = 0x5a, Envelope = 0x6a,
    EnvelopeDelta = 0x6c, LoopFlag = 0x6e, Format = 0x70, Loop = 0x72,
    End = 0x76, Current = 0x7a, Coefficients = 0x7e, Gain = 0x9e,
    PredScale = 0xa0, Yn1 = 0xa2, Yn2 = 0xa4, Ratio = 0xa6,
    Fraction = 0xaa, History = 0xac, LoopPredScale = 0xb4, LoopYn1 = 0xb6,
    LoopYn2 = 0xb8,
};

enum FormatCode : uint16_t { Adpcm = 0, Pcm16 = 10, Pcm8 = 25 };

uint16_t Load16(const uint8_t* p) {
    return static_cast<uint16_t>((uint16_t{p[0]} << 8) | p[1]);
}

int16_t Signed(uint16_t word) {
    return std::bit_cast<int16_t>(word);
}

uint32_t Load32(const uint8_t* p) {
    return (uint32_t{Load16(p)} << 16) | Load16(p + 2);
}

void Store16(uint8_t* p, uint16_t value) {
    p[0] = static_cast<uint8_t>(value >> 8);
    p[1] = static_cast<uint8_t>(value);
}

void Store32(uint8_t* p, uint32_t value) {
    Store16(p, static_cast<uint16_t>(value >> 16));
    Store16(p + 2, static_cast<uint16_t>(value));
}

int16_t Clip16(int64_t value) {
    return static_cast<int16_t>(std::clamp<int64_t>(value, -32768, 32767));
}

uint32_t Physical(uint32_t address) {
    // The guest SDK gives AX cached pointers for lists/PBs/output, but DSP
    // voice sample addresses are already physical (in format-specific units).
    return (address & 0x80000000u) != 0 ? address & 0x3fffffffu : address;
}

bool IsRam(uint32_t physical, size_t length) {
    if (physical < 0x01800000u)
        return length <= 0x01800000u - physical;
    return physical >= 0x10000000u && physical < 0x14000000u &&
           length <= 0x14000000u - physical;
}

using Ram = AxMixer::RamCallbacks;

bool Read(const Ram& ram, uint32_t physical, uint8_t* dst, size_t size) {
    return IsRam(physical, size) && ram.read(physical, dst, size, ram.user_data);
}

bool Write(const Ram& ram, uint32_t physical, const uint8_t* src, size_t size) {
    return IsRam(physical, size) && ram.write(physical, src, size, ram.user_data);
}

struct StereoList {
    uint32_t studio = 0;
    uint32_t voices = 0;
    uint32_t output = 0;
    uint16_t master = 0;
};

bool ParseList(const std::array<uint8_t, AxMixer::kCommandListBytes>& list, StereoList& frame) {
    // Skip only commands with known Rev 1 argument counts. Stereo ADD_TO_LR
    // is a previous-frame surround return, which this dry path never emits.
    // Aux, compressor and Wii Remote output are recognized but not executed.
    constexpr std::array<size_t, 15> operands = {
        2, 2, 2, 2, 2, 5, 5, 5, 13, 13, 4, 5, 5, 8, 0,
    };
    unsigned stage = 0;
    for (size_t i = 0; i < list.size();) {
        const uint16_t command = Load16(list.data() + i);
        i += 2;
        if (command >= operands.size() || operands[command] * 2 > list.size() - i)
            return false;
        const auto* args = list.data() + i;
        i += operands[command] * 2;
        switch (command) {
        case 0: // SETUP
            if (stage++ != 0)
                return false;
            frame.studio = Physical(Load32(args));
            break;
        case 1: // ADD_TO_LR
            if (stage++ != 1)
                return false;
            break;
        case 4: // PROCESS
            if (stage++ != 2)
                return false;
            frame.voices = Physical(Load32(args));
            break;
        case 5: case 6: case 7: case 10: case 13:
            if (stage != 3)
                return false;
            break;
        case 11: // OUTPUT: master volume, surround buffer, AI DMA buffer
            if (stage++ != 3)
                return false;
            frame.master = Load16(args);
            frame.output = Physical(Load32(args + 6));
            break;
        case 14: // END
            return stage == 4 && IsRam(frame.output, AxMixer::kOutputBytes);
        default: // Non-stereo modes, unknown to this mixer.
            return false;
        }
    }
    return false;
}

using Pb = std::array<uint8_t, kPbBytes>;
using Channel = std::array<int64_t, kFrames>;

struct Voice {
    const Ram& ram;
    Pb& pb;
    uint16_t format;
    uint32_t current;
    uint32_t end;
    uint32_t loop;
    uint16_t pred_scale;
    int16_t yn1;
    int16_t yn2;
    bool running = true;

    [[nodiscard]] bool Decode(int16_t& sample) {
        sample = 0;
        if (!running)
            return true;

        uint8_t data[2];
        switch (format) {
        case Pcm16:
            if (current > std::numeric_limits<uint32_t>::max() / 2 ||
                !Read(ram, current * 2, data, 2))
                return false;
            sample = Signed(static_cast<uint16_t>(
                (int32_t{Signed(Load16(data))} * Signed(Load16(pb.data() + Gain))) >> 11));
            break;
        case Pcm8:
            if (!Read(ram, current, data, 1))
                return false;
            sample = Signed(static_cast<uint16_t>(data[0] * Signed(Load16(pb.data() + Gain))));
            break;
        case Adpcm: {
            // Samples use nibble addresses; the two leading nibbles of each
            // eight-byte packet are its predictor/scale header.
            if ((current & 15u) < 2 || !Read(ram, current / 2, data, 1))
                return false;
            int raw = (current & 1u) != 0 ? data[0] & 15 : data[0] >> 4;
            if (raw >= 8)
                raw -= 16;
            const auto* coefficients = pb.data() + Coefficients + ((pred_scale >> 4) & 7) * 4;
            const int64_t predicted = int64_t{Signed(Load16(coefficients))} * yn1 +
                                      int64_t{Signed(Load16(coefficients + 2))} * yn2;
            sample = Clip16(raw * (1 << (pred_scale & 15)) + ((predicted + 0x400) >> 11));
            break;
        }
        default:
            return false;
        }

        yn2 = yn1;
        yn1 = sample;

        // The end address is inclusive. Even for a stopped voice the DSP
        // reports the loop address (NW4R uses a zero buffer to detect EOF).
        if (current == end) {
            current = loop;
            running = Load16(pb.data() + LoopFlag) == 1;
            if (running && format == Adpcm) {
                pred_scale = Load16(pb.data() + LoopPredScale);
                // Streaming PBs keep the histories of the preceding block.
                if (Load16(pb.data() + Type) != 1) {
                    yn1 = Signed(Load16(pb.data() + LoopYn1));
                    yn2 = Signed(Load16(pb.data() + LoopYn2));
                }
            }
        } else {
            ++current;
            if (format == Adpcm && (current & 15u) == 0) {
                if (!Read(ram, current / 2, data, 1))
                    return false;
                pred_scale = data[0];
                current += 2;
            }
        }
        return true;
    }
};

bool MixVoice(const Ram& ram, Pb& pb, Channel& left, Channel& right) {
    const auto* bytes = pb.data();
    const uint16_t src = Load16(bytes + SrcSelect);
    const uint32_t ratio = Load32(bytes + Ratio);
    const uint32_t mix = Load32(bytes + MixControl);
    if (src > 2 || (src != 2 && ratio > kMaxSrcRatio))
        return false;

    Voice voice{ram, pb, Load16(bytes + Format), Load32(bytes + Current),
                Load32(bytes + End), Load32(bytes + Loop), Load16(bytes + PredScale),
                Signed(Load16(bytes + Yn1)), Signed(Load16(bytes + Yn2))};
    uint32_t frac = Load16(bytes + Fraction);
    std::array<int16_t, 4> history;
    for (size_t i = 0; i < history.size(); ++i)
        history[i] = Signed(Load16(bytes + History + i * 2));
    const auto push = [&history](int16_t sample) {
        history = {history[1], history[2], history[3], sample};
    };

    uint16_t envelope = Load16(bytes + Envelope);
    const int16_t envelope_delta = Signed(Load16(bytes + EnvelopeDelta));
    uint16_t gain_l = Load16(bytes + VolumeL);
    uint16_t gain_r = Load16(bytes + VolumeR);
    const int16_t delta_l = Signed(Load16(bytes + DeltaL));
    const int16_t delta_r = Signed(Load16(bytes + DeltaR));
    int32_t depop_l = 0;
    int32_t depop_r = 0;
    for (size_t i = 0; i < kFrames; ++i) {
        int16_t sample = 0;
        if (src == 2) {
            if (!voice.Decode(sample))
                return false;
            push(sample);
        } else {
            frac += ratio;
            for (unsigned n = frac >> 16; n != 0; --n) {
                if (!voice.Decode(sample))
                    return false;
                push(sample);
            }
            frac &= 0xffff;
            // Native linear uses the oldest pair. Approximate the four-tap
            // modes with the center pair instead of importing DSP ROM taps.
            const size_t tap = src == 1 ? 0 : 1;
            sample = static_cast<int16_t>(
                (int64_t{history[tap]} * (0x10000 - frac) + int64_t{history[tap + 1]} * frac) >> 16);
        }
        const int16_t enveloped = Clip16((int64_t{sample} * envelope) >> 15);
        if (mix & 1u) {
            depop_l = (int32_t{enveloped} * gain_l) >> 15;
            left[i] += depop_l;
            if (mix & 4u)
                gain_l = static_cast<uint16_t>(gain_l + delta_l);
        }
        if (mix & 2u) {
            depop_r = (int32_t{enveloped} * gain_r) >> 15;
            right[i] += depop_r;
            if (mix & 4u)
                gain_r = static_cast<uint16_t>(gain_r + delta_r);
        }
        envelope = static_cast<uint16_t>(envelope + envelope_delta);
    }

    Store16(pb.data() + State, voice.running ? 1 : 0);
    Store16(pb.data() + Envelope, envelope);
    Store16(pb.data() + VolumeL, gain_l);
    Store16(pb.data() + VolumeR, gain_r);
    Store16(pb.data() + DepopL, static_cast<uint16_t>(depop_l));
    Store16(pb.data() + DepopR, static_cast<uint16_t>(depop_r));
    Store32(pb.data() + Current, voice.current);
    Store16(pb.data() + PredScale, voice.pred_scale);
    Store16(pb.data() + Yn1, static_cast<uint16_t>(voice.yn1));
    Store16(pb.data() + Yn2, static_cast<uint16_t>(voice.yn2));
    Store16(pb.data() + Fraction, static_cast<uint16_t>(frac));
    for (size_t i = 0; i < history.size(); ++i)
        Store16(pb.data() + History + i * 2, static_cast<uint16_t>(history[i]));
    return true;
}

void SeedChannel(Channel& channel, const uint8_t* studio) {
    const int32_t first = std::bit_cast<int32_t>(Load32(studio));
    const int16_t delta = Signed(Load16(studio + 4));
    if (first != 0) {
        for (size_t i = 0; i < channel.size(); ++i)
            channel[i] = first + int64_t{delta} * static_cast<int64_t>(i);
    }
}

} // namespace

bool AxMixer::Process(uint32_t address, uint16_t byte_count) noexcept {
    std::array<uint8_t, kCommandListBytes> list;
    StereoList frame;
    if (byte_count != list.size() || ram_.read == nullptr || ram_.write == nullptr ||
        !Read(ram_, Physical(address), list.data(), list.size()) || !ParseList(list, frame))
        return false;

    Channel left{};
    Channel right{};
    std::array<uint8_t, 12> studio;
    if (!Read(ram_, frame.studio, studio.data(), studio.size()))
        return false;
    SeedChannel(left, studio.data());
    SeedChannel(right, studio.data() + 6);

    std::array<uint32_t, kVoiceLimit> visited;
    size_t count = 0;
    for (uint32_t address = frame.voices; address != 0;) {
        if (count == visited.size() || (address & 31u) != 0 ||
            std::find(visited.begin(), visited.begin() + count, address) != visited.begin() + count)
            return false;
        visited[count++] = address;
        Pb pb;
        if (!Read(ram_, address, pb.data(), pb.size()))
            return false;
        if (Load16(pb.data() + State) == 1 &&
            (!MixVoice(ram_, pb, left, right) || !Write(ram_, address, pb.data(), pb.size())))
            return false;
        address = Physical(Load32(pb.data() + Next));
    }

    std::array<uint8_t, kOutputBytes> output;
    for (size_t i = 0; i < kFrames; ++i) {
        // AI DMA stores right then left on Wii, both signed big-endian.
        Store16(output.data() + i * 4, static_cast<uint16_t>(Clip16((right[i] * frame.master) >> 15)));
        Store16(output.data() + i * 4 + 2, static_cast<uint16_t>(Clip16((left[i] * frame.master) >> 15)));
    }
    return Write(ram_, frame.output, output.data(), output.size());
}

void AxMixer::CommandListCallback(uint32_t address, uint16_t byte_count, void* mixer) noexcept {
    if (mixer != nullptr)
        (void)static_cast<AxMixer*>(mixer)->Process(address, byte_count);
}

} // namespace sportscompiled::hw
