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

// Positions five and six use LEDs 1+2 and 3+4.
inline constexpr std::array<uint8_t, 6> kPlayerLeds{0x10, 0x20, 0x40, 0x80, 0x30, 0xC0};

enum class WiimoteTransport {
    AutoHidraw,
    HidrawPath,
    BluezL2capMac,
};

enum class WiimoteInput { MotionAndIr, Motion, Nunchuk };

struct IrDot {
    unsigned x, y;
    bool operator==(const IrDot&) const = default;
};

struct IrObservation {
    std::array<IrDot, 4> dots{};
    unsigned count = 0;
};

// Exact raw coordinates are retained for WPAD. For diagnostics, ignore
// invalid camera coordinates and count coincident observations only once.
IrObservation ReadIrDots(const std::array<uint8_t, 12>& raw) noexcept;

struct WiimoteSample {
    uint16_t buttons = 0;
    RemoteAccel accel = kRestAccel;
    std::array<uint8_t, 12> raw_ir{
        0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
        0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};
    std::array<uint8_t, 6> nunchuk{};
    bool has_nunchuk = false;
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

// Stock uses extended IR (0x33), Nunchuk uses basic IR (0x37), motion-only uses 0x31.
std::vector<std::vector<uint8_t>> BuildWiimoteInitSequence(uint8_t player_slot,
                                                           bool include_l2cap_prefix = false,
                                                           WiimoteInput input = WiimoteInput::MotionAndIr);

// Non-blocking Linux client for a paired hidraw or BlueZ L2CAP Wii Remote / Wii Remote Plus.
class WiimoteClient {
public:
    WiimoteClient() = default;
    ~WiimoteClient();

    WiimoteClient(const WiimoteClient&) = delete;
    WiimoteClient& operator=(const WiimoteClient&) = delete;

    bool Open(std::string_view spec, uint8_t player_slot,
              const std::vector<std::string>& claimed_paths = {},
              WiimoteInput input = WiimoteInput::MotionAndIr);
    // Reassign an already connected remote after players choose seats.
    bool SetPlayerLeds(uint8_t player_slot) noexcept;
    // Optional Linux force feedback. The kernel times each pulse, including
    // while the game is paused. A missing or inaccessible event node is fine.
    void EnableRumble();
    bool PulseRumble() noexcept;
    // Reclaim a known remote even when Linux assigned a new hidraw number.
    bool Reconnect(const std::vector<std::string>& claimed_paths);
    void Close() noexcept;

    bool IsConnected() const noexcept { return hidraw_fd_ >= 0 || intr_fd_ >= 0; }
    const std::string& DevicePath() const noexcept { return active_target_; }
    const std::string& PeerDescription() const noexcept { return desc_; }

    // Drain up to 32 pending reports. Only return new samples in the
    // selected mode, so button-only traffic cannot hide a motion outage.
    bool Poll(std::vector<WiimoteSample>& out,
              const std::vector<std::string>& claimed_paths = {});

private:
    using Clock = std::chrono::steady_clock;

    bool OpenHidrawPath(const std::string& path);
    bool OpenAutoHidraw(const std::vector<std::string>& claimed_paths);
    bool OpenBluezL2cap(const std::string& mac);
    bool SendInitSequence() noexcept;
    bool WriteCommand(std::span<const uint8_t> command) noexcept;
    void RestoreReportMode() noexcept;

    WiimoteTransport transport_ = WiimoteTransport::AutoHidraw;
    std::string target_;
    std::string hid_identity_;
    std::string active_target_;
    std::string desc_ = "auto";
    uint8_t player_slot_ = 0;
    WiimoteInput input_ = WiimoteInput::MotionAndIr;
    int hidraw_fd_ = -1;
    int ctrl_fd_ = -1;
    int intr_fd_ = -1;
    int rumble_fd_ = -1;
    uint16_t rumble_effect_ = 0;
    unsigned rumble_retries_ = 0;
    Clock::time_point retry_rumble_at_{};
    bool warned_perm_ = false;
    Clock::time_point last_scan_{};
    Clock::time_point restore_mode_at_{};
    Clock::time_point next_mode_write_{};
};

} // namespace sportscompiled::probe
