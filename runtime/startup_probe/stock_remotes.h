#pragma once

#include "startup_probe/wiimote_linux.h"

#include <cstdio>

namespace sportscompiled::probe {

struct StockSlot {
    WiimoteClient client;
    std::vector<WiimoteSample> samples;
    std::chrono::steady_clock::time_point last_report{};
    bool automatic = false;
    bool ready = false;
    bool release = false;
};

// The stock game has four guest channels. Keep the physical channel assignment
// through radio interruptions, independent of Linux's hidraw enumeration order.
class StockRemotes {
public:
    bool Open(std::span<const std::string> specs, bool keyboard, bool nunchuk = false) {
        if (specs.size() > slots_.size()) return false;
        count_ = specs.size();
        keyboard_ = keyboard;
        nunchuk_ = nunchuk;
        const auto mode = nunchuk ? WiimoteInput::Nunchuk : WiimoteInput::MotionAndIr;
        std::vector<std::string> claimed;
        for (const bool automatic : {false, true}) {
            for (size_t i = 0; i < count_; ++i) {
                auto& slot = slots_[i];
                slot.automatic = specs[i].empty() || specs[i] == "auto";
                if (automatic != slot.automatic) continue;
                if (!slot.client.Open(specs[i], static_cast<uint8_t>(i), claimed, mode)) {
                    std::fprintf(stderr, "[wiimote] cannot open remote %zu (%s)\n", i + 1, specs[i].c_str());
                    return false;
                }
                if (slot.client.IsConnected()) claimed.push_back(slot.client.DevicePath());
                slot.last_report = Clock::now();
                std::fprintf(stderr, "[probe] Wii Remote %zu backend: %s\n", i + 1,
                             slot.client.PeerDescription().c_str());
            }
        }
        return true;
    }

    void Close() {
        for (auto& slot : slots_) slot.client.Close();
    }

    const StockSlot& operator[](size_t i) const { return slots_[i]; }
    size_t Count() const { return count_; }

    unsigned Missing() const {
        unsigned missing = 0;
        for (size_t i = keyboard_ && !nunchuk_ ? 1 : 0; i < count_; ++i)
            if (!slots_[i].ready) missing |= 1u << i;
        return missing;
    }

    void Poll(bool waiting, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) {
        bool retry = false;
        for (size_t i = 0; i < count_; ++i) {
            auto& slot = slots_[i];
            slot.samples.clear();
            if (slot.client.IsConnected()) {
                if (slot.client.Poll(slot.samples) && (!nunchuk_ || slot.samples.back().has_nunchuk)) {
                    slot.last_report = now;
                    const auto& last = slot.samples.back();
                    if (last.has_accel && (!slot.release || !last.buttons)) {
                        slot.ready = true;
                        slot.release = false;
                    }
                } else if (now - slot.last_report > std::chrono::seconds{2}) {
                    std::fprintf(stderr, "[wiimote] no reports on remote %zu, reconnecting\n", i + 1);
                    slot.client.Close();
                }
            }
            if (slot.client.IsConnected()) continue;
            slot.samples.clear();
            slot.release |= slot.ready;
            slot.ready = false;
            retry = true;
        }
        if (!retry) return;
        // A direct Bluetooth connection can block. Only attempt it on the
        // waiting screen. A keyboard can fill in for the first remote.
        std::vector<std::string> claimed;
        for (auto& s : slots_)
            if (s.client.IsConnected()) claimed.push_back(s.client.DevicePath());
        for (const bool automatic : {false, true}) {
            for (size_t i = 0; i < count_; ++i) {
                auto& slot = slots_[i];
                if (slot.automatic != automatic || slot.client.IsConnected() ||
                    (!waiting && !automatic) || !slot.client.Reconnect(claimed)) continue;
                claimed.push_back(slot.client.DevicePath());
                slot.last_report = Clock::now();
                std::fprintf(stderr, "[wiimote] reconnected slot %zu via %s\n", i + 1,
                             slot.client.PeerDescription().c_str());
            }
        }
    }

private:
    using Clock = std::chrono::steady_clock;
    std::array<StockSlot, 4> slots_;
    size_t count_ = 0;
    bool keyboard_ = false;
    bool nunchuk_ = false;
};

} // namespace sportscompiled::probe
