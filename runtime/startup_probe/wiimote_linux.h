#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "startup_probe/remote_motion.h"

namespace sportscompiled::probe {

enum class WiimoteTransport {
    AutoHidraw,
    HidrawPath,
    BluezL2capMac,
};

struct WiimoteSample {
    uint16_t buttons = 0;
    RemoteAccel accel = kRestAccel;
    std::array<uint8_t, 12> raw_ir{
        0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
        0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};
    bool has_accel = false;
    bool has_ir = false;
    bool ir_visible = false;
};

// Parse "--wiimote [SPEC]" ("", "auto", "/dev/hidrawX", or "AA:BB:CC:DD:EE:FF").
bool ParseWiimoteSpec(std::string_view spec, WiimoteTransport& transport, std::string& target);

// Parse a 6-byte Bluetooth MAC ("AA:BB:CC:DD:EE:FF" or "AA-BB-...") into reversed BD_ADDR order.
bool ParseBluetoothMac(std::string_view mac, std::array<uint8_t, 6>& bdaddr_le) noexcept;

// Match /sys/class/hidraw/*/device/uevent contents for Nintendo RVL-CNT-01 / RVL-CNT-01-TR.
bool IsWiiRemoteHidrawUevent(std::string_view uevent) noexcept;

// Parse a raw Wii Remote HID input report (hidraw 0x30/0x31/0x33/0x35/0x37 or 0xA1-prefixed L2CAP).
bool ParseWiimoteHidReport(std::span<const uint8_t> raw, WiimoteSample& out) noexcept;

// Build Wii Remote output reports for player LEDs, report mode 0x33, and PixArt Extended IR init.
std::vector<std::vector<uint8_t>> BuildWiimoteInitSequence(uint8_t player_slot,
                                                           bool include_l2cap_prefix = false);

// Non-blocking Linux client for a paired hidraw or BlueZ L2CAP Wii Remote / Wii Remote Plus.
class WiimoteClient {
public:
    WiimoteClient() = default;
    ~WiimoteClient();

    WiimoteClient(const WiimoteClient&) = delete;
    WiimoteClient& operator=(const WiimoteClient&) = delete;

    bool Open(std::string_view spec, uint8_t player_slot,
              const std::vector<std::string>& claimed_paths = {});
    void Close() noexcept;

    bool IsConnected() const noexcept { return hidraw_fd_ >= 0 || intr_fd_ >= 0; }
    const std::string& DevicePath() const noexcept { return active_target_; }
    const std::string& PeerDescription() const noexcept { return desc_; }

    // Drain up to 32 pending 100 Hz reports into `out`; returns true if any samples arrived.
    bool Poll(std::vector<WiimoteSample>& out,
              const std::vector<std::string>& claimed_paths = {});

private:
    using Clock = std::chrono::steady_clock;

    bool OpenHidrawPath(const std::string& path);
    bool OpenAutoHidraw(const std::vector<std::string>& claimed_paths);
    bool OpenBluezL2cap(const std::string& mac);
    bool SendInitSequence(bool l2cap_prefix) noexcept;

    std::string spec_ = "auto";
    WiimoteTransport transport_ = WiimoteTransport::AutoHidraw;
    std::string target_;
    std::string active_target_;
    std::string desc_ = "auto";
    uint8_t player_slot_ = 0;
    int hidraw_fd_ = -1;
    int ctrl_fd_ = -1;
    int intr_fd_ = -1;
    bool warned_perm_ = false;
    Clock::time_point last_scan_{};
    WiimoteSample last_state_{};
    bool has_last_state_ = false;
};

} // namespace sportscompiled::probe
