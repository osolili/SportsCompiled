#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "startup_probe/remote_motion.h"

namespace sportscompiled::probe {

// Decoded Wii Remote state produced by a Cemuhook DSU (DualShock UDP) server.
struct DsuRemoteState {
    bool connected = false;
    bool has_pointer_input = false;
    bool recenter_requested = false;
    uint16_t buttons = 0;
    uint16_t camera_x = 0;
    uint16_t camera_y = 0;
    bool pointing = false;
    RemoteAccel accel = kRestAccel;
    uint32_t packet_number = 0;
    uint64_t motion_timestamp_us = 0;
    float gyro_pitch_dps = 0.0f;
    float gyro_yaw_dps = 0.0f;
    float gyro_roll_dps = 0.0f;
};

constexpr uint16_t kDsuProtocolVersion = 1001u;
constexpr uint16_t kDsuDefaultPort = 26760u;
constexpr uint32_t kDsuMsgControllerInfo = 0x100001u;
constexpr uint32_t kDsuMsgControllerData = 0x100002u;
constexpr size_t kDsuHeaderSize = 16u;
constexpr size_t kDsuDataPacketMinSize = 100u;

// Standard IEEE CRC32 with header bytes [8..11] treated as zero.
uint32_t ComputeDsuPacketCrc32(std::span<const uint8_t> packet) noexcept;

// Build outgoing DSUC client requests (v1001, little-endian, signed with CRC32).
std::array<uint8_t, 28> BuildDsuInfoRequest(uint32_t client_id) noexcept;
std::array<uint8_t, 28> BuildDsuDataRequest(uint32_t client_id, uint8_t slot,
                                            bool all_slots = false) noexcept;

// Map normalized screen coordinates (x: -1 left..+1 right, y: -1 top..+1 bottom)
// into Wii Remote 1024x768 IR camera coordinates matching Wii Sports KPAD framing.
std::pair<uint16_t, uint16_t> NormalizedScreenToRemotePointer(float norm_x, float norm_y) noexcept;

// Convert Cemuhook DSU accelerometer G readings (DS4 frame: flat face-up = 0, -1, 0)
// into RVL-CNT-01 HID bytes (Wii frame: flat face-up = 0, 0, +1 -> 0x80, 0x80, 0x9A).
RemoteAccel DsuAccelToRemoteBytes(float accel_x_g, float accel_y_g, float accel_z_g) noexcept;

// Parse and verify a DSUS Controller Data (0x100002) packet into Wii Remote state.
bool ParseDsuDataPacket(std::span<const uint8_t> packet, uint8_t expected_slot,
                        DsuRemoteState& out, bool ignore_slot = false) noexcept;

// Parse "HOST", "HOST:PORT", or "[IPV6]:PORT" (plus optional "/SLOT") into parts.
bool ParseDsuEndpoint(std::string_view endpoint, std::string& host, std::string& port);
bool ParseDsuEndpointSpec(std::string_view spec, std::string& host, std::string& port,
                          uint8_t& slot);

// Non-blocking UDP Cemuhook DSU client subscribing to one phone/controller slot.
class DsuClient {
public:
    DsuClient() = default;
    ~DsuClient();

    DsuClient(const DsuClient&) = delete;
    DsuClient& operator=(const DsuClient&) = delete;

    bool Open(std::string_view endpoint, uint8_t slot = 0, bool accept_any_slot = false);
    // Open "HOST[:PORT][/SLOT]" using the embedded slot (defaults to 0).
    bool OpenSpec(std::string_view spec);
    void Close() noexcept;

    void SetGyroPointerEnabled(bool enabled) noexcept { gyro_pointer_enabled_ = enabled; }
    bool GyroPointerEnabled() const noexcept { return gyro_pointer_enabled_; }
    void RecenterGyroPointer() noexcept {
        gyro_norm_x_ = 0.0f;
        gyro_norm_y_ = 0.0f;
    }

    bool IsOpen() const noexcept { return sock_fd_ >= 0; }
    const std::string& PeerDescription() const noexcept { return peer_desc_; }

    // Poll UDP socket without blocking; keeps state neutral when disconnected or stale.
    bool Poll(DsuRemoteState& out);

private:
    using Clock = std::chrono::steady_clock;

    void SendSubscribeRequests(Clock::time_point now) noexcept;

    int sock_fd_ = -1;
    uint8_t slot_ = 0;
    bool accept_any_slot_ = false;
    uint32_t client_id_ = 0x57535054u; // "WSPT"
    std::string peer_desc_;
    DsuRemoteState state_{};
    bool has_packet_ = false;
    bool gyro_pointer_enabled_ = false;
    bool has_gyro_timestamp_ = false;
    uint64_t last_gyro_timestamp_us_ = 0;
    float gyro_norm_x_ = 0.0f;
    float gyro_norm_y_ = 0.0f;
    bool prev_minus_held_ = false;
    bool has_minus_tap_ = false;
    Clock::time_point minus_press_at_{};
    Clock::time_point last_minus_tap_at_{};
    Clock::time_point last_subscribe_{};
    Clock::time_point last_packet_{};
};

} // namespace sportscompiled::probe
