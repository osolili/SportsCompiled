#include "startup_probe/wiimote_linux.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

namespace {

using namespace sportscompiled::probe;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK failed at line %d: %s\n", __LINE__, #cond);                \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

int TestSpecAndUeventParsing() {
    WiimoteTransport transport{};
    std::string target;

    CHECK(ParseWiimoteSpec("", transport, target));
    CHECK(transport == WiimoteTransport::AutoHidraw && target == "auto");
    CHECK(ParseWiimoteSpec("auto", transport, target));
    CHECK(transport == WiimoteTransport::AutoHidraw);
    CHECK(ParseWiimoteSpec("/dev/hidraw4", transport, target));
    CHECK(transport == WiimoteTransport::HidrawPath && target == "/dev/hidraw4");
    CHECK(ParseWiimoteSpec("00:1E:A9:12:34:56", transport, target));
    CHECK(transport == WiimoteTransport::BluezL2capMac && target == "00:1E:A9:12:34:56");
    CHECK(!ParseWiimoteSpec("not-a-wiimote", transport, target));

    std::array<uint8_t, 6> bdaddr{};
    CHECK(ParseBluetoothMac("00:1E:A9:12:34:56", bdaddr));
    CHECK((bdaddr == std::array<uint8_t, 6>{0x56u, 0x34u, 0x12u, 0xA9u, 0x1Eu, 0x00u}));

    CHECK(IsWiiRemoteHidrawUevent("DRIVER=wiimote\nHID_ID=0005:0000057E:00000306\n"));
    CHECK(IsWiiRemoteHidrawUevent("HID_ID=0005:0000057E:00000330\nHID_NAME=Nintendo RVL-CNT-01-TR\n"));
    CHECK(!IsWiiRemoteHidrawUevent("HID_ID=0005:0000046D:0000B019\nHID_NAME=Logitech Mouse\n"));
    return 0;
}

int TestHidReportParsing() {
    const auto below = CameraForPointer(0, 0, false);
    const auto above = CameraForPointer(0, 0, true);
    CHECK(below.x == 512 && below.y == 204 && above.x == 512 && above.y == 460);
    const auto top_left = CameraForPointer(-1, -1, true);
    const auto bottom_right = CameraForPointer(1, 1, true);
    CHECK(top_left.x == 757 && top_left.y == 215 && bottom_right.x == 266 && bottom_right.y == 706);
    const auto top_right = CameraForPointer(1, -1, false);
    const auto bottom_left = CameraForPointer(-1, 1, false);
    CHECK(top_right.x == 348 && top_right.y == 40 && bottom_left.x == 675 && bottom_left.y == 368);

    const std::array<uint8_t, 7> l2cap_r31{0xA1, 0x31, 0x10, 0x08, 91, 189, 154};
    WiimoteSample s31;
    CHECK(ParseWiimoteHidReport(l2cap_r31, s31));
    CHECK(s31.buttons == 0x0810 && s31.has_accel && !s31.has_ir);
    CHECK((s31.accel == RemoteAccel{91, 189, 154}));
    CHECK(ParseWiimoteHidReport(std::span(l2cap_r31).subspan(1), s31));
    CHECK(!ParseWiimoteHidReport(std::span(l2cap_r31).first(6), s31));

    // Report 0x33 with A+B (0x0C00 -> LE 0x00, 0x0C), accel (0x82, 0x7E, 0x9B), and 1 visible IR dot.
    const std::array<uint8_t, 18> hidraw_r33{
        0x33u, 0x00u, 0x0Cu, 0x82u, 0x7Eu, 0x9Bu,
        0xD0u, 0x80u, 0x54u, 0xFFu, 0xFFu, 0xFFu,
        0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};
    WiimoteSample s33;
    CHECK(ParseWiimoteHidReport(hidraw_r33, s33));
    CHECK(s33.buttons == 0x0C00u);
    CHECK(s33.has_accel && s33.accel[0] == 0x82u && s33.accel[1] == 0x7Eu && s33.accel[2] == 0x9Bu);
    CHECK(s33.has_ir && s33.ir_visible);
    CHECK(s33.raw_ir[0] == 0xD0u && s33.raw_ir[1] == 0x80u && s33.raw_ir[2] == 0x54u);
    CHECK(ReadIrDots(s33.raw_ir).count == 1);
    const auto pair = ReadIrDots({
        0xD0, 0x80, 0x54, 0x30, 0x80, 0x64,  // x = 464 and 560, y = 384
        0x30, 0x80, 0x61, 0xFF, 0xFF, 0xFF,  // duplicate and absent
    });
    CHECK(pair.count == 2);
    CHECK((pair.dots[0] == IrDot{464, 384} && pair.dots[1] == IrDot{560, 384}));
    CHECK(ReadIrDots({}).count == 0);
    CHECK(ReadIrDots({0xFF, 0x80, 0x74, 0, 0, 0xC4, 0xFF, 0xFF, 0xFF}).count == 0);

    // L2CAP 0xA1 prefix is stripped cleanly; 0x30 checks button masking.
    const std::array<uint8_t, 4> l2cap_r30{0xA1u, 0x30u, 0x1Fu, 0xFFu};
    WiimoteSample s30;
    CHECK(ParseWiimoteHidReport(l2cap_r30, s30));
    CHECK(s30.buttons == 0x9F1Fu);
    CHECK(!s30.has_accel && !s30.has_ir);

    // Report 0x37 basic IR converts first visible dot cleanly.
    std::array<uint8_t, 22> hidraw_r37{};
    hidraw_r37.fill(0xFFu);
    hidraw_r37[0] = 0x37u;
    hidraw_r37[1] = 0x08u; // Up
    hidraw_r37[2] = 0x08u; // A
    hidraw_r37[3] = 0x80u;
    hidraw_r37[4] = 0x80u;
    hidraw_r37[5] = 0x9Au;
    hidraw_r37[6] = 0xD0u; // x0
    hidraw_r37[7] = 0x80u; // y0
    hidraw_r37[8] = 0x5Fu; // y0_hi=01, x0_hi=01 -> Extended 0x54, dot1 invisible (0xF)
    WiimoteSample s37;
    CHECK(ParseWiimoteHidReport(hidraw_r37, s37));
    CHECK(s37.buttons == 0x0808u && s37.has_ir && s37.ir_visible);
    CHECK(s37.raw_ir[0] == 0xD0u && s37.raw_ir[1] == 0x80u && s37.raw_ir[2] == 0x54u);
    CHECK(s37.raw_ir[3] == 0xFFu);
    CHECK(!s37.has_nunchuk);
    const std::array<uint8_t, 6> extension{140, 120, 128, 154, 183, 0};
    std::copy(extension.begin(), extension.end(), hidraw_r37.begin() + 16);
    hidraw_r37[8] = 0x56;
    hidraw_r37[9] = 0x30;
    hidraw_r37[10] = 0x80;
    CHECK(ParseWiimoteHidReport(hidraw_r37, s37));
    CHECK(s37.has_nunchuk && s37.nunchuk == extension && ReadIrDots(s37.raw_ir).count == 2);
    CHECK(!ParseWiimoteHidReport(std::span(hidraw_r37).first(21), s37));
    std::array<uint8_t, 23> l2cap_r35{0xA1, 0x35, 0, 12, 128, 160, 128};
    CHECK(ParseWiimoteHidReport(l2cap_r35, s37) && !s37.has_nunchuk);
    std::copy(extension.begin(), extension.end(), l2cap_r35.begin() + 7);
    CHECK(ParseWiimoteHidReport(l2cap_r35, s37) && !s37.has_ir);
    CHECK(s37.has_nunchuk && s37.nunchuk == extension && s37.accel[1] == 160);
    CHECK(!ParseWiimoteHidReport(std::span(l2cap_r35).first(22), s37));
    return 0;
}

int TestFailedSetupClosesDevice() {
    WiimoteClient client;
    client.EnableRumble();
    CHECK(!client.PulseRumble());
    CHECK(!client.Open("/dev/full", 1));
    CHECK(!client.IsConnected());
    CHECK(client.DevicePath().empty());
    CHECK(client.PeerDescription().empty());
    CHECK(!client.Open("/dev/null", 0, {"/dev/null"}));
    CHECK(!client.Open("/dev/../dev/null", 0, {"/dev/null"}));
    CHECK(!client.Open("AA-BB-CC-DD-EE-FF", 0, {"aa:bb:cc:dd:ee:ff"}));
    CHECK(client.Open("/dev/null", 1));
    CHECK(client.IsConnected());
    return 0;
}

int TestInitSequence() {
    const auto hid = BuildWiimoteInitSequence(1u, false);
    CHECK(hid.size() == 9u);
    CHECK((hid[0] == std::vector<uint8_t>{0x11u, 0x20u})); // Player 2 LED
    CHECK((hid.back() == std::vector<uint8_t>{0x12u, 0x04u, 0x33u}));
    CHECK(hid[6].size() == 22u && hid[6][0] == 0x16u && hid[6][6] == 0x03u);
    CHECK(BuildWiimoteInitSequence(4)[0][1] == 0x30);
    CHECK(BuildWiimoteInitSequence(5)[0][1] == 0xC0);
    CHECK((BuildWiimoteInitSequence(5, false, WiimoteInput::Motion) ==
           std::vector<std::vector<uint8_t>>{{0x11, 0xC0}, {0x13, 0}, {0x1A, 0}, {0x12, 4, 0x31}}));
    CHECK((BuildWiimoteInitSequence(4, true, WiimoteInput::Motion).back() ==
           std::vector<uint8_t>{0xA2, 0x12, 4, 0x31}));

    const auto l2cap = BuildWiimoteInitSequence(0u, true);
    CHECK(l2cap.size() == hid.size());
    CHECK((l2cap[0] == std::vector<uint8_t>{0xA2u, 0x11u, 0x10u}));
    CHECK(l2cap[6].size() == 23u && l2cap[6][0] == 0xA2u);
    const auto boxing = BuildWiimoteInitSequence(0, false, WiimoteInput::Nunchuk);
    CHECK(boxing.size() == 11);
    CHECK((std::vector<uint8_t>(boxing[1].begin(), boxing[1].begin() + 7) ==
           std::vector<uint8_t>{0x16, 4, 0xA4, 0, 0xF0, 1, 0x55}));
    CHECK((std::vector<uint8_t>(boxing[2].begin(), boxing[2].begin() + 7) ==
           std::vector<uint8_t>{0x16, 4, 0xA4, 0, 0xFB, 1, 0}));
    CHECK(boxing[8][4] == 0x33 && boxing[8][6] == 1);
    CHECK((boxing.back() == std::vector<uint8_t>{0x12, 4, 0x37}));
    return 0;
}

int TestReportRecovery() {
    // Exercise actual nonblocking reads and writes without a Bluetooth
    // adapter. A separate UHID test also involves the Linux kernel driver.
    for (auto input : {WiimoteInput::Motion, WiimoteInput::MotionAndIr, WiimoteInput::Nunchuk}) {
        const int peer = ::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        CHECK(peer >= 0 && !::grantpt(peer) && !::unlockpt(peer));
        const auto* path = ::ptsname(peer);
        CHECK(path);
        const int terminal = ::open(path, O_RDWR | O_NOCTTY);
        termios settings{};
        CHECK(terminal >= 0 && !::tcgetattr(terminal, &settings));
        ::cfmakeraw(&settings);
        CHECK(!::tcsetattr(terminal, TCSANOW, &settings));
        WiimoteClient remote;
        CHECK(remote.Open(path, 0, {}, input));
        remote.EnableRumble();
        CHECK(!remote.PulseRumble());
        std::vector<uint8_t> init;
        for (const auto& cmd : BuildWiimoteInitSequence(0, false, input))
            init.insert(init.end(), cmd.begin(), cmd.end());
        auto received = [&](const std::vector<uint8_t>& expected) {
            std::vector<uint8_t> actual(expected.size());
            for (size_t i = 0; i < actual.size();) {
                pollfd p{peer, POLLIN, 0};
                if (::poll(&p, 1, 500) != 1) return false;
                const auto n = ::read(peer, actual.data() + i, actual.size() - i);
                if (n <= 0) return false;
                i += static_cast<size_t>(n);
            }
            return actual == expected;
        };
        CHECK(received(init));
        std::vector<WiimoteSample> reports;
        auto feed = [&](const std::vector<uint8_t>& bytes) {
            if (::write(peer, bytes.data(), bytes.size()) != static_cast<ssize_t>(bytes.size())) return false;
            pollfd p{terminal, POLLIN, 0};
            return ::poll(&p, 1, 500) == 1;
        };
        std::vector<uint8_t> valid(22, 0x80);
        valid[0] = init.back();
        valid[1] = valid[2] = 0;
        CHECK(feed(valid) && remote.Poll(reports) && reports.size() == 1 && reports.front().has_accel);
        CHECK(feed({0x20, 0, 0, 0x10, 0, 0, 0x90}) && !remote.Poll(reports));
        CHECK(feed({0x30, 0, 0x0C}) && !remote.Poll(reports));
        CHECK(reports.empty()); // No stale sample, A+B or false swing.
        ::usleep(60000);
        CHECK(!remote.Poll(reports));
        CHECK(received({0x12, 4, valid[0]}));
        pollfd p{peer, POLLIN, 0};
        CHECK(::poll(&p, 1, 0) == 0); // Coalesced into one command.
        valid[3] = 193;
        CHECK(feed(valid) && remote.Poll(reports) && reports.front().accel[0] == 193);
        remote.Close();
        ::close(terminal);
        ::close(peer);
    }
    return 0;
}

} // namespace

int main() {
    if (TestSpecAndUeventParsing() != 0) return 1;
    if (TestHidReportParsing() != 0) return 1;
    if (TestFailedSetupClosesDevice() != 0) return 1;
    if (TestInitSequence() != 0) return 1;
    if (TestReportRecovery() != 0) return 1;
    return 0;
}
