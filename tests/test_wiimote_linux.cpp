#include "startup_probe/wiimote_linux.h"

#include <array>
#include <cstdio>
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
    return 0;
}

int TestFailedSetupClosesDevice() {
    WiimoteClient client;
    CHECK(!client.Open("/dev/full", 1));
    CHECK(!client.IsConnected());
    CHECK(client.DevicePath().empty());
    CHECK(client.PeerDescription().empty());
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

    const auto l2cap = BuildWiimoteInitSequence(0u, true);
    CHECK(l2cap.size() == hid.size());
    CHECK((l2cap[0] == std::vector<uint8_t>{0xA2u, 0x11u, 0x10u}));
    CHECK(l2cap[6].size() == 23u && l2cap[6][0] == 0xA2u);
    return 0;
}

} // namespace

int main() {
    if (TestSpecAndUeventParsing() != 0) return 1;
    if (TestHidReportParsing() != 0) return 1;
    if (TestFailedSetupClosesDevice() != 0) return 1;
    if (TestInitSequence() != 0) return 1;
    return 0;
}
