#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "hle/bt_hci_device.h"

namespace sportscompiled::hle {

// Guest memory access callbacks so IosKernel stays decoupled from the flat-RAM
// runtime and can run directly in unit tests.
struct IosGuestMemory {
    void* user_data = nullptr;
    bool (*read_bytes)(uint32_t address, uint8_t* dst, size_t length, void* user_data) = nullptr;
    bool (*write_bytes)(uint32_t address, const uint8_t* src, size_t length, void* user_data) = nullptr;
};

// Pure-C++ Starlet / IOS resource-manager state machine covering startup
// devices (/dev/stm/*, /dev/fs, /dev/es, /dev/di, /dev/net/kd/*) and virtual
// NAND system config files (/shared2/sys/SYSCONF, setting.txt).
class IosKernel {
public:
    static constexpr int32_t kResultOk = 0;
    static constexpr int32_t kResultAccessInternal = -1;
    static constexpr int32_t kResultExistsInternal = -2;
    static constexpr int32_t kResultInvalidInternal = -4;
    static constexpr int32_t kResultConnMaxInternal = -5;
    static constexpr int32_t kResultNoExistsInternal = -6;
    static constexpr int32_t kResultInvalid = -101;
    static constexpr int32_t kResultExists = -105;
    static constexpr int32_t kResultNoExists = -106;
    static constexpr int32_t kResultMaxFd = -109;

    static constexpr uint32_t kDvdIntTc = 1u << 0;
    static constexpr uint32_t kDvdIntDe = 1u << 1;
    static constexpr uint32_t kSysconfSize = 0x4000u;
    static constexpr uint32_t kSettingTxtSize = 256u;

    enum class SensorBar : uint8_t { Below = 0, Above = 1 };

    enum class Device : uint8_t {
        Unused,
        StmImmediate,
        StmEventHook,
        Fs,
        Es,
        Di,
        NetKdRequest,
        NetKdTime,
        UsbOh1Bt,
        VirtualFile,
    };

    struct RequestOutcome {
        int32_t ios_return = kResultOk;
        int32_t callback_result = kResultOk;
        bool invoke_callback = true;
    };

    IosKernel() { Reset(); }

    void SetGuestMemory(IosGuestMemory memory) noexcept { memory_ = memory; }
    using DiscRead = bool (*)(uint64_t byte_offset, std::span<uint8_t> out, void* user_data);
    void SetDiscReader(DiscRead read, void* user_data) noexcept {
        disc_read_ = read;
        disc_read_user_data_ = user_data;
    }
    // Configure before guest boot so SYSCONF and the HCI pairing state agree.
    void EnableRemoteFixture(size_t remote_count = 1u, SensorBar bar = SensorBar::Below);
    void EnableNunchuk(size_t slot) { bt_hci_.EnableNunchuk(slot); }
    void SetNunchukTables(size_t slot, const Nunchuk::Tables& tables) { bt_hci_.SetNunchukTables(slot, tables); }
    void SetNunchukSample(size_t slot, const Nunchuk::Sample& input) { bt_hci_.SetNunchukSample(slot, input); }
    SensorBar BarPosition() const noexcept { return sensor_bar_; }
    size_t RemoteFixtureCount() const noexcept { return bt_hci_.RemoteFixtureCount(); }
    // Mount and persist virtual NAND files (/title, /shared2, /tmp) under host_dir.
    bool SetNandDirectory(const std::string& host_dir);
    void SetRemoteButtons(uint16_t buttons) { bt_hci_.SetRemoteButtons(buttons); }
    void SetRemoteButtons(size_t slot, uint16_t buttons) {
        bt_hci_.SetRemoteButtons(slot, buttons);
    }
    void SetRemotePointer(uint16_t center_x, uint16_t center_y, bool visible) {
        bt_hci_.SetRemotePointer(center_x, center_y, visible);
    }
    void SetRemotePointer(size_t slot, uint16_t center_x, uint16_t center_y, bool visible) {
        bt_hci_.SetRemotePointer(slot, center_x, center_y, visible);
    }
    void SetRemoteAccel(uint8_t x, uint8_t y, uint8_t z) { bt_hci_.SetRemoteAccel(x, y, z); }
    void SetRemoteAccel(size_t slot, uint8_t x, uint8_t y, uint8_t z) {
        bt_hci_.SetRemoteAccel(slot, x, y, z);
    }
    void SetRemoteRawIr(size_t slot, std::span<const uint8_t> raw_ir12) {
        bt_hci_.SetRemoteRawIr(slot, raw_ir12);
    }
    void PushRemoteInputSample(size_t slot, uint16_t buttons, std::array<uint8_t, 3> accel,
                               std::span<const uint8_t> raw_ir12 = {}) {
        bt_hci_.PushRemoteInputSample(slot, buttons, accel, raw_ir12);
    }
    void Reset();

    bool StmEventRegistered() const noexcept { return stm_event_registered_; }
    uint64_t CompletedDiscReads() const noexcept { return completed_disc_reads_; }

    int32_t Open(uint32_t path_addr, uint32_t mode) noexcept;
    int32_t OpenPath(const std::string& path, uint32_t mode) noexcept;
    int32_t Close(int32_t fd) noexcept;
    int32_t Read(int32_t fd, uint32_t buf_addr, int32_t length) noexcept;
    int32_t Write(int32_t fd, uint32_t buf_addr, int32_t length) noexcept;
    int32_t Seek(int32_t fd, int32_t offset, int32_t whence) noexcept;

    RequestOutcome Ioctl(int32_t fd, uint32_t cmd, uint32_t in_addr, uint32_t in_len,
                         uint32_t out_addr, uint32_t out_len, uint32_t callback = 0u,
                         uint32_t callback_arg = 0u) noexcept;
    RequestOutcome Ioctlv(int32_t fd, uint32_t cmd, uint32_t in_count, uint32_t out_count,
                          uint32_t vectors_addr, uint32_t callback = 0u,
                          uint32_t callback_arg = 0u, bool async = false) noexcept;

    bool PopPendingCompletion(BtAsyncCompletion& out) noexcept;

    static std::vector<uint8_t> BuildDefaultSysconf(bool remote_fixture = false,
                                                    size_t remote_count = 1u,
                                                    SensorBar bar = SensorBar::Below);
    static std::vector<uint8_t> BuildDefaultSettingTxt();

private:
    static constexpr size_t kMaxFds = 32;

    struct FdSlot {
        Device device = Device::Unused;
        std::string path;
        uint32_t position = 0;
        uint32_t mode = 0;
    };

    struct NandFile {
        std::vector<uint8_t> data;
        uint32_t owner_id = 0x00010000u;
        uint16_t group_id = 0x4531u;
        uint8_t owner_perm = 3u;
        uint8_t group_perm = 3u;
        uint8_t other_perm = 1u;
        uint8_t attr = 0u;
    };

    FdSlot* GetSlot(int32_t fd) noexcept;
    const std::vector<uint8_t>* FindVirtualFile(const std::string& path) const noexcept;
    NandFile* FindMutableNandFile(const std::string& path) noexcept;
    bool DirectoryExists(const std::string& path) const noexcept;
    void SeedDefaultNandDirs();
    bool SyncHostFile(const std::string& virtual_path, const NandFile& file) const;
    bool RemoveHostPath(const std::string& virtual_path) const;

    bool ReadGuestBytes(uint32_t address, uint8_t* dst, size_t length) const noexcept;
    bool WriteGuestBytes(uint32_t address, const uint8_t* src, size_t length) const noexcept;
    bool ReadGuestString(uint32_t address, std::string& out, size_t max_len = 128) const noexcept;
    bool ReadGuestBe32(uint32_t address, uint32_t& out) const noexcept;
    bool WriteGuestBe16(uint32_t address, uint16_t value) const noexcept;
    bool WriteGuestBe32(uint32_t address, uint32_t value) const noexcept;
    bool WriteGuestBe64(uint32_t address, uint64_t value) const noexcept;
    bool ZeroGuestRange(uint32_t address, size_t length) const noexcept;

    RequestOutcome HandleStmImmediate(uint32_t cmd) noexcept;
    RequestOutcome HandleStmEventHook(uint32_t cmd) noexcept;
    RequestOutcome HandleFsIoctl(uint32_t cmd, uint32_t in_addr, uint32_t in_len,
                                 uint32_t out_addr, uint32_t out_len) noexcept;
    RequestOutcome HandleFsIoctlv(uint32_t cmd, uint32_t in_count, uint32_t out_count,
                                  uint32_t vectors_addr) noexcept;
    RequestOutcome HandleFileIoctl(const FdSlot& slot, uint32_t cmd, uint32_t out_addr,
                                   uint32_t out_len) noexcept;
    RequestOutcome HandleDiIoctl(uint32_t cmd, uint32_t in_addr, uint32_t in_len,
                                 uint32_t out_addr, uint32_t out_len) noexcept;
    RequestOutcome HandleNetKdRequest(uint32_t cmd, uint32_t out_addr, uint32_t out_len) noexcept;
    RequestOutcome HandleNetKdTime(uint32_t cmd, uint32_t out_addr, uint32_t out_len) noexcept;
    RequestOutcome HandleEsIoctlv(uint32_t cmd, uint32_t in_count, uint32_t out_count,
                                  uint32_t vectors_addr) noexcept;

    IosGuestMemory memory_{};
    DiscRead disc_read_ = nullptr;
    void* disc_read_user_data_ = nullptr;
    uint64_t completed_disc_reads_ = 0;
    std::array<FdSlot, kMaxFds> fds_{};
    std::vector<uint8_t> sysconf_;
    std::vector<uint8_t> setting_txt_;
    std::string nand_host_dir_;
    std::set<std::string> nand_dirs_;
    std::map<std::string, NandFile> nand_files_;
    bool stm_event_registered_ = false;
    bool remote_fixture_ = false;
    size_t remote_count_ = 1u;
    SensorBar sensor_bar_ = SensorBar::Below;
    BtHciDevice bt_hci_{};
    std::deque<BtAsyncCompletion> pending_completions_{};
};

} // namespace sportscompiled::hle
