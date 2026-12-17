#include "hle/ios_kernel.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <span>
#include <unordered_map>
#include <vector>

namespace {

using sportscompiled::hle::IosGuestMemory;
using sportscompiled::hle::IosKernel;

struct MockMemory {
    std::unordered_map<uint32_t, uint8_t> bytes;

    void WriteString(uint32_t addr, const char* str) {
        for (size_t i = 0;; ++i) {
            bytes[addr + static_cast<uint32_t>(i)] = static_cast<uint8_t>(str[i]);
            if (str[i] == '\0') {
                break;
            }
        }
    }

    void WriteBe32(uint32_t addr, uint32_t value) {
        bytes[addr + 0] = static_cast<uint8_t>((value >> 24) & 0xFFu);
        bytes[addr + 1] = static_cast<uint8_t>((value >> 16) & 0xFFu);
        bytes[addr + 2] = static_cast<uint8_t>((value >> 8) & 0xFFu);
        bytes[addr + 3] = static_cast<uint8_t>(value & 0xFFu);
    }

    uint16_t ReadBe16(uint32_t addr) const {
        return static_cast<uint16_t>((static_cast<uint16_t>(At(addr)) << 8) | At(addr + 1));
    }

    uint32_t ReadBe32(uint32_t addr) const {
        return (static_cast<uint32_t>(At(addr + 0)) << 24) |
               (static_cast<uint32_t>(At(addr + 1)) << 16) |
               (static_cast<uint32_t>(At(addr + 2)) << 8) |
               static_cast<uint32_t>(At(addr + 3));
    }

    uint8_t At(uint32_t addr) const {
        auto it = bytes.find(addr);
        return it == bytes.end() ? 0 : it->second;
    }

    static bool ReadHook(uint32_t addr, uint8_t* dst, size_t len, void* user) {
        auto* self = static_cast<MockMemory*>(user);
        for (size_t i = 0; i < len; ++i) {
            dst[i] = self->At(addr + static_cast<uint32_t>(i));
        }
        return true;
    }

    static bool WriteHook(uint32_t addr, const uint8_t* src, size_t len, void* user) {
        auto* self = static_cast<MockMemory*>(user);
        for (size_t i = 0; i < len; ++i) {
            self->bytes[addr + static_cast<uint32_t>(i)] = src[i];
        }
        return true;
    }

    IosGuestMemory Interface() {
        return IosGuestMemory{
            .user_data = this,
            .read_bytes = &MockMemory::ReadHook,
            .write_bytes = &MockMemory::WriteHook,
        };
    }
};

void TestStmEventHoldAndDevices() {
    MockMemory mem;
    IosKernel ios;
    ios.SetGuestMemory(mem.Interface());

    mem.WriteString(0x80100000u, "/dev/stm/immediate");
    mem.WriteString(0x80100100u, "/dev/stm/eventhook");
    mem.WriteString(0x80100200u, "/dev/nonexistent");

    const int32_t im_fd = ios.Open(0x80100000u, 0u);
    const int32_t eh_fd = ios.Open(0x80100100u, 0u);
    assert(im_fd >= 0);
    assert(eh_fd >= 0 && eh_fd != im_fd);
    assert(ios.Open(0x80100200u, 0u) == IosKernel::kResultNoExistsInternal);

    // Eventhook registration must return 0 and remain pending (invoke_callback == false).
    const auto reg = ios.Ioctl(eh_fd, 0x1000u, 0x80101000u, 32u, 0x80101100u, 32u);
    assert(reg.ios_return == IosKernel::kResultOk);
    assert(!reg.invoke_callback);
    assert(ios.StmEventRegistered());

    const auto led = ios.Ioctl(im_fd, 0x6002u, 0x80101200u, 32u, 0x80101300u, 32u);
    assert(led.ios_return == IosKernel::kResultOk);
    assert(led.callback_result == IosKernel::kResultOk);
    assert(led.invoke_callback);

    const auto bad = ios.Ioctl(im_fd, 0xDEADBEEFu, 0u, 0u, 0u, 0u);
    assert(bad.ios_return == IosKernel::kResultInvalidInternal);
}

void TestVirtualSysconfSettingTxtAndPlayRecord() {
    MockMemory mem;
    IosKernel ios;
    ios.SetGuestMemory(mem.Interface());

    mem.WriteString(0x80200000u, "/shared2/sys/SYSCONF");
    mem.WriteString(0x80200100u, "/title/00000001/00000002/data/setting.txt");
    mem.WriteString(0x80200200u, "/title/00000001/00000002/data/play_rec.dat");

    const int32_t sysconf_fd = ios.Open(0x80200000u, 1u);
    assert(sysconf_fd >= 0);
    // Missing play_rec.dat must report NOEXISTS cleanly.
    assert(ios.Open(0x80200200u, 1u) == IosKernel::kResultNoExistsInternal);

    const auto stats = ios.Ioctl(sysconf_fd, 11u, 0u, 0u, 0x80210000u, 8u);
    assert(stats.ios_return == IosKernel::kResultOk);
    assert(mem.ReadBe32(0x80210000u) == IosKernel::kSysconfSize);

    const int32_t nread = ios.Read(sysconf_fd, 0x80220000u, IosKernel::kSysconfSize);
    assert(nread == static_cast<int32_t>(IosKernel::kSysconfSize));
    assert(mem.At(0x80220000u) == 'S' && mem.At(0x80220001u) == 'C' &&
           mem.At(0x80220002u) == 'v' && mem.At(0x80220003u) == '0');
    assert(mem.At(0x80220000u + IosKernel::kSysconfSize - 4u) == 'S' &&
           mem.At(0x80220000u + IosKernel::kSysconfSize - 1u) == 'd');
    assert(ios.Close(sysconf_fd) == IosKernel::kResultOk);

    // setting.txt decrypts via OGWS's 0x73B5DBFA rotating XOR stream.
    const int32_t setting_fd = ios.Open(0x80200100u, 1u);
    assert(setting_fd >= 0);
    assert(ios.Read(setting_fd, 0x80230000u, IosKernel::kSettingTxtSize) ==
           static_cast<int32_t>(IosKernel::kSettingTxtSize));
    std::string decoded;
    uint32_t key = 0x73B5DBFAu;
    for (uint32_t i = 0; i < IosKernel::kSettingTxtSize; ++i) {
        const uint8_t b = mem.At(0x80230000u + i);
        if (b == 0) {
            break;
        }
        decoded.push_back(static_cast<char>(b ^ (key & 0xFFu)));
        key = (key << 1) | (key >> 31);
    }
    assert(decoded.find("AREA=USA") != std::string::npos);
    assert(ios.Close(setting_fd) == IosKernel::kResultOk);
}

void TestEsAndDiDevices() {
    MockMemory mem;
    IosKernel ios;
    ios.SetGuestMemory(mem.Interface());

    mem.WriteString(0x80300000u, "/dev/es");
    mem.WriteString(0x80300100u, "/dev/di");
    const int32_t es_fd = ios.Open(0x80300000u, 0u);
    const int32_t di_fd = ios.Open(0x80300100u, 0u);
    assert(es_fd >= 0 && di_fd >= 0);

    // ES_IOCTLV_GET_TITLE_ID (cmd 32, in=0, out=1)
    mem.WriteBe32(0x80310000u, 0x80320000u);
    mem.WriteBe32(0x80310004u, 8u);
    const auto tid_res = ios.Ioctlv(es_fd, 32u, 0u, 1u, 0x80310000u);
    assert(tid_res.ios_return == IosKernel::kResultOk);
    assert(mem.ReadBe32(0x80320000u) == 0x00010000u);
    assert(mem.ReadBe32(0x80320004u) == 0x52535045u); // "RSPE"

    // ES_IOCTLV_GET_DATA_DIR (cmd 29, in=1, out=1)
    mem.WriteBe32(0x80310100u, 0x80320000u);
    mem.WriteBe32(0x80310104u, 8u);
    mem.WriteBe32(0x80310108u, 0x80320100u);
    mem.WriteBe32(0x8031010Cu, 30u);
    const auto dir_res = ios.Ioctlv(es_fd, 29u, 1u, 1u, 0x80310100u);
    assert(dir_res.ios_return == IosKernel::kResultOk);
    std::string dir;
    for (uint32_t i = 0; i < 30u; ++i) {
        const char ch = static_cast<char>(mem.At(0x80320100u + i));
        if (ch == '\0') {
            break;
        }
        dir.push_back(ch);
    }
    assert(dir == "/title/00010000/52535045/data");

    // DVD_IOCTL_INQUIRY (cmd 0x12) yields DVD_INTTYPE_TC (1) to callback while IOS returns 0.
    const auto di_res = ios.Ioctl(di_fd, 0x12u, 0x80330000u, 32u, 0x80330100u, 32u);
    assert(di_res.ios_return == IosKernel::kResultOk);
    assert(di_res.callback_result == static_cast<int32_t>(IosKernel::kDvdIntTc));
    assert(mem.ReadBe16(0x80330100u) == 0x0002u);
    assert(mem.ReadBe32(0x80330104u) == 0x20060526u);

    constexpr uint32_t cmd = 0x80330000u;
    constexpr uint32_t dst = 0x80330100u;
    mem.WriteBe32(cmd + 4, 32u);
    mem.WriteBe32(cmd + 8, 0x40000002u);
    const auto read = [&] { return ios.Ioctl(di_fd, 0x71u, cmd, 32u, dst, 32u); };
    auto outcome = read();
    assert(outcome.ios_return == IosKernel::kResultOk && outcome.invoke_callback);
    assert(outcome.callback_result == static_cast<int32_t>(IosKernel::kDvdIntDe));
    assert(ios.CompletedDiscReads() == 0);
    bool read_called = false;
    ios.SetDiscReader([](uint64_t offset, std::span<uint8_t> out, void* user) {
        assert(offset == 0x100000008ULL && out.size() == 32);
        *static_cast<bool*>(user) = true;
        out[0] = 0xAB;
        out[31] = 0xCD;
        return true;
    }, &read_called);
    outcome = read();
    assert(read_called && outcome.ios_return == IosKernel::kResultOk && outcome.invoke_callback);
    assert(outcome.callback_result == static_cast<int32_t>(IosKernel::kDvdIntTc));
    assert(mem.At(dst) == 0xAB && mem.At(dst + 31) == 0xCD);

    constexpr uint32_t callback = 0x80123456u;
    constexpr uint32_t callback_arg = 0x80330200u;
    outcome = ios.Ioctl(di_fd, 0x71u, cmd, 32u, dst, 32u, callback, callback_arg);
    assert(outcome.ios_return == IosKernel::kResultOk && !outcome.invoke_callback);
    sportscompiled::hle::BtAsyncCompletion completion{};
    assert(ios.PopPendingCompletion(completion));
    assert(completion.callback == callback && completion.callback_arg == callback_arg);
    assert(completion.result == static_cast<int32_t>(IosKernel::kDvdIntTc));
    assert(!ios.PopPendingCompletion(completion));

    read_called = false;
    assert(ios.Ioctl(di_fd, 0x71u, cmd, 8u, dst, 32u).ios_return == IosKernel::kResultInvalidInternal);
    assert(ios.Ioctl(di_fd, 0x71u, cmd, 32u, dst, 16u).ios_return == IosKernel::kResultInvalidInternal);
    assert(ios.Ioctl(di_fd, 0x71u, cmd, 32u, dst + 1, 32u).ios_return == IosKernel::kResultInvalidInternal);
    assert(!read_called);

    ios.SetDiscReader([](uint64_t, std::span<uint8_t> out, void*) {
        out[0] = 0; // A failed host read must never leak a partial write to the guest.
        return false;
    }, nullptr);
    assert(read().callback_result == static_cast<int32_t>(IosKernel::kDvdIntDe));
    assert(mem.At(dst) == 0xAB);
    assert(ios.CompletedDiscReads() == 2);
}

void TestBluetoothOh1HciDevice() {
    MockMemory mem;
    IosKernel ios;
    ios.SetGuestMemory(mem.Interface());

    mem.WriteString(0x80400000u, "/dev/usb/oh1/57e/305");
    const int32_t bt_fd = ios.Open(0x80400000u, 0u);
    assert(bt_fd >= 0);

    // Arm async interrupt read on endpoint 0x81 before any HCI command runs.
    mem.bytes[0x80410000u] = 0x81u;
    mem.bytes[0x80410020u] = 0x00u;
    mem.bytes[0x80410021u] = 0x40u; // length = 64 (BE16)
    mem.WriteBe32(0x80420000u, 0x80410000u);
    mem.WriteBe32(0x80420004u, 1u);
    mem.WriteBe32(0x80420008u, 0x80410020u);
    mem.WriteBe32(0x8042000Cu, 2u);
    mem.WriteBe32(0x80420010u, 0x80430000u);
    mem.WriteBe32(0x80420014u, 64u);
    const auto intr_arm = ios.Ioctlv(bt_fd, 2u, 2u, 1u, 0x80420000u, 0x80112233u, 0xCAFEu, true);
    assert(intr_arm.ios_return == IosKernel::kResultOk);
    assert(!intr_arm.invoke_callback);

    // Send HCI Read_BD_ADDR (opcode 0x1009, 3 bytes) over USB control transfer (cmd 0).
    mem.bytes[0x80410100u] = 0x20u; // bmRequestType
    mem.bytes[0x80410110u] = 0x03u; // wLength = 3 (LE16)
    mem.bytes[0x80410111u] = 0x00u;
    mem.bytes[0x80410200u] = 0x09u;
    mem.bytes[0x80410201u] = 0x10u;
    mem.bytes[0x80410202u] = 0x00u;
    mem.WriteBe32(0x80420100u, 0x80410100u);
    mem.WriteBe32(0x80420104u, 1u);
    mem.WriteBe32(0x80420120u, 0x80410110u);
    mem.WriteBe32(0x80420124u, 2u);
    mem.WriteBe32(0x80420130u, 0x80410200u);
    mem.WriteBe32(0x80420134u, 3u);
    const auto ctrl_res = ios.Ioctlv(bt_fd, 0u, 6u, 1u, 0x80420100u, 0x80445566u, 0xBEEFu, true);
    assert(ctrl_res.ios_return == IosKernel::kResultOk);
    assert(!ctrl_res.invoke_callback);

    sportscompiled::hle::BtAsyncCompletion completion{};
    assert(ios.PopPendingCompletion(completion));
    assert(completion.callback == 0x80445566u);
    assert(completion.callback_arg == 0xBEEFu);
    assert(completion.result == 3);

    assert(ios.PopPendingCompletion(completion));
    assert(completion.callback == 0x80112233u);
    assert(completion.callback_arg == 0xCAFEu);
    assert(completion.result == 12); // HCI Command Complete (5) + status (1) + BD_ADDR (6)
    assert(mem.At(0x80430000u) == 0x0Eu);
    assert(mem.At(0x80430003u) == 0x09u);
    assert(mem.At(0x80430004u) == 0x10u);
    assert(mem.At(0x80430005u) == 0x00u);

    // Arm another read then verify Close cancels it cleanly.
    const auto intr_arm2 = ios.Ioctlv(bt_fd, 2u, 2u, 1u, 0x80420000u, 0x80998877u, 0xDEADu, true);
    assert(!intr_arm2.invoke_callback);
    assert(ios.Close(bt_fd) == IosKernel::kResultOk);
    assert(ios.PopPendingCompletion(completion));
    assert(completion.callback == 0x80998877u);
    assert(completion.callback_arg == 0xDEADu);
    assert(completion.result == IosKernel::kResultInvalidInternal);
}

using sportscompiled::hle::BtAsyncCompletion;
using sportscompiled::hle::BtGuestMemory;
using sportscompiled::hle::BtHciDevice;
using sportscompiled::hle::BtTransferOutcome;

struct BtTransfers {
    static constexpr uint32_t kData = 0x80430000u;
    static constexpr uint32_t kUnmapped = 0x80440000u;
    static constexpr uint32_t kCallback = 0x80112233u;
    static constexpr int32_t kInvalid = IosKernel::kResultInvalidInternal;

    MockMemory mem;
    BtHciDevice device;
    std::vector<BtAsyncCompletion> completions;
    BtGuestMemory hooks{
        &mem,
        [](uint32_t addr, uint8_t* dst, size_t len, void* user) {
            return addr != kUnmapped && MockMemory::ReadHook(addr, dst, len, user);
        },
        [](uint32_t addr, const uint8_t* src, size_t len, void* user) {
            return addr != kUnmapped && MockMemory::WriteHook(addr, src, len, user);
        },
    };

    BtTransfers() { device.Open(); }

    BtTransferOutcome Submit(uint8_t endpoint, uint16_t length, uint32_t data = kData,
                             uint32_t arg = 1u, bool async = true, uint32_t capacity = 64u) {
        constexpr uint32_t kEndpoint = 0x80410000u;
        constexpr uint32_t kLength = 0x80410020u;
        constexpr uint32_t kVectors = 0x80420000u;
        mem.bytes[kEndpoint] = endpoint;
        mem.bytes[kLength] = static_cast<uint8_t>(length >> 8u);
        mem.bytes[kLength + 1u] = static_cast<uint8_t>(length);
        mem.WriteBe32(kVectors + 0u, kEndpoint);
        mem.WriteBe32(kVectors + 4u, 1u);
        mem.WriteBe32(kVectors + 8u, kLength);
        mem.WriteBe32(kVectors + 12u, 2u);
        mem.WriteBe32(kVectors + 16u, data);
        mem.WriteBe32(kVectors + 20u, capacity);
        const auto cmd = endpoint == BtHciDevice::kEpEvents ? BtHciDevice::kUsbIntrMsg
                                                          : BtHciDevice::kUsbBlkMsg;
        return device.Ioctlv(cmd, 2u, 1u, kVectors, kCallback, arg, async, hooks, completions);
    }

    void ExpectReady(uint32_t arg, int32_t result) {
        BtAsyncCompletion completion{};
        assert(device.PopReadyCompletion(completion, hooks));
        assert(completion.callback == kCallback && completion.callback_arg == arg);
        assert(completion.result == result);
    }

    void ExpectPending() {
        BtAsyncCompletion completion{};
        assert(!device.PopReadyCompletion(completion, hooks));
    }
};

constexpr std::array<uint8_t, 6> kAclRequest{0x2Au, 0x20u, 0x02u, 0x00u, 0x12u, 0x34u};
constexpr std::array<uint8_t, 6> kAclReply{0x2Au, 0x10u, 0x02u, 0x00u, 0xABu, 0xCDu};
constexpr std::array<uint8_t, 3> kSyntheticEvent{0xFFu, 0x01u, 0x7Fu};

void TestBluetoothAclTransport() {
    using Test = BtTransfers;
    Test bt;
    constexpr uint32_t kReplyBuffer = Test::kData + 0x100u;
    constexpr uint32_t kEventBuffer = Test::kData + 0x200u;
    bt.mem.bytes[kReplyBuffer + kAclReply.size()] = 0xEEu;
    auto req = bt.Submit(BtHciDevice::kEpAclIn, 64u, kReplyBuffer, 1u);
    assert(req.ios_return == 0 && !req.invoke_callback);
    bt.ExpectPending();

    assert(MockMemory::WriteHook(Test::kData, kAclRequest.data(), kAclRequest.size(), &bt.mem));
    req = bt.Submit(BtHciDevice::kEpAclOut, kAclRequest.size(), Test::kData, 0u, false);
    assert(req.ios_return == 0 && req.invoke_callback && req.callback_result == 6);
    bt.ExpectPending(); // No handler: a valid OUT does not synthesize an IN packet or event.

    unsigned calls = 0;
    bt.device.SetAclOutHandler([](BtHciDevice& device, std::span<const uint8_t> bytes,
                                 void* user) noexcept {
        assert(bytes.size() == kAclRequest.size());
        for (size_t i = 0; i < bytes.size(); ++i) {
            assert(bytes[i] == kAclRequest[i]);
        }
        ++*static_cast<unsigned*>(user);
        assert(device.QueueAclIn(kAclReply));
        assert(device.QueueHciEvent(kSyntheticEvent));
    }, &calls);

    assert(bt.Submit(BtHciDevice::kEpAclOut, 3u).ios_return == Test::kInvalid);
    assert(bt.Submit(BtHciDevice::kEpAclOut, 5u).ios_return == Test::kInvalid);
    assert(bt.Submit(BtHciDevice::kEpAclOut, 7u).ios_return == Test::kInvalid);
    assert(bt.Submit(BtHciDevice::kEpAclOut, 344u, Test::kData, 0u, true, 344u).ios_return ==
           Test::kInvalid);
    assert(bt.Submit(BtHciDevice::kEpAclOut, 6u, Test::kData, 0u, true, 5u).ios_return ==
           Test::kInvalid);
    assert(bt.Submit(BtHciDevice::kEpAclOut, 6u, Test::kUnmapped).ios_return == Test::kInvalid);
    assert(bt.Submit(BtHciDevice::kEpAclOut, 6u, 0xFFFFFFFCu).ios_return == Test::kInvalid);
    assert(calls == 0u && bt.completions.empty());

    req = bt.Submit(BtHciDevice::kEpAclOut, kAclRequest.size(), Test::kData, 2u);
    assert(req.ios_return == 0 && !req.invoke_callback && calls == 1u);
    assert(bt.completions.size() == 1u && bt.completions[0].callback == Test::kCallback &&
           bt.completions[0].callback_arg == 2u && bt.completions[0].result == 6);
    bt.ExpectPending(); // The event cannot be overtaken by ACL before its read has been posted.
    assert(bt.mem.At(kReplyBuffer) == 0u);

    req = bt.Submit(BtHciDevice::kEpEvents, 2u, kEventBuffer, 3u);
    assert(req.ios_return == 0 && !req.invoke_callback);
    bt.ExpectReady(3u, Test::kInvalid);
    bt.ExpectPending(); // A too-small event buffer does not release the ACL barrier.
    assert(bt.mem.At(kEventBuffer) == 0u);

    req = bt.Submit(BtHciDevice::kEpEvents, 64u, kEventBuffer, 4u);
    assert(req.ios_return == 0 && !req.invoke_callback);
    bt.ExpectReady(4u, kSyntheticEvent.size());
    bt.ExpectReady(1u, kAclReply.size());
    for (size_t i = 0; i < kAclReply.size(); ++i) {
        assert(bt.mem.At(kReplyBuffer + i) == kAclReply[i]);
    }
    for (size_t i = 0; i < kSyntheticEvent.size(); ++i) {
        assert(bt.mem.At(kEventBuffer + i) == kSyntheticEvent[i]);
    }
    assert(bt.mem.At(kReplyBuffer + kAclReply.size()) == 0xEEu);
    bt.ExpectPending();
    bt.device.SetAclOutHandler(nullptr);
}

void TestBluetoothAclInBoundsAndCancellation() {
    using Test = BtTransfers;
    Test bt;
    constexpr uint8_t kAclIn = BtHciDevice::kEpAclIn;
    std::array<uint8_t, 6> reply = kAclReply;
    assert(!bt.device.QueueAclIn(std::span(reply).first(5u)));
    assert(!bt.device.QueueHciEvent(std::span(kSyntheticEvent).first(2u)));
    // Queue copies are bounded; rejected reads leave the first packet intact.
    for (uint8_t i = 0; i < 10u; ++i) {
        reply.back() = i;
        assert(bt.device.QueueAclIn(reply));
    }
    assert(!bt.device.QueueAclIn(kAclReply));

    assert(bt.Submit(kAclIn, 3u).ios_return == Test::kInvalid);
    assert(bt.Submit(kAclIn, 6u, 0u).ios_return == Test::kInvalid);
    assert(bt.Submit(kAclIn, 6u, Test::kData, 1u, true, 5u).ios_return == Test::kInvalid);
    assert(!bt.Submit(kAclIn, 5u, Test::kData, 2u).invoke_callback);
    bt.ExpectReady(2u, Test::kInvalid);
    assert(bt.mem.At(Test::kData) == 0u);
    assert(!bt.Submit(kAclIn, 64u, Test::kUnmapped, 3u).invoke_callback);
    bt.ExpectReady(3u, Test::kInvalid);
    assert(!bt.device.QueueAclIn(kAclReply)); // The failed reads did not free a queue slot.

    for (uint8_t i = 0; i < 10u; ++i) {
        assert(!bt.Submit(kAclIn, 64u).invoke_callback);
        bt.ExpectReady(1u, kAclReply.size());
        assert(bt.mem.At(Test::kData + 5u) == i);
    }
    bt.ExpectPending();

    assert(!bt.Submit(kAclIn, 64u, Test::kData, 4u).invoke_callback);
    assert(!bt.Submit(kAclIn, 64u, Test::kData, 5u).invoke_callback);
    assert(bt.completions.size() == 1u && bt.completions[0].callback == Test::kCallback &&
           bt.completions[0].callback_arg == 4u && bt.completions[0].result == Test::kInvalid);
    assert(bt.device.QueueAclIn(kAclReply));
    bt.device.Close(bt.completions);
    assert(bt.completions.size() == 2u && bt.completions[1].callback == Test::kCallback &&
           bt.completions[1].callback_arg == 5u && bt.completions[1].result == Test::kInvalid);
    assert(!bt.device.QueueAclIn(kAclReply));
    bt.device.Open();
    assert(!bt.Submit(kAclIn, 64u).invoke_callback);
    bt.ExpectPending();

    // At the advertised size limit the ACL length uses both little-endian bytes.
    std::array<uint8_t, 4u + 339u> max_packet{0x2Au, 0x20u, 0x53u, 0x01u};
    max_packet.back() = 0xEFu;
    assert(bt.device.QueueAclIn(max_packet));
    bt.ExpectReady(1u, Test::kInvalid);
    assert(!bt.Submit(kAclIn, 1024u, Test::kData, 6u, true, 1024u).invoke_callback);
    bt.ExpectReady(6u, max_packet.size());
    assert(bt.mem.At(Test::kData + max_packet.size() - 1u) == 0xEFu);
}

void TestVirtualNandUsage() {
    MockMemory mem;
    IosKernel ios;
    ios.SetGuestMemory(mem.Interface());
    const int32_t fd = ios.OpenPath("/dev/fs", 0);
    assert(fd >= 0);
    constexpr uint32_t vectors = 0x80500000u;
    constexpr uint32_t path = 0x80500100u;
    constexpr uint32_t blocks = 0x80500200u;
    constexpr uint32_t files = blocks + 4;
    mem.WriteBe32(vectors, path);
    mem.WriteBe32(vectors + 4, 64);
    mem.WriteBe32(vectors + 8, blocks);
    mem.WriteBe32(vectors + 12, 4);
    mem.WriteBe32(vectors + 16, files);
    mem.WriteBe32(vectors + 20, 4);
    auto query = [&](const char* directory) {
        mem.WriteString(path, directory);
        return ios.Ioctlv(fd, 12, 1, 2, vectors).ios_return;
    };
    assert(query("/title/00010000/52535045/data") == IosKernel::kResultOk);
    assert(mem.ReadBe32(blocks) == 0 && mem.ReadBe32(files) == 0);
    assert(query("/shared2") == IosKernel::kResultOk);
    assert(mem.ReadBe32(blocks) == 1 && mem.ReadBe32(files) == 1);
    assert(query("/shared2/unknown") == IosKernel::kResultNoExists);
    assert(query("/shared2/sys/SYSCONF") == IosKernel::kResultNoExists);
    mem.WriteBe32(vectors + 20, 3);
    assert(query("/") == IosKernel::kResultInvalid);
}

void TestRemoteFixtureSysconf() {
    IosKernel ios;
    assert(ios.BarPosition() == IosKernel::SensorBar::Below);
    ios.EnableRemoteFixture(2, IosKernel::SensorBar::Above);
    ios.Reset();
    assert(ios.BarPosition() == IosKernel::SensorBar::Above && ios.RemoteFixtureCount() == 2);
    const auto normal = IosKernel::BuildDefaultSysconf();
    const auto paired = IosKernel::BuildDefaultSysconf(true);
    const auto read_be16 = [](const auto& buf, size_t offset) {
        return (uint32_t{buf[offset]} << 8) | buf[offset + 1];
    };
    const auto default_count = read_be16(normal, 4);
    assert(read_be16(paired, 4) == default_count + 1);
    const auto above = IosKernel::BuildDefaultSysconf(true, 1, IosKernel::SensorBar::Above);
    const size_t bar = read_be16(paired, 6 + (default_count - 1) * 2);
    assert(paired[bar] == 0x65 && std::memcmp(paired.data() + bar + 1, "BT.BAR", 6) == 0);
    assert(paired[bar + 7] == 0 && above[bar + 7] == 1);
    auto changed = paired;
    changed[bar + 7] = 1;
    assert(changed == above);
    const size_t entry = read_be16(paired, 6 + default_count * 2);
    assert(paired[entry] == 0x26u); // Big array; seven-character name.
    assert(std::memcmp(paired.data() + entry + 1, "BT.DINF", 7) == 0);
    const auto info = sportscompiled::hle::BtHciDevice::RemoteDeviceInfo();
    assert(read_be16(paired, entry + 8) + 1 == info.size());
    assert(std::memcmp(paired.data() + entry + 10, info.data(), info.size()) == 0);
    assert(read_be16(paired, 8 + default_count * 2) == entry + 10 + info.size());
}

void TestPersistentNandSavesAndFsOps() {
    namespace fs = std::filesystem;
    const fs::path temp_dir =
        fs::temp_directory_path() / "sportscompiled_test_nand_fs";
    std::error_code ec;
    fs::remove_all(temp_dir, ec);

    {
        MockMemory mem;
        IosKernel ios;
        ios.SetGuestMemory(mem.Interface());
        assert(ios.SetNandDirectory(temp_dir.string()));

        // Helper for FSFileIoctl (0x4C bytes).
        auto write_fs_req = [&](uint32_t addr, const char* vpath) {
            for (uint32_t i = 0; i < 0x4Cu; ++i) mem.bytes[addr + i] = 0u;
            mem.WriteBe32(addr + 0u, 0x00010000u);
            mem.bytes[addr + 4u] = 0x52u;
            mem.bytes[addr + 5u] = 0x53u;
            mem.WriteString(addr + 6u, vpath);
            mem.bytes[addr + 0x46u] = 3u;
            mem.bytes[addr + 0x47u] = 3u;
            mem.bytes[addr + 0x48u] = 1u;
            mem.bytes[addr + 0x49u] = 0u;
        };

        const int32_t fs_fd = ios.OpenPath("/dev/fs", 0);
        assert(fs_fd >= 0);

        // Path traversal must fail.
        write_fs_req(0x80600000u, "/title/../etc");
        assert(ios.Ioctl(fs_fd, 9u, 0x80600000u, 0x4Cu, 0u, 0u).ios_return ==
               IosKernel::kResultInvalid);

        // Create save file under title data dir and write payload.
        write_fs_req(0x80600000u, "/title/00010000/52535045/data/RPSports.dat");
        assert(ios.Ioctl(fs_fd, 9u, 0x80600000u, 0x4Cu, 0u, 0u).ios_return ==
               IosKernel::kResultOk);
        assert(ios.Ioctl(fs_fd, 9u, 0x80600000u, 0x4Cu, 0u, 0u).ios_return ==
               IosKernel::kResultExists);

        const int32_t save_fd =
            ios.OpenPath("/title/00010000/52535045/data/RPSports.dat", 3u);
        assert(save_fd >= 0);
        const char payload[] = "WIISPORTS-SAVE";
        for (size_t i = 0; i < sizeof(payload); ++i) {
            mem.bytes[0x80601000u + static_cast<uint32_t>(i)] = static_cast<uint8_t>(payload[i]);
        }
        assert(ios.Write(save_fd, 0x80601000u, sizeof(payload)) == sizeof(payload));
        assert(ios.Seek(save_fd, 0, 0) == 0);
        assert(ios.Read(save_fd, 0x80602000u, sizeof(payload)) == sizeof(payload));
        for (size_t i = 0; i < sizeof(payload); ++i) {
            assert(mem.At(0x80602000u + static_cast<uint32_t>(i)) ==
                   static_cast<uint8_t>(payload[i]));
        }
        assert(ios.Close(save_fd) == IosKernel::kResultOk);

        // ReadDir should report RPSports.dat.
        constexpr uint32_t vec = 0x80603000u;
        constexpr uint32_t dir_str = 0x80603100u;
        constexpr uint32_t max_cnt = 0x80603200u;
        constexpr uint32_t names = 0x80603300u;
        mem.WriteString(dir_str, "/title/00010000/52535045/data");
        mem.WriteBe32(max_cnt, 4u);
        mem.WriteBe32(vec + 0u, dir_str);
        mem.WriteBe32(vec + 4u, 64u);
        mem.WriteBe32(vec + 8u, max_cnt);
        mem.WriteBe32(vec + 12u, 4u);
        mem.WriteBe32(vec + 16u, names);
        mem.WriteBe32(vec + 20u, 4u * 13u);
        mem.WriteBe32(vec + 24u, max_cnt);
        mem.WriteBe32(vec + 28u, 4u);
        assert(ios.Ioctlv(fs_fd, 4u, 2u, 2u, vec).ios_return == IosKernel::kResultOk);
        assert(mem.ReadBe32(max_cnt) == 1u);
        std::string child;
        for (uint32_t i = 0; i < 13u; ++i) {
            const char c = static_cast<char>(mem.At(names + i));
            if (c == '\0') break;
            child.push_back(c);
        }
        assert(child == "RPSports.dat");

        // Rename, then verify usage counts the renamed save.
        mem.WriteString(0x80604000u, "/title/00010000/52535045/data/RPSports.dat");
        mem.WriteString(0x80604040u, "/title/00010000/52535045/data/RPSports.bak");
        assert(ios.Ioctl(fs_fd, 8u, 0x80604000u, 128u, 0u, 0u).ios_return ==
               IosKernel::kResultOk);
        assert(ios.OpenPath("/title/00010000/52535045/data/RPSports.dat", 1u) ==
               IosKernel::kResultNoExistsInternal);
    }

    // Re-open in a fresh IosKernel instance pointing to temp_dir and verify persistence.
    {
        MockMemory mem;
        IosKernel ios;
        ios.SetGuestMemory(mem.Interface());
        assert(ios.SetNandDirectory(temp_dir.string()));
        const int32_t bak_fd =
            ios.OpenPath("/title/00010000/52535045/data/RPSports.bak", 1u);
        assert(bak_fd >= 0);
        const char expected[] = "WIISPORTS-SAVE";
        assert(ios.Read(bak_fd, 0x80605000u, sizeof(expected)) == sizeof(expected));
        for (size_t i = 0; i < sizeof(expected); ++i) {
            assert(mem.At(0x80605000u + static_cast<uint32_t>(i)) ==
                   static_cast<uint8_t>(expected[i]));
        }
        assert(ios.Close(bak_fd) == IosKernel::kResultOk);

        const int32_t fs_fd = ios.OpenPath("/dev/fs", 0);
        mem.WriteString(0x80606000u, "/title/00010000/52535045/data/RPSports.bak");
        assert(ios.Ioctl(fs_fd, 7u, 0x80606000u, 64u, 0u, 0u).ios_return ==
               IosKernel::kResultOk);
        assert(ios.OpenPath("/title/00010000/52535045/data/RPSports.bak", 1u) ==
               IosKernel::kResultNoExistsInternal);
    }
    fs::remove_all(temp_dir, ec);
}

} // namespace

int main() {
    TestStmEventHoldAndDevices();
    TestVirtualSysconfSettingTxtAndPlayRecord();
    TestVirtualNandUsage();
    TestPersistentNandSavesAndFsOps();
    TestRemoteFixtureSysconf();
    TestEsAndDiDevices();
    TestBluetoothOh1HciDevice();
    TestBluetoothAclTransport();
    TestBluetoothAclInBoundsAndCancellation();
    return 0;
}
