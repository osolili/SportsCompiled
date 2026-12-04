#include "hle/ios_kernel.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace sportscompiled::hle {

namespace {

// STM ioctl opcodes.
constexpr uint32_t kStmIoctlRegEvent = 0x1000u;
constexpr uint32_t kStmIoctlHotReset = 0x2001u;
constexpr uint32_t kStmIoctlShutdown = 0x2003u;
constexpr uint32_t kStmIoctlSetIdleLedMode = 0x6002u;
constexpr uint32_t kStmIoctlSetViDim = 0x5001u;
constexpr uint32_t kStmIoctlUnregEvent = 0x3002u;

// /dev/fs ioctl opcodes (matches ogws FS/fs.c).
constexpr uint32_t kFsIoctlCreateDir = 3u;
constexpr uint32_t kFsIoctlReadDir = 4u;
constexpr uint32_t kFsIoctlGetAttr = 6u;
constexpr uint32_t kFsIoctlCreateFile = 9u;
constexpr uint32_t kFsIoctlGetFileStats = 11u;
constexpr uint32_t kFsIoctlvGetUsage = 12u;
constexpr uint32_t kFsIoctlShutdown = 13u;

// /dev/es ioctlv opcodes (matches ogws ESP/esp.h).
constexpr uint32_t kEsIoctlvGetNumTicketViews = 18u;
constexpr uint32_t kEsIoctlvGetDataDir = 29u;
constexpr uint32_t kEsIoctlvGetTitleId = 32u;

// /dev/di ioctl opcodes (matches ogws DVD/dvd_broadway.c).
constexpr uint32_t kDiIoctlInquiry = 0x12u;
constexpr uint32_t kDiIoctlReadDiskId = 0x70u;
constexpr uint32_t kDiIoctlRead = 0x71u;
constexpr uint32_t kDiIoctlPrepareCoverRegister = 0x7Au;
constexpr uint32_t kDiIoctlClearCoverInterrupt = 0x86u;
constexpr uint32_t kDiIoctlReset = 0x8Au;
constexpr uint32_t kDiIoctlClosePartition = 0x8Cu;
constexpr uint32_t kDiIoctlSetMaxRotation = 0xDDu;
constexpr uint32_t kDiIoctlRequestError = 0xE0u;
constexpr uint32_t kDiIoctlStopMotor = 0xE3u;
constexpr uint32_t kDiIoctlAudioBufferConfig = 0xE4u;
constexpr uint32_t kDiMaxTransferSize = 0x80000u; // SDK DVD command block chunk limit

// /dev/net/kd/request and /dev/net/kd/time ioctl opcodes.
constexpr uint32_t kKdIoctlSuspendScheduler = 1u;
constexpr uint32_t kKdIoctlTrySuspendScheduler = 2u;
constexpr uint32_t kKdIoctlResumeScheduler = 3u;
constexpr uint32_t kKdIoctlShutdown = 40u;
constexpr uint32_t kKdTimeIoctlSetRtc = 23u;
constexpr uint32_t kKdTimeIoctlGetTimeDiff = 24u;

// RSPE01_01 title identity.
constexpr uint64_t kWiiSportsTitleId = 0x0001000052535045ULL;
constexpr char kWiiSportsDataDir[] = "/title/00010000/52535045/data";
constexpr char kSysconfPath[] = "/shared2/sys/SYSCONF";
constexpr char kSettingPath[] = "/title/00000001/00000002/data/setting.txt";

// SYSCONF item types (matches ogws SC/scsystem.c).
constexpr uint8_t kScTypeBigArray = 1u << 5;
constexpr uint8_t kScTypeByte = 3u << 5;
constexpr uint8_t kScTypeBool = 7u << 5;

void WriteBe16(uint8_t* dst, uint16_t value) noexcept {
    dst[0] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    dst[1] = static_cast<uint8_t>(value & 0xFFu);
}

void WriteBe32(uint8_t* dst, uint32_t value) noexcept {
    dst[0] = static_cast<uint8_t>((value >> 24) & 0xFFu);
    dst[1] = static_cast<uint8_t>((value >> 16) & 0xFFu);
    dst[2] = static_cast<uint8_t>((value >> 8) & 0xFFu);
    dst[3] = static_cast<uint8_t>(value & 0xFFu);
}

void WriteBe64(uint8_t* dst, uint64_t value) noexcept {
    WriteBe32(dst, static_cast<uint32_t>(value >> 32));
    WriteBe32(dst + 4, static_cast<uint32_t>(value & 0xFFFFFFFFu));
}

uint32_t ReadBe32(const uint8_t* src) noexcept {
    return (static_cast<uint32_t>(src[0]) << 24) |
           (static_cast<uint32_t>(src[1]) << 16) |
           (static_cast<uint32_t>(src[2]) << 8) |
           static_cast<uint32_t>(src[3]);
}

} // namespace

void IosKernel::Reset() {
    for (auto& slot : fds_) {
        slot = FdSlot{};
    }
    sysconf_ = BuildDefaultSysconf(remote_fixture_);
    setting_txt_ = BuildDefaultSettingTxt();
    stm_event_registered_ = false;
    completed_disc_reads_ = 0;
    bt_hci_.Reset();
    pending_completions_.clear();
}

void IosKernel::EnableRemoteFixture() {
    sysconf_ = BuildDefaultSysconf(true);
    bt_hci_.EnableRemoteFixture();
    remote_fixture_ = true;
}

std::vector<uint8_t> IosKernel::BuildDefaultSysconf(bool remote_fixture) {
    struct SysconfEntry {
        uint8_t type;
        const char* name;
        uint8_t value;
    };
    static constexpr SysconfEntry kDefaults[] = {
        {kScTypeByte, "IPL.AR", 0},   // 4:3
        {kScTypeBool, "IPL.E60", 0},  // 60Hz off
        {kScTypeByte, "IPL.LNG", 1},  // English
        {kScTypeByte, "IPL.PGS", 0},  // Interlaced
        {kScTypeByte, "IPL.SND", 1},  // Stereo
        {kScTypeByte, "IPL.SSV", 0},  // Screen saver off
    };

    std::vector<uint8_t> buf(kSysconfSize, 0);
    std::memcpy(buf.data(), "SCv0", 4);
    const uint16_t count = static_cast<uint16_t>(std::size(kDefaults) + (remote_fixture ? 1 : 0));
    WriteBe16(buf.data() + 4, count);

    size_t cursor = 6u + (static_cast<size_t>(count) + 1u) * 2u;
    auto write_entry = [&](size_t i, uint8_t type, const char* name) {
        const size_t name_len = std::strlen(name);
        WriteBe16(buf.data() + 6u + i * 2u, static_cast<uint16_t>(cursor));
        buf[cursor++] = static_cast<uint8_t>(type | ((name_len - 1u) & 0x1Fu));
        std::memcpy(buf.data() + cursor, name, name_len);
        cursor += name_len;
    };
    for (size_t i = 0; i < std::size(kDefaults); ++i) {
        const auto& entry = kDefaults[i];
        write_entry(i, entry.type, entry.name);
        buf[cursor++] = entry.value;
    }
    if (remote_fixture) {
        const auto info = BtHciDevice::RemoteDeviceInfo();
        write_entry(std::size(kDefaults), kScTypeBigArray, "BT.DINF");
        WriteBe16(buf.data() + cursor, static_cast<uint16_t>(info.size() - 1));
        cursor += 2;
        std::memcpy(buf.data() + cursor, info.data(), info.size());
        cursor += info.size();
    }
    WriteBe16(buf.data() + 6u + static_cast<size_t>(count) * 2u,
              static_cast<uint16_t>(cursor));
    std::memcpy(buf.data() + kSysconfSize - 4u, "SCed", 4);
    return buf;
}

std::vector<uint8_t> IosKernel::BuildDefaultSettingTxt() {
    static constexpr char kPlaintext[] =
        "AREA=USA\r\n"
        "MODEL=RVL-001(USA)\r\n"
        "DVD=0\r\n"
        "MPCH=0x7FFE\r\n"
        "CODE=LU\r\n"
        "SERNO=123456789\r\n"
        "VIDEO=NTSC\r\n"
        "GAME=US\r\n";

    std::vector<uint8_t> buf(kSettingTxtSize, 0);
    uint32_t key = 0x73B5DBFAu;
    const size_t len = std::min(sizeof(kPlaintext) - 1u, static_cast<size_t>(kSettingTxtSize));
    for (size_t i = 0; i < len; ++i) {
        buf[i] = static_cast<uint8_t>(static_cast<uint8_t>(kPlaintext[i]) ^ (key & 0xFFu));
        key = (key << 1) | (key >> 31);
    }
    return buf;
}

IosKernel::FdSlot* IosKernel::GetSlot(int32_t fd) noexcept {
    if (fd < 0 || static_cast<size_t>(fd) >= fds_.size()) {
        return nullptr;
    }
    if (fds_[static_cast<size_t>(fd)].device == Device::Unused) {
        return nullptr;
    }
    return &fds_[static_cast<size_t>(fd)];
}

const std::vector<uint8_t>* IosKernel::FindVirtualFile(const std::string& path) const noexcept {
    if (path == kSysconfPath) {
        return &sysconf_;
    }
    if (path == kSettingPath) {
        return &setting_txt_;
    }
    return nullptr;
}

bool IosKernel::DirectoryExists(const std::string& path) const noexcept {
    static constexpr const char* kDirs[] = {
        "/",
        "/shared2",
        "/shared2/sys",
        "/sys",
        "/tmp",
        "/title",
        "/title/00000001",
        "/title/00000001/00000002",
        "/title/00000001/00000002/data",
        "/title/00010000",
        "/title/00010000/52535045",
        "/title/00010000/52535045/data",
    };
    for (const char* dir : kDirs) {
        if (path == dir) {
            return true;
        }
    }
    return false;
}

bool IosKernel::ReadGuestBytes(uint32_t address, uint8_t* dst, size_t length) const noexcept {
    if (length == 0) {
        return true;
    }
    if (memory_.read_bytes == nullptr) {
        return false;
    }
    return memory_.read_bytes(address, dst, length, memory_.user_data);
}

bool IosKernel::WriteGuestBytes(uint32_t address, const uint8_t* src, size_t length) const noexcept {
    if (length == 0) {
        return true;
    }
    if (memory_.write_bytes == nullptr) {
        return false;
    }
    return memory_.write_bytes(address, src, length, memory_.user_data);
}

bool IosKernel::ReadGuestString(uint32_t address, std::string& out, size_t max_len) const noexcept {
    out.clear();
    if (address == 0) {
        return false;
    }
    for (size_t i = 0; i < max_len; ++i) {
        uint8_t ch = 0;
        if (!ReadGuestBytes(address + static_cast<uint32_t>(i), &ch, 1)) {
            return false;
        }
        if (ch == '\0') {
            return true;
        }
        out.push_back(static_cast<char>(ch));
    }
    return false;
}

bool IosKernel::ReadGuestBe32(uint32_t address, uint32_t& out) const noexcept {
    uint8_t buf[4]{};
    if (!ReadGuestBytes(address, buf, sizeof(buf))) {
        return false;
    }
    out = ReadBe32(buf);
    return true;
}

bool IosKernel::WriteGuestBe16(uint32_t address, uint16_t value) const noexcept {
    uint8_t buf[2]{};
    WriteBe16(buf, value);
    return WriteGuestBytes(address, buf, sizeof(buf));
}

bool IosKernel::WriteGuestBe32(uint32_t address, uint32_t value) const noexcept {
    uint8_t buf[4]{};
    WriteBe32(buf, value);
    return WriteGuestBytes(address, buf, sizeof(buf));
}

bool IosKernel::WriteGuestBe64(uint32_t address, uint64_t value) const noexcept {
    uint8_t buf[8]{};
    WriteBe64(buf, value);
    return WriteGuestBytes(address, buf, sizeof(buf));
}

bool IosKernel::ZeroGuestRange(uint32_t address, size_t length) const noexcept {
    if (length == 0 || address == 0) {
        return true;
    }
    std::vector<uint8_t> zeros(length, 0);
    return WriteGuestBytes(address, zeros.data(), zeros.size());
}

int32_t IosKernel::Open(uint32_t path_addr, uint32_t mode) noexcept {
    std::string path;
    if (!ReadGuestString(path_addr, path)) {
        return kResultInvalidInternal;
    }
    return OpenPath(path, mode);
}

int32_t IosKernel::OpenPath(const std::string& path, uint32_t mode) noexcept {
    Device device = Device::Unused;
    if (path == "/dev/stm/immediate") {
        device = Device::StmImmediate;
    } else if (path == "/dev/stm/eventhook") {
        device = Device::StmEventHook;
    } else if (path == "/dev/fs") {
        device = Device::Fs;
    } else if (path == "/dev/es") {
        device = Device::Es;
    } else if (path == "/dev/di") {
        device = Device::Di;
    } else if (path == "/dev/net/kd/request") {
        device = Device::NetKdRequest;
    } else if (path == "/dev/net/kd/time") {
        device = Device::NetKdTime;
    } else if (path == "/dev/usb/oh1/57e/305") {
        device = Device::UsbOh1Bt;
        bt_hci_.Open();
    } else if (FindVirtualFile(path) != nullptr) {
        if ((mode & 2u) != 0) {
            return kResultAccessInternal;
        }
        device = Device::VirtualFile;
    } else {
        return kResultNoExistsInternal;
    }

    for (size_t i = 0; i < fds_.size(); ++i) {
        if (fds_[i].device == Device::Unused) {
            fds_[i] = FdSlot{device, path, 0u, mode};
            return static_cast<int32_t>(i);
        }
    }
    return kResultConnMaxInternal;
}

int32_t IosKernel::Close(int32_t fd) noexcept {
    FdSlot* slot = GetSlot(fd);
    if (slot == nullptr) {
        return kResultInvalidInternal;
    }
    if (slot->device == Device::UsbOh1Bt) {
        std::vector<BtAsyncCompletion> cancelled;
        bt_hci_.Close(cancelled);
        for (const auto& entry : cancelled) {
            pending_completions_.push_back(entry);
        }
    }
    *slot = FdSlot{};
    return kResultOk;
}

int32_t IosKernel::Read(int32_t fd, uint32_t buf_addr, int32_t length) noexcept {
    FdSlot* slot = GetSlot(fd);
    if (slot == nullptr || length < 0) {
        return kResultInvalid;
    }
    if (slot->device != Device::VirtualFile) {
        return kResultInvalid;
    }
    const std::vector<uint8_t>* file = FindVirtualFile(slot->path);
    if (file == nullptr) {
        return kResultNoExists;
    }
    if (slot->position >= file->size() || length == 0) {
        return 0;
    }
    const uint32_t remaining = static_cast<uint32_t>(file->size()) - slot->position;
    const uint32_t to_read = std::min<uint32_t>(remaining, static_cast<uint32_t>(length));
    if (!WriteGuestBytes(buf_addr, file->data() + slot->position, to_read)) {
        return kResultInvalid;
    }
    slot->position += to_read;
    return static_cast<int32_t>(to_read);
}

int32_t IosKernel::Write(int32_t fd, uint32_t /*buf_addr*/, int32_t length) noexcept {
    FdSlot* slot = GetSlot(fd);
    if (slot == nullptr || length < 0) {
        return kResultInvalid;
    }
    return kResultAccessInternal;
}

int32_t IosKernel::Seek(int32_t fd, int32_t offset, int32_t whence) noexcept {
    FdSlot* slot = GetSlot(fd);
    if (slot == nullptr || slot->device != Device::VirtualFile) {
        return kResultInvalid;
    }
    const std::vector<uint8_t>* file = FindVirtualFile(slot->path);
    if (file == nullptr) {
        return kResultNoExists;
    }
    int64_t base = 0;
    switch (whence) {
    case 0: // IPC_SEEK_BEG
        base = 0;
        break;
    case 1: // IPC_SEEK_CUR
        base = slot->position;
        break;
    case 2: // IPC_SEEK_END
        base = static_cast<int64_t>(file->size());
        break;
    default:
        return kResultInvalid;
    }
    const int64_t next = base + static_cast<int64_t>(offset);
    if (next < 0 || next > static_cast<int64_t>(file->size())) {
        return kResultInvalid;
    }
    slot->position = static_cast<uint32_t>(next);
    return static_cast<int32_t>(slot->position);
}

IosKernel::RequestOutcome IosKernel::Ioctl(int32_t fd, uint32_t cmd, uint32_t in_addr,
                                           uint32_t in_len, uint32_t out_addr,
                                           uint32_t out_len, uint32_t callback,
                                           uint32_t callback_arg) noexcept {
    const FdSlot* slot = GetSlot(fd);
    if (slot == nullptr) {
        return {kResultInvalidInternal, kResultInvalidInternal, true};
    }
    switch (slot->device) {
    case Device::StmImmediate:
        return HandleStmImmediate(cmd);
    case Device::StmEventHook:
        return HandleStmEventHook(cmd);
    case Device::Fs:
        return HandleFsIoctl(cmd, in_addr, in_len, out_addr, out_len);
    case Device::VirtualFile:
        return HandleFileIoctl(*slot, cmd, out_addr, out_len);
    case Device::Di: {
        auto result = HandleDiIoctl(cmd, in_addr, in_len, out_addr, out_len);
        if (cmd == kDiIoctlRead && callback != 0 && result.ios_return == kResultOk) {
            // A DVD completion can submit another chunk before freeing its
            // own SDK context. Defer it so follow-on reads do not recurse.
            pending_completions_.push_back({callback, callback_arg, result.callback_result});
            result.invoke_callback = false;
        }
        return result;
    }
    case Device::NetKdRequest:
        return HandleNetKdRequest(cmd, out_addr, out_len);
    case Device::NetKdTime:
        return HandleNetKdTime(cmd, out_addr, out_len);
    case Device::Es:
    case Device::UsbOh1Bt:
    case Device::Unused:
        break;
    }
    std::fprintf(stderr, "[ios] unsupported ioctl fd=%d (%s) cmd=0x%x\n",
                 fd, slot->path.c_str(), cmd);
    return {kResultInvalidInternal, kResultInvalidInternal, true};
}

IosKernel::RequestOutcome IosKernel::Ioctlv(int32_t fd, uint32_t cmd, uint32_t in_count,
                                            uint32_t out_count, uint32_t vectors_addr,
                                            uint32_t callback, uint32_t callback_arg,
                                            bool async) noexcept {
    const FdSlot* slot = GetSlot(fd);
    if (slot == nullptr) {
        return {kResultInvalidInternal, kResultInvalidInternal, true};
    }
    if (slot->device == Device::Fs) {
        return HandleFsIoctlv(cmd, in_count, out_count, vectors_addr);
    }
    if (slot->device == Device::Es) {
        return HandleEsIoctlv(cmd, in_count, out_count, vectors_addr);
    }
    if (slot->device == Device::UsbOh1Bt) {
        std::vector<BtAsyncCompletion> cancelled;
        const BtGuestMemory bt_mem{memory_.user_data, memory_.read_bytes, memory_.write_bytes};
        const auto outcome = bt_hci_.Ioctlv(cmd, in_count, out_count, vectors_addr, callback,
                                            callback_arg, async, bt_mem, cancelled);
        for (const auto& entry : cancelled) {
            pending_completions_.push_back(entry);
        }
        return {outcome.ios_return, outcome.callback_result, outcome.invoke_callback};
    }
    std::fprintf(stderr, "[ios] unsupported ioctlv fd=%d (%s) cmd=0x%x in=%u out=%u\n",
                 fd, slot->path.c_str(), cmd, in_count, out_count);
    return {kResultInvalidInternal, kResultInvalidInternal, true};
}

bool IosKernel::PopPendingCompletion(BtAsyncCompletion& out) noexcept {
    if (!pending_completions_.empty()) {
        out = pending_completions_.front();
        pending_completions_.pop_front();
        return true;
    }
    const BtGuestMemory bt_mem{memory_.user_data, memory_.read_bytes, memory_.write_bytes};
    return bt_hci_.PopReadyCompletion(out, bt_mem);
}

IosKernel::RequestOutcome IosKernel::HandleStmImmediate(uint32_t cmd) noexcept {
    switch (cmd) {
    case kStmIoctlHotReset:
    case kStmIoctlShutdown:
    case kStmIoctlSetViDim:
    case kStmIoctlSetIdleLedMode:
        return {kResultOk, kResultOk, true};
    case kStmIoctlUnregEvent:
        stm_event_registered_ = false;
        return {kResultOk, kResultOk, true};
    default:
        std::fprintf(stderr, "[ios] unsupported /dev/stm/immediate ioctl cmd=0x%x\n", cmd);
        return {kResultInvalidInternal, kResultInvalidInternal, true};
    }
}

IosKernel::RequestOutcome IosKernel::HandleStmEventHook(uint32_t cmd) noexcept {
    if (cmd == kStmIoctlRegEvent) {
        // Hold registered eventhook open without completing: callback signals
        // a hardware power/reset button press.
        stm_event_registered_ = true;
        return {kResultOk, kResultOk, false};
    }
    std::fprintf(stderr, "[ios] unsupported /dev/stm/eventhook ioctl cmd=0x%x\n", cmd);
    return {kResultInvalidInternal, kResultInvalidInternal, true};
}

IosKernel::RequestOutcome IosKernel::HandleFsIoctl(uint32_t cmd, uint32_t in_addr, uint32_t in_len,
                                                   uint32_t out_addr, uint32_t out_len) noexcept {
    switch (cmd) {
    case kFsIoctlCreateDir:
    case kFsIoctlCreateFile:
    case kFsIoctlShutdown:
        return {kResultOk, kResultOk, true};
    case kFsIoctlReadDir: {
        std::string path;
        if (!ReadGuestString(in_addr, path) || out_addr == 0 || out_len < 4u) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(path)) {
            return {kResultNoExists, kResultNoExists, true};
        }
        if (!WriteGuestBe32(out_addr, 0u)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        return {kResultOk, kResultOk, true};
    }
    case kFsIoctlGetAttr: {
        std::string path;
        if (in_len < 64u || !ReadGuestString(in_addr, path, 64u) || out_addr == 0 || out_len < 76u) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(path) && FindVirtualFile(path) == nullptr) {
            return {kResultNoExists, kResultNoExists, true};
        }
        ZeroGuestRange(out_addr, 76u);
        WriteGuestBe16(out_addr + 4u, 1u);
        return {kResultOk, kResultOk, true};
    }
    default:
        std::fprintf(stderr, "[ios] unsupported /dev/fs ioctl cmd=0x%x\n", cmd);
        return {kResultInvalid, kResultInvalid, true};
    }
}

IosKernel::RequestOutcome IosKernel::HandleFileIoctl(const FdSlot& slot, uint32_t cmd,
                                                     uint32_t out_addr,
                                                     uint32_t out_len) noexcept {
    if (cmd == kFsIoctlGetFileStats) {
        const std::vector<uint8_t>* file = FindVirtualFile(slot.path);
        if (file == nullptr || out_addr == 0 || out_len < 8u) {
            return {kResultInvalid, kResultInvalid, true};
        }
        ZeroGuestRange(out_addr, out_len);
        WriteGuestBe32(out_addr + 0u, static_cast<uint32_t>(file->size()));
        WriteGuestBe32(out_addr + 4u, slot.position);
        return {kResultOk, kResultOk, true};
    }
    std::fprintf(stderr, "[ios] unsupported file ioctl (%s) cmd=0x%x\n",
                 slot.path.c_str(), cmd);
    return {kResultInvalid, kResultInvalid, true};
}

IosKernel::RequestOutcome IosKernel::HandleDiIoctl(uint32_t cmd, uint32_t in_addr,
                                                   uint32_t in_len, uint32_t out_addr,
                                                   uint32_t out_len) noexcept {
    switch (cmd) {
    case kDiIoctlInquiry:
        if (out_addr != 0 && out_len >= 8u) {
            ZeroGuestRange(out_addr, out_len);
            WriteGuestBe16(out_addr + 0u, 0x0002u);
            WriteGuestBe16(out_addr + 2u, 0x0002u);
            WriteGuestBe32(out_addr + 4u, 0x20060526u);
        }
        return {kResultOk, static_cast<int32_t>(kDvdIntTc), true};
    case kDiIoctlReadDiskId:
        if (out_addr != 0 && out_len >= 32u) {
            uint8_t disk_id[32]{};
            if (!ReadGuestBytes(0x80000000u, disk_id, sizeof(disk_id))) {
                std::memcpy(disk_id, "RSPE01", 6);
                disk_id[7] = 1;
                WriteBe32(disk_id + 0x18u, 0x5D1C9EA3u);
            }
            WriteGuestBytes(out_addr, disk_id, sizeof(disk_id));
        }
        return {kResultOk, static_cast<int32_t>(kDvdIntTc), true};
    case kDiIoctlRead: {
        uint8_t command[12]{};
        if (in_addr == 0 || in_len < sizeof(command) ||
            !ReadGuestBytes(in_addr, command, sizeof(command))) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        const uint32_t length = ReadBe32(command + 4);
        const uint64_t offset = uint64_t{ReadBe32(command + 8)} * 4u;
        if (length == 0 || length > kDiMaxTransferSize || length > out_len ||
            out_addr == 0 || (out_addr & 31u) != 0u) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        if (disc_read_ != nullptr) {
            std::vector<uint8_t> data(length);
            if (disc_read_(offset, data, disc_read_user_data_) &&
                WriteGuestBytes(out_addr, data.data(), data.size())) {
                ++completed_disc_reads_;
                return {kResultOk, static_cast<int32_t>(kDvdIntTc), true};
            }
        }
        return {kResultOk, static_cast<int32_t>(kDvdIntDe), true};
    }
    case kDiIoctlPrepareCoverRegister:
    case kDiIoctlClearCoverInterrupt:
    case kDiIoctlReset:
    case kDiIoctlClosePartition:
    case kDiIoctlSetMaxRotation:
    case kDiIoctlRequestError:
    case kDiIoctlStopMotor:
    case kDiIoctlAudioBufferConfig:
        if (out_addr != 0 && out_len > 0) {
            ZeroGuestRange(out_addr, out_len);
        }
        return {kResultOk, static_cast<int32_t>(kDvdIntTc), true};
    default:
        std::fprintf(stderr, "[ios] unsupported /dev/di ioctl cmd=0x%x\n", cmd);
        return {kResultInvalidInternal, kResultInvalidInternal, true};
    }
}

IosKernel::RequestOutcome IosKernel::HandleNetKdRequest(uint32_t cmd, uint32_t out_addr,
                                                        uint32_t out_len) noexcept {
    switch (cmd) {
    case kKdIoctlSuspendScheduler:
    case kKdIoctlTrySuspendScheduler:
    case kKdIoctlResumeScheduler:
    case kKdIoctlShutdown:
        if (out_addr != 0 && out_len > 0) {
            ZeroGuestRange(out_addr, out_len);
        }
        return {kResultOk, kResultOk, true};
    default:
        std::fprintf(stderr, "[ios] unsupported /dev/net/kd/request ioctl cmd=0x%x\n", cmd);
        return {kResultInvalidInternal, kResultInvalidInternal, true};
    }
}

IosKernel::RequestOutcome IosKernel::HandleNetKdTime(uint32_t cmd, uint32_t out_addr,
                                                     uint32_t out_len) noexcept {
    switch (cmd) {
    case kKdTimeIoctlSetRtc:
    case kKdTimeIoctlGetTimeDiff:
        if (out_addr != 0 && out_len > 0) {
            ZeroGuestRange(out_addr, out_len);
        }
        return {kResultOk, kResultOk, true};
    default:
        std::fprintf(stderr, "[ios] unsupported /dev/net/kd/time ioctl cmd=0x%x\n", cmd);
        return {kResultInvalidInternal, kResultInvalidInternal, true};
    }
}

IosKernel::RequestOutcome IosKernel::HandleFsIoctlv(uint32_t cmd, uint32_t in_count,
                                                    uint32_t out_count,
                                                    uint32_t vectors_addr) noexcept {
    auto read_vec = [&](uint32_t idx, uint32_t& base, uint32_t& len) -> bool {
        return ReadGuestBe32(vectors_addr + idx * 8u, base) &&
               ReadGuestBe32(vectors_addr + idx * 8u + 4u, len);
    };

    if (cmd == kFsIoctlReadDir) {
        if (in_count < 1u || out_count < 1u) {
            return {kResultInvalid, kResultInvalid, true};
        }
        uint32_t path_base = 0;
        uint32_t path_len = 0;
        std::string path;
        if (!read_vec(0u, path_base, path_len) || path_len == 0u ||
            !ReadGuestString(path_base, path, path_len)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (FindVirtualFile(path) != nullptr) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(path)) {
            return {kResultNoExists, kResultNoExists, true};
        }
        uint32_t count_base = 0;
        uint32_t count_len = 0;
        if (!read_vec(in_count + out_count - 1u, count_base, count_len) || count_len < 4u ||
            !WriteGuestBe32(count_base, 0u)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        return {kResultOk, kResultOk, true};
    }
    if (cmd == kFsIoctlvGetUsage) {
        uint32_t path_base = 0, path_len = 0;
        uint32_t blocks_base = 0, blocks_len = 0, files_base = 0, files_len = 0;
        std::string path;
        if (in_count != 1 || out_count != 2 || vectors_addr > UINT32_MAX - 23u ||
            !read_vec(0, path_base, path_len) || path_len == 0 || path_len > 64 ||
            path_base > UINT32_MAX - path_len || !ReadGuestString(path_base, path, path_len) ||
            !read_vec(1, blocks_base, blocks_len) || blocks_len < 4 || blocks_base == 0 ||
            !read_vec(2, files_base, files_len) || files_len < 4 || files_base == 0) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(path)) {
            return {kResultNoExists, kResultNoExists, true};
        }
        // Account for files in the virtual NAND, not files on the host.
        // The modeled title data directory is initially empty.
        const auto contains = [&path](std::string_view file) {
            return path == "/" ||
                   (file.starts_with(path) && file.size() > path.size() && file[path.size()] == '/');
        };
        constexpr size_t kBlockSize = 0x4000u;
        uint32_t blocks = 0, files = 0;
        const auto add = [&](std::string_view file, size_t bytes) {
            if (contains(file)) {
                blocks += static_cast<uint32_t>((bytes + kBlockSize - 1) / kBlockSize);
                ++files;
            }
        };
        add(kSysconfPath, sysconf_.size());
        add(kSettingPath, setting_txt_.size());
        if (!WriteGuestBe32(blocks_base, blocks) || !WriteGuestBe32(files_base, files)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        return {kResultOk, kResultOk, true};
    }
    std::fprintf(stderr, "[ios] unsupported /dev/fs ioctlv cmd=0x%x\n", cmd);
    return {kResultInvalid, kResultInvalid, true};
}

IosKernel::RequestOutcome IosKernel::HandleEsIoctlv(uint32_t cmd, uint32_t in_count,
                                                    uint32_t out_count,
                                                    uint32_t vectors_addr) noexcept {
    auto read_vec = [&](uint32_t idx, uint32_t& base, uint32_t& len) -> bool {
        return ReadGuestBe32(vectors_addr + idx * 8u, base) &&
               ReadGuestBe32(vectors_addr + idx * 8u + 4u, len);
    };

    switch (cmd) {
    case kEsIoctlvGetTitleId: {
        if (in_count != 0u || out_count < 1u) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        uint32_t base = 0;
        uint32_t len = 0;
        if (!read_vec(in_count, base, len) || len < 8u || !WriteGuestBe64(base, kWiiSportsTitleId)) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        return {kResultOk, kResultOk, true};
    }
    case kEsIoctlvGetDataDir: {
        if (in_count < 1u || out_count < 1u) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        uint32_t out_base = 0;
        uint32_t out_len = 0;
        if (!read_vec(in_count, out_base, out_len) || out_len < sizeof(kWiiSportsDataDir)) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        ZeroGuestRange(out_base, out_len);
        WriteGuestBytes(out_base,
                        reinterpret_cast<const uint8_t*>(kWiiSportsDataDir),
                        sizeof(kWiiSportsDataDir));
        return {kResultOk, kResultOk, true};
    }
    case kEsIoctlvGetNumTicketViews: {
        if (in_count < 1u || out_count < 1u) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        uint32_t out_base = 0;
        uint32_t out_len = 0;
        if (!read_vec(in_count, out_base, out_len) || out_len < 4u || !WriteGuestBe32(out_base, 0u)) {
            return {kResultInvalidInternal, kResultInvalidInternal, true};
        }
        return {kResultOk, kResultOk, true};
    }
    default:
        std::fprintf(stderr, "[ios] unsupported /dev/es ioctlv cmd=0x%x\n", cmd);
        return {kResultInvalidInternal, kResultInvalidInternal, true};
    }
}

} // namespace sportscompiled::hle
