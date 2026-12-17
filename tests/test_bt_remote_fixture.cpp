#include "hle/bt_hci_device.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

using namespace sportscompiled::hle;
using Bytes = std::vector<uint8_t>;

constexpr std::array<uint8_t, 6> kAddress{0x01, 0x00, 0x00, 0xA9, 0x1E, 0x00};
constexpr uint16_t kHandle = 0x000B;
constexpr uint8_t kEvents = BtHciDevice::kEpEvents;
constexpr uint8_t kIn = BtHciDevice::kEpAclIn;
constexpr uint8_t kOut = BtHciDevice::kEpAclOut;

void PutLe16(Bytes& bytes, uint16_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8u));
}

uint16_t Le16(const Bytes& b, size_t offset) {
    return b.at(offset) | (b.at(offset + 1u) << 8u);
}

class Fixture {
public:
    BtHciDevice dev;

    explicit Fixture(bool enabled = true, size_t remote_count = 1u, bool nunchuk = false) {
        dev.EnableRemoteFixture(enabled, remote_count);
        if (nunchuk) dev.EnableNunchuk(0);
        dev.Open();
    }

    void Hci(uint16_t code, Bytes payload = {}) {
        Bytes command;
        PutLe16(command, code);
        command.push_back(static_cast<uint8_t>(payload.size()));
        command.insert(command.end(), payload.begin(), payload.end());
        ram[0x60] = 0x20;
        ram[0x64] = static_cast<uint8_t>(command.size());
        ram[0x65] = static_cast<uint8_t>(command.size() >> 8u);
        Vec(0, 0x60, 1);
        Vec(4, 0x64, 2);
        Vec(6, 0x100, command.size());
        std::copy(command.begin(), command.end(), ram.begin() + 0x100);
        const auto result = dev.Ioctlv(BtHciDevice::kUsbCtrlMsg, 6, 1, 0x08, 0, 0, false,
                                       memory, completions);
        assert(result.ios_return == 0 && result.callback_result == static_cast<int>(command.size()));
    }

    void AddrHci(uint16_t code, const Bytes& rest) {
        Bytes payload(kAddress.begin(), kAddress.end());
        payload.insert(payload.end(), rest.begin(), rest.end());
        Hci(code, payload);
    }

    void SendAclHandle(uint16_t handle, uint16_t cid, Bytes body, size_t split = 0u) {
        Bytes l2cap;
        PutLe16(l2cap, static_cast<uint16_t>(body.size()));
        PutLe16(l2cap, cid);
        l2cap.insert(l2cap.end(), body.begin(), body.end());
        if (split != 0u) {
            assert(split < l2cap.size());
            FragmentHandle(handle, 0x2000, std::span{l2cap}.first(split));
            FragmentHandle(handle, 0x1000, std::span{l2cap}.subspan(split));
        } else {
            FragmentHandle(handle, 0x2000, l2cap);
        }
    }

    void SendAcl(uint16_t cid, Bytes body, size_t split = 0u) {
        SendAclHandle(kHandle, cid, std::move(body), split);
    }

    void FragmentHandle(uint16_t handle, uint16_t flags, std::span<const uint8_t> body) {
        Bytes packet;
        PutLe16(packet, handle | flags);
        PutLe16(packet, static_cast<uint16_t>(body.size()));
        packet.insert(packet.end(), body.begin(), body.end());
        std::copy(packet.begin(), packet.end(), ram.begin() + 0x100);
        const auto result = Transfer(kOut, packet.size(), 0x100, false);
        assert(result.ios_return == 0 && result.callback_result == static_cast<int>(packet.size()));
    }

    void SignalHandle(uint16_t handle, uint8_t code, uint8_t id, Bytes body) {
        Bytes signal{code, id};
        PutLe16(signal, static_cast<uint16_t>(body.size()));
        signal.insert(signal.end(), body.begin(), body.end());
        SendAclHandle(handle, 1, signal);
    }

    void Signal(uint8_t code, uint8_t id, Bytes body) {
        SignalHandle(kHandle, code, id, std::move(body));
    }

    Bytes Poll(uint8_t endpoint) {
        // Post only the requested endpoint. This also verifies HCI completion
        // precedence when credit events and ACL replies are both available.
        assert(endpoint == kEvents || endpoint == kIn);
        const uint32_t dest = endpoint == kEvents ? 0x300u : 0x700u;
        bool& held = endpoint == kEvents ? held_event : held_acl;
        if (!held) {
            const auto outcome = Transfer(endpoint, 512, dest, true);
            assert(outcome.ios_return == 0 && !outcome.invoke_callback && completions.empty());
            held = true;
        }
        BtAsyncCompletion completion;
        if (!dev.PopReadyCompletion(completion, memory)) {
            return {};
        }
        assert(completion.callback == endpoint && completion.result >= 2);
        held = false;
        return {ram.begin() + dest, ram.begin() + dest + completion.result};
    }

    Bytes Event(uint8_t code) {
        const Bytes bytes = Poll(kEvents);
        assert(bytes.size() >= 2 && bytes[0] == code && bytes[1] == bytes.size() - 2u);
        return {bytes.begin() + 2, bytes.end()};
    }

    void Complete(uint16_t opcode, Bytes response) {
        auto body = Event(0x0E);
        assert(body.size() >= 3 && body[0] == 1 && Le16(body, 1) == opcode);
        assert(Bytes(body.begin() + 3, body.end()) == response);
    }

    void Status(uint16_t opcode, uint8_t status = 0u) {
        assert((Event(0x0F) == Bytes{status, 1, static_cast<uint8_t>(opcode),
                                    static_cast<uint8_t>(opcode >> 8)}));
    }

    void Credits(uint8_t packets = 1u, uint16_t handle = kHandle) {
        assert((Event(0x13) == Bytes{1, static_cast<uint8_t>(handle),
                                     static_cast<uint8_t>(handle >> 8u), packets, 0}));
    }

    Bytes Data(uint16_t cid, uint16_t handle = kHandle) {
        const auto bytes = Poll(kIn);
        assert(bytes.size() >= 8 && Le16(bytes, 0) == (0x2000u | handle));
        assert(Le16(bytes, 2) == bytes.size() - 4u && Le16(bytes, 4) == bytes.size() - 8u);
        assert(Le16(bytes, 6) == cid);
        return {bytes.begin() + 8, bytes.end()};
    }

private:
    std::array<uint8_t, 0x1000> ram{};
    std::vector<BtAsyncCompletion> completions;
    bool held_event = false;
    bool held_acl = false;

    static bool Read(uint32_t address, uint8_t* dst, size_t size, void* ptr) {
        auto& self = *static_cast<Fixture*>(ptr);
        assert(address <= self.ram.size() && size <= self.ram.size() - address);
        std::memcpy(dst, self.ram.data() + address, size);
        return true;
    }

    static bool Write(uint32_t address, const uint8_t* src, size_t size, void* ptr) {
        auto& self = *static_cast<Fixture*>(ptr);
        assert(address <= self.ram.size() && size <= self.ram.size() - address);
        std::memcpy(self.ram.data() + address, src, size);
        return true;
    }

    void Be32(size_t address, uint32_t value) {
        for (size_t i = 0; i < 4u; ++i) {
            ram.at(address + i) = static_cast<uint8_t>(value >> (24u - 8u * i));
        }
    }

    void Vec(size_t index, uint32_t address, uint32_t size) {
        Be32(0x08 + 8 * index, address);
        Be32(0x0C + 8 * index, size);
    }

    BtTransferOutcome Transfer(uint8_t ep, size_t size, uint32_t dest, bool async) {
        ram[0x60] = ep;
        ram[0x64] = static_cast<uint8_t>(size >> 8u);
        ram[0x65] = static_cast<uint8_t>(size);
        Vec(0, 0x60, 1);
        Vec(1, 0x64, 2);
        Vec(2, dest, size);
        const uint32_t cmd = ep == kEvents ? BtHciDevice::kUsbIntrMsg : BtHciDevice::kUsbBlkMsg;
        return dev.Ioctlv(cmd, 2, 1, 0x08, ep, 0, async, memory, completions);
    }

    const BtGuestMemory memory{this, &Read, &Write};
};

void TestOptInAndSysconf() {
    constexpr char name[] = "Nintendo RVL-CNT-01";
    std::array<uint8_t, 0x461> expected{};
    expected[0] = 1;
    for (const size_t slot : {0x001u, 0x2BDu}) {
        std::reverse_copy(kAddress.begin(), kAddress.end(), expected.begin() + slot);
        std::memcpy(expected.data() + slot + 6u, name, sizeof(name));
    }
    assert(BtHciDevice::RemoteDeviceInfo() == expected);

    Fixture disabled(false);
    disabled.Hci(0x0C0D, {0, 0, 0, 0, 0, 0, 1});
    disabled.Complete(0x0C0D, {0, 16, 0, 0, 0});
    disabled.Hci(0x0C1A, {2});
    disabled.Complete(0x0C1A, {0});
    assert(disabled.Poll(kEvents).empty());
}

void AcceptRemoteConnection(Fixture& bt) {
    bt.Hci(0x0C1A, {2}); // inquiry scan is not needed for pre-registered remotes
    bt.Complete(0x0C1A, {0});
    const auto request = bt.Event(0x04);
    assert((request == Bytes{1, 0, 0, 0xA9, 0x1E, 0, 0x04, 0x25, 0, 1}));
    bt.AddrHci(0x0409, {0});
    bt.Status(0x0409);
    assert((bt.Event(0x12) == Bytes{0, 1, 0, 0, 0xA9, 0x1E, 0, 0}));
    assert((bt.Event(0x03) == Bytes{0, 0x0B, 0, 1, 0, 0, 0xA9, 0x1E, 0, 1, 0}));
}

void ConfigureRemoteChannels(Fixture& bt) {
    for (uint8_t channel = 0; channel < 2; ++channel) {
        const uint8_t local_cid = 0x40 + channel;
        const uint8_t guest_cid = 0x60 + channel;
        const auto connect = bt.Data(1);
        assert(connect[0] == 2 && connect[2] == 4 && connect[4] == 0x11 + channel * 2 &&
               Le16(connect, 6) == local_cid);
        bt.Signal(3, connect[1], {guest_cid, 0, local_cid, 0, 0, 0, 0, 0});
        bt.Credits();
        const auto configure = bt.Data(1);
        assert(configure[0] == 4 && Le16(configure, 4) == guest_cid);
        bt.Signal(4, 0xC0, {local_cid, 0, 0, 0, 1, 2, 0x00, 0x02});
        bt.Signal(5, configure[1], {local_cid, 0, 0, 0, 0, 0});
        bt.Credits(2);
        assert((bt.Data(1) == Bytes{5, 0xC0, 6, 0, guest_cid, 0, 0, 0, 0, 0}));
    }
    assert((bt.Data(0x61) == Bytes{0xA1, 0x30, 0, 0}));
}

Bytes IrReport(uint16_t buttons = 0, std::initializer_list<uint8_t> dots = {},
               std::array<uint8_t, 3> accel = {0x80, 0x80, 0x9A}) {
    Bytes report{0xA1, 0x33};
    PutLe16(report, buttons);
    report.insert(report.end(), accel.begin(), accel.end());
    report.insert(report.end(), dots);
    report.resize(19u, 0xFF);
    return report;
}

void ConfigureInputReport(Fixture& bt, uint8_t command, Bytes data, uint16_t buttons = 0u) {
    Bytes request{0xA2, command};
    request.insert(request.end(), data.begin(), data.end());
    bt.SendAcl(0x41, request);
    bt.Credits();
    Bytes response{0xA1, 0x22};
    PutLe16(response, buttons);
    response.insert(response.end(), {command, 0u});
    assert(bt.Data(0x61) == response);
}

void TestPairSetupAndInput() {
    Fixture bt;
    bt.Hci(0x0C03);
    bt.Complete(0x0C03, {0});
    bt.Hci(0x0C0D, {0, 0, 0, 0, 0, 0, 1});
    const auto keys = bt.Event(0x15);
    assert(keys.size() == 23 && keys[0] == 1 &&
           std::equal(kAddress.begin(), kAddress.end(), keys.begin() + 1));
    const Bytes key(keys.begin() + 7, keys.end());
    bt.Complete(0x0C0D, {0, 1, 0, 1, 0});
    assert(bt.Poll(kEvents).empty());
    // The pinned Rev 1 WUD imports keys, installs the BCM2045 runtime
    // patch for revision 167 and then resets HCI before enabling page scan.
    bt.Hci(0x0C03);
    bt.Complete(0x0C03, {0});
    AcceptRemoteConnection(bt);

    bt.Hci(0x0411, {0x0B, 0});
    bt.Status(0x0411);
    assert(bt.Event(0x17) == Bytes(kAddress.begin(), kAddress.end()));
    bt.AddrHci(0x040B, key);
    bt.Complete(0x040B, {0, 1, 0, 0, 0xA9, 0x1E, 0});
    assert((bt.Event(0x06) == Bytes{0, 0x0B, 0}));
    bt.Hci(0x0413, {0x0B, 0, 1});
    bt.Status(0x0413);
    assert((bt.Event(0x08) == Bytes{0, 0x0B, 0, 1}));

    ConfigureRemoteChannels(bt);

    // The title wants 0x30 initially. Verify mode/LED ACK, then request status
    // using a fragmented ACL OUT PDU and verify both host transmit credits.
    bt.SendAcl(0x41, {0xA2, 0x12, 0x06, 0x30});
    bt.Credits();
    assert((bt.Data(0x61) == Bytes{0xA1, 0x22, 0, 0, 0x12, 0}));
    assert((bt.Data(0x61) == Bytes{0xA1, 0x30, 0, 0}));
    bt.SendAcl(0x41, {0xA2, 0x11, 0x12});
    bt.Credits();
    assert((bt.Data(0x61) == Bytes{0xA1, 0x22, 0, 0, 0x11, 0}));
    bt.SendAcl(0x41, {0xA2, 0x15, 0}, 3);
    bt.Credits(2);
    assert((bt.Data(0x61) == Bytes{0xA1, 0x20, 0, 0, 0x10, 0, 0, 0xC0}));
    assert((bt.Data(0x61) == Bytes{0xA1, 0x30, 0, 0}));

    // Rev1 probes a development-only EEPROM address before reading retail
    // configuration and two 0x38-byte game-info records.
    bt.SendAcl(0x41, {0xA2, 0x17, 0, 0, 0x17, 0x70, 0, 1});
    bt.Credits();
    auto answer = bt.Data(0x61);
    assert(answer.size() == 23 && answer[1] == 0x21 && answer[4] == 0xF8 &&
           answer[5] == 0x17 && answer[6] == 0x70);
    for (const uint8_t offset : {0x2A, 0x62, 0x00}) {
        const uint8_t length = offset == 0 ? 42 : 56;
        bt.SendAcl(0x41, {0xA2, 0x17, 0, 0, 0, offset, 0, length});
        bt.Credits();
        Bytes read;
        for (uint8_t i = 0; i < length; i += 16) {
            answer = bt.Data(0x61);
            const uint8_t chunk = std::min<int>(16, length - i);
            assert(answer.size() == 23 && answer[1] == 0x21 && answer[4] == (chunk - 1) * 16 &&
                   answer[5] == 0 && answer[6] == offset + i);
            read.insert(read.end(), answer.begin() + 7, answer.begin() + 7 + chunk);
        }
        if (offset == 0u) {
            assert((Bytes(read.begin() + 22, read.begin() + 32) ==
                    Bytes{0x80, 0x80, 0x80, 0, 0x9A, 0x9A, 0x9A, 0, 0, 0xA3}));
            assert(std::equal(read.begin() + 22, read.begin() + 32, read.begin() + 32));
        } else {
            assert(std::all_of(read.begin(), read.end(), [](uint8_t b) { return b == 0; }));
        }
    }
    bt.SendAcl(0x41, {0xA2, 0x16, 0, 0, 0, 0x62, 3, 0x11, 0x22, 0x33});
    bt.Credits();
    assert((bt.Data(0x61) == Bytes{0xA1, 0x22, 0, 0, 0x16, 0}));
    bt.SendAcl(0x41, {0xA2, 0x17, 0, 0, 0, 0x62, 0, 3});
    bt.Credits();
    answer = bt.Data(0x61);
    assert(answer[4] == 0x20 && answer[7] == 0x11 && answer[8] == 0x22 && answer[9] == 0x33);

    // Eleven read replies don't all fit in the ten-packet ACL IN queue; the
    // last chunk and button report must be delivered after the queue frees.
    bt.SendAcl(0x41, {0xA2, 0x17, 0, 0, 0, 0x80, 0, 0xB0});
    bt.Credits();
    bt.dev.SetRemoteButtons(0x0C00);
    for (uint16_t address = 0x80; address < 0x130; address += 16) {
        answer = bt.Data(0x61);
        assert(answer[1] == 0x21 && answer[4] == 0xF0 &&
               (answer[5] * 256u + answer[6]) == address);
    }
    assert((bt.Data(0x61) == Bytes{0xA1, 0x30, 0, 0x0C}));
    assert(bt.Poll(kIn).empty()); // no unbounded idle traffic
    bt.dev.SetRemoteButtons(0x0C00);
    assert((bt.Data(0x61) == Bytes{0xA1, 0x30, 0, 0x0C})); // held sample
    bt.dev.SetRemoteButtons(0);
    assert((bt.Data(0x61) == Bytes{0xA1, 0x30, 0, 0}));
    bt.dev.SetRemoteAccel(0xB0, 0x50, 0x80);
    assert(bt.Poll(kIn).empty()); // accel does not schedule button-only reports
    ConfigureInputReport(bt, 0x12, {0x06, 0x31});
    assert((bt.Data(0x61) == Bytes{0xA1, 0x31, 0, 0, 0xB0, 0x50, 0x80}));
    bt.dev.SetRemoteAccel(0xC0, 0x40, 0xA0);
    assert((bt.Data(0x61) == Bytes{0xA1, 0x31, 0, 0, 0xC0, 0x40, 0xA0}));
    bt.dev.SetRemoteAccel(0x80, 0x80, 0x9A);
    assert((bt.Data(0x61) == Bytes{0xA1, 0x31, 0, 0, 0x80, 0x80, 0x9A}));
    bt.dev.SetRemotePointer(512u, 384u, true);
    assert(bt.Poll(kIn).empty()); // pointing does not schedule non-IR reports
    ConfigureInputReport(bt, 0x12, {0x06, 0x33});
    assert(bt.Data(0x61) == IrReport()); // all four dots invisible with IR disabled

    // At sensor center the two dots are (464,384) and (560,384), both size 4.
    const std::initializer_list<uint8_t> centered{0xD0, 0x80, 0x54, 0x30, 0x80, 0x64};
    ConfigureInputReport(bt, 0x13, {0x06});
    assert(bt.Data(0x61) == IrReport(0, centered));
    bt.dev.SetRemoteButtons(0x0C00);
    assert(bt.Data(0x61) == IrReport(0x0C00, centered));
    bt.dev.SetRemotePointer(1024u, 384u, true);
    assert(bt.Data(0x61) == IrReport(0x0C00));
    bt.dev.SetRemotePointer(512u, 768u, true);
    assert(bt.Data(0x61) == IrReport(0x0C00));
    bt.dev.SetRemotePointer(0u, 0u, true); // clamped dots (0,1) and (96,1)
    assert(bt.Data(0x61) == IrReport(0x0C00, {0x00, 0x01, 0x04, 0x60, 0x01, 0x04}));
    bt.dev.SetRemotePointer(1023u, 767u, true); // clamped dots (926,767) and (1022,767)
    assert(bt.Data(0x61) == IrReport(0x0C00, {0x9E, 0xFF, 0xB4, 0xFE, 0xFF, 0xB4}));
    bt.dev.SetRemotePointer(512u, 384u, false);
    bt.dev.SetRemoteButtons(0);
    assert(bt.Data(0x61) == IrReport());
    assert(bt.Poll(kIn).empty()); // updates coalesce, with no idle traffic
    bt.dev.SetRemotePointer(512u, 384u, true);
    assert(bt.Data(0x61) == IrReport(0, centered));
    bt.dev.SetRemoteAccel(0x9A, 0x66, 0xB4);
    assert(bt.Data(0x61) == IrReport(0, centered, {0x9A, 0x66, 0xB4}));
    bt.dev.SetRemoteAccel(0x80, 0x80, 0x9A);
    assert(bt.Data(0x61) == IrReport(0, centered));
    ConfigureInputReport(bt, 0x13, {0x02});
    assert(bt.Data(0x61) == IrReport()); // disabling IR hides a still-visible pointer

    bt.Hci(0x0406, {0x0B, 0, 0x13});
    bt.Status(0x0406);
    assert((bt.Event(0x05) == Bytes{0, 0x0B, 0, 0x16}));
    assert(bt.Poll(kEvents).empty()); // no unsolicited reconnect in the same HCI session
    bt.dev.SetRemotePointer(512u, 384u, true); // staged before resetting HCI
    bt.dev.SetRemoteAccel(0xC0, 0x40, 0xA0);
    bt.Hci(0x0C03);
    bt.Complete(0x0C03, {0});
    bt.AddrHci(0x0C0D, {0});
    assert(bt.Event(0x15) == keys);
    bt.Complete(0x0C0D, {0, 1, 0, 1, 0});
    AcceptRemoteConnection(bt);
    ConfigureRemoteChannels(bt);
    ConfigureInputReport(bt, 0x13, {0x06});
    ConfigureInputReport(bt, 0x12, {0x06, 0x33});
    assert(bt.Data(0x61) == IrReport()); // reset discards the previous pointer and accel
}

void TestNunchuk() {
    Fixture bt(true, 1, true);
    bt.AddrHci(0x0C0D, {0});
    assert(bt.Event(0x15).size() == 23);
    bt.Complete(0x0C0D, {0, 1, 0, 1, 0});
    AcceptRemoteConnection(bt);
    ConfigureRemoteChannels(bt);
    bt.SendAcl(0x41, {0xA2, 0x15, 0});
    bt.Credits();
    assert((bt.Data(0x61) == Bytes{0xA1, 0x20, 0, 0, 2, 0, 0, 0xC0}));
    assert((bt.Data(0x61) == Bytes{0xA1, 0x30, 0, 0}));
    bt.SendAcl(0x41, {0xA2, 0x17, 4, 0xA4, 0, 0xFA, 0, 6});
    bt.Credits();
    const auto id = bt.Data(0x61);
    assert(id.size() == 23 && id[4] == 0x50 && id[6] == 0xFA);
    assert((Bytes(id.begin() + 7, id.begin() + 13) == Bytes{0, 0, 0xA4, 0x20, 0, 0}));

    const Nunchuk::Tables tables{9, 7, 4, 2, 0, 3, 5, 1, 33, 71, 12, 154, 19, 50, 122, 63};
    bt.dev.SetNunchukTables(0, tables);
    ConfigureInputReport(bt, 0x16, {4, 0xA4, 0, 0xF0, 1, 0xAA});
    bt.SendAcl(0x41, {0xA2, 0x17, 4, 0xA4, 0, 0x20, 0, 32});
    bt.Credits();
    for (unsigned address : {0x20, 0x30}) {
        auto response = bt.Data(0x61);
        assert(response.size() == 23 && response[4] == 0xF0 && response[6] == address);
        for (unsigned i = 0; i < 16; ++i) {
            auto& value = response[7 + i];
            value = (value ^ tables[8 + i % 8]) + tables[i % 8];
        }
        assert((Bytes(response.begin() + 7, response.begin() + 21) ==
                Bytes{128, 128, 128, 0, 154, 154, 154, 0, 226, 30, 128, 226, 30, 128}));
        uint8_t checksum = 0x55;
        for (unsigned i = 7; i < 21; ++i) checksum += response[i];
        assert(response[21] == checksum && response[22] == static_cast<uint8_t>(checksum + 0x55));
    }
    ConfigureInputReport(bt, 0x16, {4, 0xA4, 0, 0xF0, 1, 0x55});
    ConfigureInputReport(bt, 0x13, {0x06});
    ConfigureInputReport(bt, 0x12, {0x06, 0x37});
    assert(bt.Data(0x61).size() == 23);
    // Back-to-back reports must preserve both hands and the IR pair.
    const auto ir = BtHciDevice::EncodePointerIr(512, 384, true);
    for (uint8_t x : {106, 141}) {
        bt.dev.SetNunchukSample(0, {128, 128, x, 154, 128, 0});
        bt.dev.PushRemoteInputSample(0, 0, {x, 154, 128}, ir);
    }
    for (uint8_t x : {106, 141}) {
        assert((bt.Data(0x61) == Bytes{0xA1, 0x37, 0, 0, x, 154, 128, 0xD0, 0x80, 0x56, 0x30, 0x80,
                                      255, 255, 255, 255, 255, 128, 128, x, 154, 128, 0}));
    }
    assert(bt.Poll(kIn).empty());
    ConfigureInputReport(bt, 0x12, {0x06, 0x35});
    auto motion = bt.Data(0x61);
    assert(motion.size() == 23 && motion[1] == 0x35 && motion[4] == 141 && motion[9] == 141);
    ConfigureInputReport(bt, 0x12, {0x06, 0x32});
    assert((bt.Data(0x61) == Bytes{0xA1, 0x32, 0, 0, 128, 128, 141, 154, 128, 0, 0, 0}));
}

void TestPairingWithPinAndUnknownChannel() {
    Fixture bt;
    bt.AddrHci(0x0C12, {0});
    bt.Complete(0x0C12, {0, 1, 0});
    bt.Hci(0x0C0D, {0, 0, 0, 0, 0, 0, 1});
    bt.Complete(0x0C0D, {0, 1, 0, 0, 0});
    bt.AddrHci(0x0405, {0, 0, 1, 0, 0, 0, 1});
    bt.Status(0x0405);
    assert(bt.Event(0x03).at(0) == 0);
    bt.Hci(0x0411, {0x0B, 0});
    bt.Status(0x0411);
    bt.Event(0x17);
    bt.AddrHci(0x040C, {});
    bt.Complete(0x040C, {0, 1, 0, 0, 0xA9, 0x1E, 0});
    bt.Event(0x16);
    bt.AddrHci(0x040D, {6, 0x11, 0x22, 0x33, 0x44, 0x17, 0,
                       0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    bt.Complete(0x040D, {0, 1, 0, 0, 0xA9, 0x1E, 0});
    assert(bt.Event(0x18).size() == 23);
    assert((bt.Event(0x06) == Bytes{0, 0x0B, 0}));
    bt.Signal(2, 9, {1, 0, 0x58, 0}); // no SDP on this known-device path
    bt.Credits();
    assert((bt.Data(1) == Bytes{3, 9, 8, 0, 0, 0, 0x58, 0, 2, 0, 0, 0}));
    bt.Signal(2, 10, {0x11, 0, 0x58, 0});
    bt.Credits();
    assert((bt.Data(1) == Bytes{3, 10, 8, 0, 0x40, 0, 0x58, 0, 0, 0, 0, 0}));
}

void TestMultiRemotePairingAndReports() {
    const auto dinf = BtHciDevice::RemoteDeviceInfo(2u);
    assert(dinf[0] == 2u);
    assert(dinf[1] == 0x00 && dinf[6] == 0x01);
    assert(dinf[1u + 70u + 5u] == 0x02);
    assert(dinf[0x2BDu + 70u + 5u] == 0x02);

    Fixture bt(true, 2u);
    assert(bt.dev.RemoteFixtureCount() == 2u);
    bt.Hci(0x0C0D, {0, 0, 0, 0, 0, 0, 1});
    const auto keys = bt.Event(0x15);
    assert(keys.size() == 1u + 2u * 22u && keys[0] == 2u);
    assert(keys[1] == 0x01 && keys[23] == 0x02);
    bt.Complete(0x0C0D, {0, 2, 0, 2, 0});

    bt.Hci(0x0C1A, {2});
    bt.Complete(0x0C1A, {0});

    // Remote 0 pairs first; Remote 1 waits until Remote 0's L2CAP channels are ready.
    const auto req0 = bt.Event(0x04);
    assert(req0[0] == 0x01);
    bt.Hci(0x0409, {1, 0, 0, 0xA9, 0x1E, 0, 0});
    bt.Status(0x0409);
    assert(bt.Event(0x12)[1] == 0x01);
    assert((bt.Event(0x03) == Bytes{0, 0x0B, 0, 1, 0, 0, 0xA9, 0x1E, 0, 1, 0}));
    assert(bt.Poll(kEvents).empty()); // Remote 1 waits cleanly for Remote 0 channels

    ConfigureRemoteChannels(bt);

    // Now Remote 1 initiates connection with handle 0x000C.
    const auto req1 = bt.Event(0x04);
    assert(req1[0] == 0x02);
    bt.Hci(0x0409, {2, 0, 0, 0xA9, 0x1E, 0, 0});
    bt.Status(0x0409);
    assert(bt.Event(0x12)[1] == 0x02);
    assert((bt.Event(0x03) == Bytes{0, 0x0C, 0, 2, 0, 0, 0xA9, 0x1E, 0, 1, 0}));

    for (uint8_t channel = 0; channel < 2; ++channel) {
        const uint8_t local_cid = 0x40 + channel;
        const uint8_t guest_cid = 0x70 + channel;
        const auto connect = bt.Data(1, 0x000Cu);
        assert(connect[0] == 2 && connect[4] == 0x11 + channel * 2);
        bt.SignalHandle(0x000Cu, 3, connect[1], {guest_cid, 0, local_cid, 0, 0, 0, 0, 0});
        bt.Credits(1, 0x000Cu);
        const auto configure = bt.Data(1, 0x000Cu);
        bt.SignalHandle(0x000Cu, 4, 0xC1, {local_cid, 0, 0, 0, 1, 2, 0x00, 0x02});
        bt.SignalHandle(0x000Cu, 5, configure[1], {local_cid, 0, 0, 0, 0, 0});
        bt.Credits(2, 0x000Cu);
        assert((bt.Data(1, 0x000Cu) == Bytes{5, 0xC1, 6, 0, guest_cid, 0, 0, 0, 0, 0}));
    }
    assert((bt.Data(0x71, 0x000Cu) == Bytes{0xA1, 0x30, 0, 0}));

    bt.dev.SetRemoteButtons(0u, 0x0800u); // P1 A
    bt.dev.SetRemoteButtons(1u, 0x0400u); // P2 B
    const auto r1 = bt.Poll(kIn);
    const auto r2 = bt.Poll(kIn);
    assert(Le16(r1, 0) != Le16(r2, 0));
    const auto p1 = (Le16(r1, 0) == 0x200Bu) ? r1 : r2;
    const auto p2 = (Le16(r1, 0) == 0x200Cu) ? r1 : r2;
    assert((Bytes(p1.begin() + 8, p1.end()) == Bytes{0xA1, 0x30, 0x00, 0x08}));
    assert((Bytes(p2.begin() + 8, p2.end()) == Bytes{0xA1, 0x30, 0x00, 0x04}));

    // Verify 100 Hz raw input sample queueing (mode 0x33 with raw 12-byte Extended IR).
    bt.SendAcl(0x41, {0xA2, 0x13, 0x06});
    bt.Credits();
    assert((bt.Data(0x61) == Bytes{0xA1, 0x22, 0x00, 0x08, 0x13, 0x00}));
    bt.SendAcl(0x41, {0xA2, 0x12, 0x06, 0x33});
    bt.Credits();
    assert((bt.Data(0x61) == Bytes{0xA1, 0x22, 0x00, 0x08, 0x12, 0x00}));
    assert((bt.Data(0x61).at(1) == 0x33));

    const std::array<uint8_t, 12> raw_ir{
        0x11, 0x22, 0x34, 0x44, 0x55, 0x64,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    bt.dev.PushRemoteInputSample(0u, 0x0800u, {0x9Au, 0x80u, 0xC0u}, raw_ir);
    bt.dev.PushRemoteInputSample(0u, 0x0000u, {0x80u, 0x80u, 0x9Au}, raw_ir);
    const auto s1 = bt.Data(0x61);
    const auto s2 = bt.Data(0x61);
    assert(s1.size() == 19u && s1[1] == 0x33 && s1[2] == 0x00 && s1[3] == 0x08 &&
           s1[4] == 0x9A && s1[6] == 0xC0 && s1[7] == 0x11 && s1[12] == 0x64);
    assert(s2.size() == 19u && s2[1] == 0x33 && s2[2] == 0x00 && s2[3] == 0x00 &&
           s2[4] == 0x80 && s2[6] == 0x9A);
}

} // namespace

int main() {
    TestOptInAndSysconf();
    TestPairSetupAndInput();
    TestNunchuk();
    TestPairingWithPinAndUnknownChannel();
    TestMultiRemotePairingAndReports();
}
