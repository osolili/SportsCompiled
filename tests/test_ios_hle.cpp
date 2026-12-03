#include "hle/ios_kernel.h"

#include <cassert>
#include <cstdint>
#include <cstring>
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

} // namespace

int main() {
    TestStmEventHoldAndDevices();
    TestVirtualSysconfSettingTxtAndPlayRecord();
    TestEsAndDiDevices();
    TestBluetoothOh1HciDevice();
    return 0;
}
