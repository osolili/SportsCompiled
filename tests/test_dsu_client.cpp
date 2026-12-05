#include "startup_probe/dsu_client.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

using namespace sportscompiled::probe;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #cond);                \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

void WriteLe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void WriteLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void WriteLeFloat(uint8_t* p, float v) {
    std::memcpy(p, &v, sizeof(v));
}

void WriteLe64(uint8_t* p, uint64_t v) {
    for (size_t i = 0; i < 8u; ++i) {
        p[i] = static_cast<uint8_t>((v >> (i * 8u)) & 0xFFu);
    }
}

std::array<uint8_t, 100> MakeServerDataPacket(uint8_t slot, uint8_t slot_state, uint8_t active,
                                              uint32_t packet_number, uint8_t buttons1,
                                              uint8_t buttons2, uint8_t home, uint8_t rx,
                                              uint8_t ry, float ax, float ay, float az,
                                              bool touch1 = false, uint16_t tx = 0,
                                              uint16_t ty = 0, uint64_t ts_us = 0,
                                              float gp = 0.0f, float gy = 0.0f,
                                              float gr = 0.0f) {
    std::array<uint8_t, 100> pkt{};
    pkt[0] = 'D';
    pkt[1] = 'S';
    pkt[2] = 'U';
    pkt[3] = 'S';
    WriteLe16(pkt.data() + 4, kDsuProtocolVersion);
    WriteLe16(pkt.data() + 6, 84u);
    WriteLe32(pkt.data() + 12, 0x12345678u);
    WriteLe32(pkt.data() + 16, kDsuMsgControllerData);
    pkt[20] = slot;
    pkt[21] = slot_state;
    pkt[22] = 2u; // Full gyro
    pkt[23] = 2u; // Bluetooth
    pkt[30] = 5u; // Battery full
    pkt[31] = active;
    WriteLe32(pkt.data() + 32, packet_number);
    pkt[36] = buttons1;
    pkt[37] = buttons2;
    pkt[38] = home;
    pkt[40] = 128u;
    pkt[41] = 128u;
    pkt[42] = rx;
    pkt[43] = ry;
    if (touch1) {
        pkt[56] = 1u;
        pkt[57] = 1u;
        WriteLe16(pkt.data() + 58, tx);
        WriteLe16(pkt.data() + 60, ty);
    }
    WriteLe64(pkt.data() + 68, ts_us);
    WriteLeFloat(pkt.data() + 76, ax);
    WriteLeFloat(pkt.data() + 80, ay);
    WriteLeFloat(pkt.data() + 84, az);
    WriteLeFloat(pkt.data() + 88, gp);
    WriteLeFloat(pkt.data() + 92, gy);
    WriteLeFloat(pkt.data() + 96, gr);
    WriteLe32(pkt.data() + 8, ComputeDsuPacketCrc32(pkt));
    return pkt;
}

int TestRequestsAndEndpointParsing() {
    const auto info = BuildDsuInfoRequest(0xAABBCCDDu);
    CHECK(std::memcmp(info.data(), "DSUC", 4) == 0);
    CHECK(ReadLe16(info.data() + 4) == kDsuProtocolVersion);
    CHECK(ReadLe16(info.data() + 6) == 12u);
    CHECK(ReadLe32(info.data() + 8) == ComputeDsuPacketCrc32(info));
    CHECK(ReadLe32(info.data() + 12) == 0xAABBCCDDu);
    CHECK(ReadLe32(info.data() + 16) == kDsuMsgControllerInfo);
    CHECK(ReadLe32(info.data() + 20) == 4u);
    CHECK(info[24] == 0u && info[25] == 1u && info[26] == 2u && info[27] == 3u);

    const auto sub = BuildDsuDataRequest(0x11223344u, 2u, false);
    CHECK(std::memcmp(sub.data(), "DSUC", 4) == 0);
    CHECK(ReadLe16(sub.data() + 6) == 12u);
    CHECK(ReadLe32(sub.data() + 8) == ComputeDsuPacketCrc32(sub));
    CHECK(ReadLe32(sub.data() + 16) == kDsuMsgControllerData);
    CHECK(sub[20] == 1u && sub[21] == 2u);

    std::string host;
    std::string port;
    CHECK(ParseDsuEndpoint("192.168.1.50", host, port));
    CHECK(host == "192.168.1.50" && port == "26760");
    CHECK(ParseDsuEndpoint("192.168.1.50:26761", host, port));
    CHECK(host == "192.168.1.50" && port == "26761");
    CHECK(ParseDsuEndpoint("[::1]:26765", host, port));
    CHECK(host == "::1" && port == "26765");
    CHECK(!ParseDsuEndpoint("host:0", host, port));
    CHECK(!ParseDsuEndpoint("host:notaport", host, port));

    uint8_t slot = 9u;
    CHECK(ParseDsuEndpointSpec("192.168.1.50/2", host, port, slot));
    CHECK(host == "192.168.1.50" && port == "26760" && slot == 2u);
    CHECK(ParseDsuEndpointSpec("192.168.1.50:26761/3", host, port, slot));
    CHECK(host == "192.168.1.50" && port == "26761" && slot == 3u);
    CHECK(!ParseDsuEndpointSpec("192.168.1.50/4", host, port, slot));
    return 0;
}

int TestPacketDecodingAndMapping() {
    // All 11 RVL-CNT-01 core buttons = 0x9F1F; flat DS4 rest accel (0, -1, 0) -> Wii (0, 0, +1).
    const auto all_buttons =
        MakeServerDataPacket(0u, 2u, 1u, 10u, 0xF9u, 0xF0u, 1u, 128u, 128u, 0.0f, -1.0f, 0.0f);
    DsuRemoteState state;
    CHECK(ParseDsuDataPacket(all_buttons, 0u, state));
    CHECK(state.connected);
    CHECK(!state.has_pointer_input);
    CHECK(state.pointing);
    CHECK(state.buttons == 0x9F1Fu);
    CHECK(state.packet_number == 10u);
    CHECK(state.accel == kRestAccel);

    // Bad CRC rejects cleanly.
    auto bad_crc = all_buttons;
    bad_crc[8] ^= 0xFFu;
    CHECK(!ParseDsuDataPacket(bad_crc, 0u, state));

    // Wrong slot rejects cleanly unless ignore_slot is requested.
    CHECK(!ParseDsuDataPacket(all_buttons, 1u, state, false));
    CHECK(ParseDsuDataPacket(all_buttons, 1u, state, true));

    // Right Stick deflected right/up moves camera_x lower (cursor right) and camera_y lower (up).
    const auto center_pkt =
        MakeServerDataPacket(0u, 2u, 1u, 11u, 0x00u, 0x40u, 0u, 128u, 128u, 0.0f, 0.0f, 1.0f);
    DsuRemoteState center;
    CHECK(ParseDsuDataPacket(center_pkt, 0u, center));
    CHECK(center.buttons == 0x0800u); // Cross (0x40) -> A

    const auto aim_pkt =
        MakeServerDataPacket(0u, 2u, 1u, 12u, 0x00u, 0x80u, 0u, 255u, 255u, 2.0f, 0.0f, -2.0f);
    DsuRemoteState aimed;
    CHECK(ParseDsuDataPacket(aim_pkt, 0u, aimed));
    CHECK(aimed.has_pointer_input);
    CHECK(aimed.buttons == 0x0400u); // Square (0x80) -> B
    CHECK(aimed.camera_x < center.camera_x);
    CHECK(aimed.camera_y < center.camera_y);
    CHECK(aimed.accel[0] == 180u && aimed.accel[1] == 76u && aimed.accel[2] == 128u);

    // Touch1 overrides stick to bottom-right quadrant.
    const auto touch_pkt = MakeServerDataPacket(0u, 2u, 1u, 13u, 0x00u, 0x00u, 0u, 128u, 128u, 0.0f,
                                                0.0f, 1.0f, true, 1920u, 942u);
    DsuRemoteState touched;
    CHECK(ParseDsuDataPacket(touch_pkt, 0u, touched));
    CHECK(touched.has_pointer_input);
    CHECK(touched.camera_x < center.camera_x);
    CHECK(touched.camera_y > center.camera_y);

    // Disconnected packet clears buttons and returns rest accel.
    const auto disc_pkt =
        MakeServerDataPacket(0u, 0u, 0u, 14u, 0xFFu, 0xFFu, 1u, 255u, 255u, 2.0f, 2.0f, 2.0f);
    DsuRemoteState disconnected;
    CHECK(ParseDsuDataPacket(disc_pkt, 0u, disconnected));
    CHECK(!disconnected.connected);
    CHECK(disconnected.buttons == 0u);
    CHECK(disconnected.accel == kRestAccel);
    return 0;
}

int TestUdpLoopbackHandshake() {
    const int srv = ::socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(srv >= 0);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(srv, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);

    socklen_t addr_len = sizeof(addr);
    CHECK(::getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &addr_len) == 0);
    const uint16_t port = ntohs(addr.sin_port);

    DsuClient client;
    CHECK(client.Open("127.0.0.1:" + std::to_string(port), 0u, false));

    // Verify both DSUC info and data subscription arrive cleanly.
    sockaddr_in peer{};
    socklen_t peer_len = sizeof(peer);
    bool saw_info = false;
    bool saw_sub = false;
    for (int i = 0; i < 2; ++i) {
        pollfd pfd{srv, POLLIN, 0};
        CHECK(::poll(&pfd, 1, 1000) == 1);
        std::array<uint8_t, 128> req{};
        peer_len = sizeof(peer);
        const ssize_t n = ::recvfrom(srv, req.data(), req.size(), 0,
                                     reinterpret_cast<sockaddr*>(&peer), &peer_len);
        CHECK(n == 28);
        CHECK(std::memcmp(req.data(), "DSUC", 4) == 0);
        CHECK(ReadLe32(req.data() + 8) ==
              ComputeDsuPacketCrc32({req.data(), static_cast<size_t>(n)}));
        const uint32_t msg = ReadLe32(req.data() + 16);
        if (msg == kDsuMsgControllerInfo) saw_info = true;
        if (msg == kDsuMsgControllerData) saw_sub = true;
    }
    CHECK(saw_info && saw_sub);

    // Send packet #2 (A+B pressed + swing accel) and stale packet #1.
    const auto p2 =
        MakeServerDataPacket(0u, 2u, 1u, 2u, 0x00u, 0xC0u, 0u, 128u, 128u, 1.5f, -1.0f, 0.5f);
    const auto p1 =
        MakeServerDataPacket(0u, 2u, 1u, 1u, 0x00u, 0x00u, 0u, 128u, 128u, 0.0f, 0.0f, 1.0f);
    CHECK(::sendto(srv, p2.data(), p2.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p2.size()));
    CHECK(::sendto(srv, p1.data(), p1.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p1.size()));

    DsuRemoteState state;
    CHECK(client.Poll(state));
    CHECK(state.connected);
    CHECK(state.packet_number == 2u);
    CHECK(state.buttons == 0x0C00u); // A + B

    // Disconnect packet clears live state.
    const auto p3 =
        MakeServerDataPacket(0u, 0u, 0u, 3u, 0x00u, 0x30u, 0u, 128u, 128u, 0.0f, 0.0f, 1.0f);
    CHECK(::sendto(srv, p3.data(), p3.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p3.size()));
    CHECK(!client.Poll(state));
    CHECK(!state.connected && state.buttons == 0u && state.accel == kRestAccel);

    client.Close();
    ::close(srv);
    return 0;
}

int TestGyroPointerAndRecenter() {
    const int srv = ::socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(srv >= 0);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(srv, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);

    socklen_t addr_len = sizeof(addr);
    CHECK(::getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &addr_len) == 0);
    const uint16_t port = ntohs(addr.sin_port);

    DsuClient client;
    client.SetGyroPointerEnabled(true);
    CHECK(client.OpenSpec("127.0.0.1:" + std::to_string(port) + "/1"));

    sockaddr_in peer{};
    socklen_t peer_len = sizeof(peer);
    for (int i = 0; i < 2; ++i) {
        pollfd pfd{srv, POLLIN, 0};
        CHECK(::poll(&pfd, 1, 1000) == 1);
        std::array<uint8_t, 128> req{};
        peer_len = sizeof(peer);
        CHECK(::recvfrom(srv, req.data(), req.size(), 0, reinterpret_cast<sockaddr*>(&peer),
                         &peer_len) == 28);
    }

    const auto p1 = MakeServerDataPacket(1u, 2u, 1u, 1u, 0u, 0u, 0u, 128u, 128u, 0.0f, 0.0f, 1.0f,
                                         false, 0u, 0u, 1000000ULL, 0.0f, 0.0f, 0.0f);
    CHECK(::sendto(srv, p1.data(), p1.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p1.size()));
    DsuRemoteState s1;
    CHECK(client.Poll(s1));

    // Yaw right (+70 deg/s for 0.1s -> +0.2 norm_x -> cursor moves right, camera_x drops).
    const auto p2 = MakeServerDataPacket(1u, 2u, 1u, 2u, 0u, 0u, 0u, 128u, 128u, 0.0f, 0.0f, 1.0f,
                                         false, 0u, 0u, 1100000ULL, 25.0f, 70.0f, 0.0f);
    CHECK(::sendto(srv, p2.data(), p2.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p2.size()));
    DsuRemoteState s2;
    CHECK(client.Poll(s2));
    CHECK(s2.has_pointer_input);
    CHECK(s2.camera_x < s1.camera_x && s2.camera_y < s1.camera_y);

    // 1+2 (0x30 in buttons2) also recenters gyro cursor back to neutral center.
    const auto p3 = MakeServerDataPacket(1u, 2u, 1u, 3u, 0u, 0x30u, 0u, 128u, 128u, 0.0f, 0.0f,
                                         1.0f, false, 0u, 0u, 1150000ULL, 0.0f, 0.0f, 0.0f);
    CHECK(::sendto(srv, p3.data(), p3.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p3.size()));
    DsuRemoteState s3;
    CHECK(client.Poll(s3));
    CHECK(s3.camera_x == s1.camera_x && s3.camera_y == s1.camera_y);

    // Double-tapping Minus (0x01 in buttons1) also recenters gyro cursor on single-touch screens.
    const auto p4 = MakeServerDataPacket(1u, 2u, 1u, 4u, 0u, 0u, 0u, 128u, 128u, 0.0f, 0.0f,
                                         1.0f, false, 0u, 0u, 1200000ULL, 25.0f, 70.0f, 0.0f);
    const auto p5 = MakeServerDataPacket(1u, 2u, 1u, 5u, 0u, 0u, 0u, 128u, 128u, 0.0f, 0.0f,
                                         1.0f, false, 0u, 0u, 1300000ULL, 25.0f, 70.0f, 0.0f);
    CHECK(::sendto(srv, p4.data(), p4.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p4.size()));
    CHECK(client.Poll(s3));
    CHECK(::sendto(srv, p5.data(), p5.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(p5.size()));
    CHECK(client.Poll(s3));
    CHECK(s3.camera_x < s1.camera_x);

    const auto m1 = MakeServerDataPacket(1u, 2u, 1u, 6u, 0x01u, 0u, 0u, 128u, 128u, 0.0f, 0.0f,
                                         1.0f, false, 0u, 0u, 1350000ULL, 0.0f, 0.0f, 0.0f);
    const auto m0 = MakeServerDataPacket(1u, 2u, 1u, 7u, 0x00u, 0u, 0u, 128u, 128u, 0.0f, 0.0f,
                                         1.0f, false, 0u, 0u, 1400000ULL, 0.0f, 0.0f, 0.0f);
    const auto m2 = MakeServerDataPacket(1u, 2u, 1u, 8u, 0x01u, 0u, 0u, 128u, 128u, 0.0f, 0.0f,
                                         1.0f, false, 0u, 0u, 1450000ULL, 0.0f, 0.0f, 0.0f);
    CHECK(::sendto(srv, m1.data(), m1.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(m1.size()));
    CHECK(client.Poll(s3));
    CHECK(::sendto(srv, m0.data(), m0.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(m0.size()));
    CHECK(client.Poll(s3));
    CHECK(::sendto(srv, m2.data(), m2.size(), 0, reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(m2.size()));
    CHECK(client.Poll(s3));
    CHECK(s3.camera_x == s1.camera_x && s3.camera_y == s1.camera_y);

    // Turning far past the left edge (-105 deg in 0.1s ticks) then returning +105 deg
    // must land back on dead center rather than drifting right from wall clamping.
    uint32_t pkt_num = 9u;
    uint64_t ts_us = 1500000ULL;
    for (int i = 0; i < 15; ++i) {
        ts_us += 100000ULL;
        const auto turn_left = MakeServerDataPacket(1u, 2u, 1u, pkt_num++, 0u, 0u, 0u, 128u, 128u,
                                                    0.0f, -1.0f, 0.0f, false, 0u, 0u, ts_us, 0.0f,
                                                    -70.0f, 0.0f);
        CHECK(::sendto(srv, turn_left.data(), turn_left.size(), 0,
                       reinterpret_cast<const sockaddr*>(&peer),
                       peer_len) == static_cast<ssize_t>(turn_left.size()));
        CHECK(client.Poll(s3));
    }
    CHECK(s3.camera_x > s1.camera_x);
    for (int i = 0; i < 15; ++i) {
        ts_us += 100000ULL;
        const auto turn_right = MakeServerDataPacket(1u, 2u, 1u, pkt_num++, 0u, 0u, 0u, 128u, 128u,
                                                     0.0f, -1.0f, 0.0f, false, 0u, 0u, ts_us, 0.0f,
                                                     70.0f, 0.0f);
        CHECK(::sendto(srv, turn_right.data(), turn_right.size(), 0,
                       reinterpret_cast<const sockaddr*>(&peer),
                       peer_len) == static_cast<ssize_t>(turn_right.size()));
        CHECK(client.Poll(s3));
    }
    CHECK(s3.camera_x == s1.camera_x && s3.camera_y == s1.camera_y);

    // Burst of packets inside one Poll() preserves the strongest swing accel peak.
    const auto swing_peak = MakeServerDataPacket(1u, 2u, 1u, pkt_num++, 0u, 0u, 0u, 128u, 128u,
                                                 3.0f, -1.0f, 0.0f, false, 0u, 0u, ts_us + 5000ULL);
    const auto swing_tail = MakeServerDataPacket(1u, 2u, 1u, pkt_num++, 0u, 0u, 0u, 128u, 128u,
                                                 0.0f, -1.0f, 0.0f, false, 0u, 0u, ts_us + 10000ULL);
    CHECK(::sendto(srv, swing_peak.data(), swing_peak.size(), 0,
                   reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(swing_peak.size()));
    CHECK(::sendto(srv, swing_tail.data(), swing_tail.size(), 0,
                   reinterpret_cast<const sockaddr*>(&peer),
                   peer_len) == static_cast<ssize_t>(swing_tail.size()));
    CHECK(client.Poll(s3));
    CHECK(s3.accel[0] == 206u);

    client.Close();
    ::close(srv);
    return 0;
}

} // namespace

int main() {
    if (TestRequestsAndEndpointParsing() != 0) return 1;
    if (TestPacketDecodingAndMapping() != 0) return 1;
    if (TestUdpLoopbackHandshake() != 0) return 1;
    if (TestGyroPointerAndRecenter() != 0) return 1;
    return 0;
}
