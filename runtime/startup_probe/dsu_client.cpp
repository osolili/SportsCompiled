#include "startup_probe/dsu_client.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace sportscompiled::probe {

namespace {

constexpr uint16_t kRemoteLeft = 0x0001u;
constexpr uint16_t kRemoteRight = 0x0002u;
constexpr uint16_t kRemoteDown = 0x0004u;
constexpr uint16_t kRemoteUp = 0x0008u;
constexpr uint16_t kRemotePlus = 0x0010u;
constexpr uint16_t kRemoteTwo = 0x0100u;
constexpr uint16_t kRemoteOne = 0x0200u;
constexpr uint16_t kRemoteB = 0x0400u;
constexpr uint16_t kRemoteA = 0x0800u;
constexpr uint16_t kRemoteMinus = 0x1000u;
constexpr uint16_t kRemoteHome = 0x8000u;

constexpr auto kSubscribeInterval = std::chrono::milliseconds(500);
constexpr auto kDisconnectTimeout = std::chrono::milliseconds(1000);
constexpr float kCountsPerG = 26.0f; // 0x9A - 0x80 calibrated +1G step

uint16_t ReadLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLe32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t ReadLe64(const uint8_t* p) noexcept {
    uint64_t value = 0u;
    for (size_t i = 0; i < 8u; ++i) {
        value |= static_cast<uint64_t>(p[i]) << (i * 8u);
    }
    return value;
}

float ReadLeFloat(const uint8_t* p) noexcept {
    float value = 0.0f;
    static_assert(sizeof(float) == 4);
    std::memcpy(&value, p, sizeof(value));
    return value;
}

void WriteLe16(uint8_t* p, uint16_t value) noexcept {
    p[0] = static_cast<uint8_t>(value & 0xFFu);
    p[1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
}

void WriteLe32(uint8_t* p, uint32_t value) noexcept {
    p[0] = static_cast<uint8_t>(value & 0xFFu);
    p[1] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((value >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((value >> 24) & 0xFFu);
}

void FinalizeDsuRequestHeader(std::span<uint8_t> packet, uint32_t client_id,
                              uint32_t message_type) noexcept {
    packet[0] = 'D';
    packet[1] = 'S';
    packet[2] = 'U';
    packet[3] = 'C';
    WriteLe16(packet.data() + 4, kDsuProtocolVersion);
    WriteLe16(packet.data() + 6, static_cast<uint16_t>(packet.size() - kDsuHeaderSize));
    WriteLe32(packet.data() + 8, 0u);
    WriteLe32(packet.data() + 12, client_id);
    WriteLe32(packet.data() + 16, message_type);
    WriteLe32(packet.data() + 8, ComputeDsuPacketCrc32(packet));
}

uint8_t ClampAccelByte(float g) noexcept {
    if (!std::isfinite(g)) return 0x80u;
    const long sample = std::lround(128.0f + g * kCountsPerG);
    return static_cast<uint8_t>(std::clamp(sample, 0L, 255L));
}

bool IsNewerPacketNumber(uint32_t next, uint32_t current) noexcept {
    // Allow counter reset (e.g. phone app restart) as well as monotonic advances.
    if (next <= 4u && current > 32u) return true;
    return static_cast<int32_t>(next - current) > 0;
}

} // namespace

uint32_t ComputeDsuPacketCrc32(std::span<const uint8_t> packet) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < packet.size(); ++i) {
        const uint8_t byte = (i >= 8u && i < 12u) ? 0u : packet[i];
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            const uint32_t mask = (crc & 1u) != 0u ? 0xEDB88320u : 0u;
            crc = (crc >> 1) ^ mask;
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

std::array<uint8_t, 28> BuildDsuInfoRequest(uint32_t client_id) noexcept {
    std::array<uint8_t, 28> packet{};
    WriteLe32(packet.data() + 20, 4u); // Number of ports
    packet[24] = 0u;
    packet[25] = 1u;
    packet[26] = 2u;
    packet[27] = 3u;
    FinalizeDsuRequestHeader(packet, client_id, kDsuMsgControllerInfo);
    return packet;
}

std::array<uint8_t, 28> BuildDsuDataRequest(uint32_t client_id, uint8_t slot,
                                            bool all_slots) noexcept {
    std::array<uint8_t, 28> packet{};
    packet[20] = all_slots ? 0u : 1u; // Flags: 0=all, 1=slot-based
    packet[21] = all_slots ? 0u : slot;
    // Bytes [22..27] are zeroed (MAC unused for slot registration).
    FinalizeDsuRequestHeader(packet, client_id, kDsuMsgControllerData);
    return packet;
}

std::pair<uint16_t, uint16_t> NormalizedScreenToRemotePointer(float norm_x, float norm_y) noexcept {
    constexpr float kRadius = 512.0f / 3.125f;
    const float x = std::clamp(norm_x, -1.0f, 1.0f);
    const float y = std::clamp(norm_y, -1.0f, 1.0f);
    const long cam_x = std::clamp(std::lround(511.5f - kRadius * x), 0L, 1023L);
    const long cam_y = std::clamp(std::lround(383.5f - 512.0f * 0.35f + kRadius * y), 0L, 767L);
    return {static_cast<uint16_t>(cam_x), static_cast<uint16_t>(cam_y)};
}

RemoteAccel DsuAccelToRemoteBytes(float accel_x_g, float accel_y_g, float accel_z_g) noexcept {
    // Cemuhook DSU uses DS4 axes (X=right, -Y=up out of face, Z=forward),
    // whereas Wii Remote uses (X=right, Y=forward, Z=up out of face).
    // Mapping (ax, az, -ay) ensures flat face-up produces Wii Z=+1G (0x9A) so
    // KPAD's horizon check keeps the IR pointer visible when held flat.
    return {
        ClampAccelByte(accel_x_g),
        ClampAccelByte(accel_z_g),
        ClampAccelByte(-accel_y_g),
    };
}

bool ParseDsuDataPacket(std::span<const uint8_t> packet, uint8_t expected_slot,
                        DsuRemoteState& out, bool ignore_slot) noexcept {
    if (packet.size() < kDsuDataPacketMinSize) return false;
    if (std::memcmp(packet.data(), "DSUS", 4) != 0) return false;
    if (ReadLe16(packet.data() + 4) != kDsuProtocolVersion) return false;

    const uint16_t payload_len = ReadLe16(packet.data() + 6);
    if (payload_len < kDsuDataPacketMinSize - kDsuHeaderSize) return false;
    const size_t total_len = kDsuHeaderSize + payload_len;
    if (total_len > packet.size()) return false;

    const uint32_t expected_crc = ReadLe32(packet.data() + 8);
    if (ComputeDsuPacketCrc32(packet.subspan(0, total_len)) != expected_crc) return false;
    if (ReadLe32(packet.data() + 16) != kDsuMsgControllerData) return false;

    const uint8_t slot = packet[20];
    if (!ignore_slot && slot != expected_slot) return false;

    const uint8_t slot_state = packet[21];
    const uint8_t active = packet[31];
    if (slot_state != 2u || active == 0u) {
        out = DsuRemoteState{};
        return true;
    }

    DsuRemoteState parsed;
    parsed.connected = true;
    parsed.packet_number = ReadLe32(packet.data() + 32);

    const uint8_t buttons1 = packet[36];
    const uint8_t buttons2 = packet[37];
    const uint8_t home = packet[38];

    if (buttons1 & 0x80u) parsed.buttons |= kRemoteLeft;
    if (buttons1 & 0x40u) parsed.buttons |= kRemoteDown;
    if (buttons1 & 0x20u) parsed.buttons |= kRemoteRight;
    if (buttons1 & 0x10u) parsed.buttons |= kRemoteUp;
    if (buttons1 & 0x08u) parsed.buttons |= kRemotePlus;
    if (buttons1 & 0x01u) parsed.buttons |= kRemoteMinus;

    if (buttons2 & 0x80u) parsed.buttons |= kRemoteB;   // Square -> B
    if (buttons2 & 0x40u) parsed.buttons |= kRemoteA;   // Cross -> A
    if (buttons2 & 0x20u) parsed.buttons |= kRemoteTwo; // Circle -> 2
    if (buttons2 & 0x10u) parsed.buttons |= kRemoteOne; // Triangle -> 1
    if (home != 0u) parsed.buttons |= kRemoteHome;
    // L3/R3 on full controllers, or 1+2 / -++ on Wii Remote DSU layouts, recenter gyro IR.
    parsed.recenter_requested = (buttons1 & 0x06u) != 0u ||
                                (buttons2 & 0x30u) == 0x30u ||
                                (buttons1 & 0x09u) == 0x09u;

    // Touchpad takes priority if active; otherwise virtual IR maps from Right Stick.
    float norm_x = 0.0f;
    float norm_y = 0.0f;
    const bool touch1_active = packet[56] != 0u;
    if (touch1_active) {
        const float tx = static_cast<float>(ReadLe16(packet.data() + 58));
        const float ty = static_cast<float>(ReadLe16(packet.data() + 60));
        norm_x = std::clamp(tx / 960.0f - 1.0f, -1.0f, 1.0f);
        norm_y = std::clamp(ty / 471.0f - 1.0f, -1.0f, 1.0f);
        parsed.has_pointer_input = true;
    } else {
        const int rx = static_cast<int>(packet[42]) - 128;
        const int ry = static_cast<int>(packet[43]) - 128;
        if (std::abs(rx) > 4 || std::abs(ry) > 4) {
            norm_x = static_cast<float>(rx) / 127.0f;
            norm_y = -static_cast<float>(ry) / 127.0f; // DSU stick Y+ is up, screen Y+ is down.
            parsed.has_pointer_input = true;
        }
    }
    const auto [cam_x, cam_y] = NormalizedScreenToRemotePointer(norm_x, norm_y);
    parsed.camera_x = cam_x;
    parsed.camera_y = cam_y;
    parsed.pointing = true;

    const float ax = ReadLeFloat(packet.data() + 76);
    const float ay = ReadLeFloat(packet.data() + 80);
    const float az = ReadLeFloat(packet.data() + 84);
    parsed.accel = DsuAccelToRemoteBytes(ax, ay, az);
    parsed.motion_timestamp_us = ReadLe64(packet.data() + 68);
    const float gp = ReadLeFloat(packet.data() + 88);
    const float gy = ReadLeFloat(packet.data() + 92);
    const float gr = ReadLeFloat(packet.data() + 96);
    parsed.gyro_pitch_dps = std::isfinite(gp) ? gp : 0.0f;
    parsed.gyro_yaw_dps = std::isfinite(gy) ? gy : 0.0f;
    parsed.gyro_roll_dps = std::isfinite(gr) ? gr : 0.0f;

    out = parsed;
    return true;
}

bool ParseDsuEndpointSpec(std::string_view spec, std::string& host, std::string& port,
                          uint8_t& slot) {
    slot = 0u;
    std::string_view endpoint = spec;
    const size_t slash = spec.rfind('/');
    if (slash != std::string_view::npos) {
        const std::string_view slot_view = spec.substr(slash + 1u);
        uint8_t parsed_slot = 0u;
        const auto [ptr, ec] =
            std::from_chars(slot_view.data(), slot_view.data() + slot_view.size(), parsed_slot);
        if (slot_view.empty() || ec != std::errc{} || ptr != slot_view.data() + slot_view.size() ||
            parsed_slot >= 4u) {
            return false;
        }
        slot = parsed_slot;
        endpoint = spec.substr(0u, slash);
    }
    return ParseDsuEndpoint(endpoint, host, port);
}

bool ParseDsuEndpoint(std::string_view endpoint, std::string& host, std::string& port) {
    if (endpoint.empty()) {
        host = "127.0.0.1";
        port = std::to_string(kDsuDefaultPort);
        return true;
    }

    std::string_view port_view;
    if (endpoint.front() == '[') {
        const size_t close = endpoint.find(']');
        if (close == std::string_view::npos || close == 1) return false;
        host = std::string(endpoint.substr(1, close - 1));
        if (close + 1 < endpoint.size()) {
            if (endpoint[close + 1] != ':') return false;
            port_view = endpoint.substr(close + 2);
        }
    } else {
        const size_t colon = endpoint.find(':');
        if (colon == std::string_view::npos) {
            host = std::string(endpoint);
        } else {
            if (endpoint.find(':', colon + 1) != std::string_view::npos) return false;
            host = std::string(endpoint.substr(0, colon));
            port_view = endpoint.substr(colon + 1);
        }
    }

    if (host.empty()) host = "127.0.0.1";
    if (port_view.empty()) {
        port = std::to_string(kDsuDefaultPort);
        return true;
    }
    uint16_t numeric_port = 0;
    const auto [ptr, ec] =
        std::from_chars(port_view.data(), port_view.data() + port_view.size(), numeric_port);
    if (ec != std::errc{} || ptr != port_view.data() + port_view.size() || numeric_port == 0u) {
        return false;
    }
    port = std::string(port_view);
    return true;
}

DsuClient::~DsuClient() {
    Close();
}

bool DsuClient::Open(std::string_view endpoint, uint8_t slot, bool accept_any_slot) {
    Close();
    if (slot >= 4u) return false;

    std::string host;
    std::string port;
    if (!ParseDsuEndpoint(endpoint, host, port)) return false;

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;

    addrinfo* results = nullptr;
    const int gai_err = ::getaddrinfo(host.c_str(), port.c_str(), &hints, &results);
    if (gai_err != 0 || results == nullptr) {
        std::fprintf(stderr, "[dsu] could not resolve '%s:%s': %s\n", host.c_str(), port.c_str(),
                     ::gai_strerror(gai_err));
        return false;
    }

    int fd = -1;
    for (const addrinfo* it = results; it != nullptr; it = it->ai_next) {
        const int candidate =
            ::socket(it->ai_family, it->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, it->ai_protocol);
        if (candidate < 0) continue;
        if (::connect(candidate, it->ai_addr, it->ai_addrlen) == 0) {
            fd = candidate;
            break;
        }
        ::close(candidate);
    }
    ::freeaddrinfo(results);

    if (fd < 0) {
        std::fprintf(stderr, "[dsu] could not connect UDP socket to %s:%s\n", host.c_str(),
                     port.c_str());
        return false;
    }

    sock_fd_ = fd;
    slot_ = slot;
    accept_any_slot_ = accept_any_slot;
    peer_desc_ = host + ":" + port + " (slot " + std::to_string(slot_) + ")";
    state_ = DsuRemoteState{};
    has_packet_ = false;
    has_gyro_timestamp_ = false;
    gyro_norm_x_ = 0.0f;
    gyro_norm_y_ = 0.0f;
    prev_minus_held_ = false;
    has_minus_tap_ = false;
    SendSubscribeRequests(Clock::now());
    return true;
}

bool DsuClient::OpenSpec(std::string_view spec) {
    std::string host;
    std::string port;
    uint8_t parsed_slot = 0u;
    if (!ParseDsuEndpointSpec(spec, host, port, parsed_slot)) {
        return false;
    }
    return Open(host + ":" + port, parsed_slot, false);
}

void DsuClient::Close() noexcept {
    if (sock_fd_ >= 0) {
        ::close(sock_fd_);
        sock_fd_ = -1;
    }
    state_ = DsuRemoteState{};
    has_packet_ = false;
    has_gyro_timestamp_ = false;
    gyro_norm_x_ = 0.0f;
    gyro_norm_y_ = 0.0f;
    prev_minus_held_ = false;
    has_minus_tap_ = false;
}

void DsuClient::SendSubscribeRequests(Clock::time_point now) noexcept {
    if (sock_fd_ < 0) return;
    const auto info = BuildDsuInfoRequest(client_id_);
    const auto data = BuildDsuDataRequest(client_id_, slot_, accept_any_slot_);
    (void)::send(sock_fd_, info.data(), info.size(), MSG_DONTWAIT);
    (void)::send(sock_fd_, data.data(), data.size(), MSG_DONTWAIT);
    last_subscribe_ = now;
}

bool DsuClient::Poll(DsuRemoteState& out) {
    if (sock_fd_ < 0) {
        out = DsuRemoteState{};
        return false;
    }

    const auto now = Clock::now();
    if (now - last_subscribe_ >= kSubscribeInterval) {
        SendSubscribeRequests(now);
    }

    auto accel_energy = [](const RemoteAccel& a) noexcept -> uint32_t {
        const int dx = static_cast<int>(a[0]) - static_cast<int>(kRestAccel[0]);
        const int dy = static_cast<int>(a[1]) - static_cast<int>(kRestAccel[1]);
        const int dz = static_cast<int>(a[2]) - static_cast<int>(kRestAccel[2]);
        return static_cast<uint32_t>(dx * dx + dy * dy + dz * dz);
    };
    bool updated_in_poll = false;
    RemoteAccel peak_accel = kRestAccel;
    uint32_t peak_energy = 0u;

    std::array<uint8_t, 256> buffer{};
    for (int i = 0; i < 64; ++i) {
        const ssize_t n = ::recv(sock_fd_, buffer.data(), buffer.size(), MSG_DONTWAIT);
        if (n <= 0) break;

        DsuRemoteState candidate;
        const auto view = std::span<const uint8_t>(buffer.data(), static_cast<size_t>(n));
        if (!ParseDsuDataPacket(view, slot_, candidate, accept_any_slot_)) continue;

        if (!candidate.connected) {
            state_ = DsuRemoteState{};
            has_packet_ = false;
            last_packet_ = now;
            updated_in_poll = false;
            continue;
        }

        if (!has_packet_ || IsNewerPacketNumber(candidate.packet_number, state_.packet_number) ||
            (now - last_packet_ >= kDisconnectTimeout)) {
            const uint32_t energy = accel_energy(candidate.accel);
            if (!updated_in_poll || energy > peak_energy) {
                peak_energy = energy;
                peak_accel = candidate.accel;
                updated_in_poll = true;
            }
            const bool minus_held = (candidate.buttons & kRemoteMinus) != 0u;
            bool minus_recenter = false;
            if (minus_held && !prev_minus_held_) {
                if (has_minus_tap_ &&
                    (now - last_minus_tap_at_ <= std::chrono::milliseconds(500))) {
                    minus_recenter = true;
                    has_minus_tap_ = false;
                } else {
                    has_minus_tap_ = true;
                    last_minus_tap_at_ = now;
                }
                minus_press_at_ = now;
            } else if (minus_held && (now - minus_press_at_ >= std::chrono::milliseconds(350))) {
                minus_recenter = true;
            }
            prev_minus_held_ = minus_held;

            if (gyro_pointer_enabled_ && !candidate.has_pointer_input) {
                if (candidate.recenter_requested || minus_recenter) {
                    gyro_norm_x_ = 0.0f;
                    gyro_norm_y_ = 0.0f;
                } else if (has_gyro_timestamp_ &&
                           candidate.motion_timestamp_us > last_gyro_timestamp_us_) {
                    const float dt = std::min(
                        0.1f,
                        static_cast<float>(candidate.motion_timestamp_us - last_gyro_timestamp_us_) *
                            1e-6f);
                    constexpr float kDeadzoneDps = 1.5f;
                    constexpr float kHalfScreenDeg = 35.0f;
                    const float yaw =
                        std::abs(candidate.gyro_yaw_dps) > kDeadzoneDps ? candidate.gyro_yaw_dps : 0.0f;
                    const float pitch = std::abs(candidate.gyro_pitch_dps) > kDeadzoneDps ?
                                            candidate.gyro_pitch_dps :
                                            0.0f;
                    // Track true physical angle beyond +/-1.0 so hitting screen edges
                    // does not introduce center drift when returning toward the TV.
                    gyro_norm_x_ += (yaw * dt) / kHalfScreenDeg;
                    gyro_norm_y_ -= (pitch * dt) / kHalfScreenDeg;
                }
                const auto [gx, gy] = NormalizedScreenToRemotePointer(gyro_norm_x_, gyro_norm_y_);
                candidate.camera_x = gx;
                candidate.camera_y = gy;
                candidate.pointing = true;
                candidate.has_pointer_input = true;
            }
            if (candidate.motion_timestamp_us != 0u) {
                last_gyro_timestamp_us_ = candidate.motion_timestamp_us;
                has_gyro_timestamp_ = true;
            }
            state_ = candidate;
            state_.accel = peak_accel;
            has_packet_ = true;
            last_packet_ = now;
        }
    }

    if (state_.connected && (now - last_packet_ >= kDisconnectTimeout)) {
        state_ = DsuRemoteState{};
        has_packet_ = false;
        has_gyro_timestamp_ = false;
        prev_minus_held_ = false;
        has_minus_tap_ = false;
    }

    out = state_;
    return state_.connected;
}

} // namespace sportscompiled::probe
