#include "hle/ios_kernel.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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
constexpr uint32_t kFsIoctlGetStats = 5u;
constexpr uint32_t kFsIoctlGetAttr = 6u;
constexpr uint32_t kFsIoctlDeletePath = 7u;
constexpr uint32_t kFsIoctlRenamePath = 8u;
constexpr uint32_t kFsIoctlCreateFile = 9u;
constexpr uint32_t kFsIoctlGetFileStats = 11u;
constexpr uint32_t kFsIoctlvGetUsage = 12u;
constexpr uint32_t kFsIoctlShutdown = 13u;
constexpr size_t kFsFileIoctlSize = 0x4Cu;
constexpr size_t kFsDirNameStride = 13u;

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

uint16_t ReadBe16(const uint8_t* src) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(src[0]) << 8) | src[1]);
}

uint32_t ReadBe32(const uint8_t* src) noexcept {
    return (static_cast<uint32_t>(src[0]) << 24) |
           (static_cast<uint32_t>(src[1]) << 16) |
           (static_cast<uint32_t>(src[2]) << 8) |
           static_cast<uint32_t>(src[3]);
}

bool NormalizeNandPath(std::string_view raw, std::string& out) {
    out.clear();
    if (raw.empty() || raw.front() != '/') {
        return false;
    }
    if (raw == "/") {
        out = "/";
        return true;
    }
    size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && raw[i] == '/') {
            ++i;
        }
        if (i >= raw.size()) {
            break;
        }
        const size_t next = raw.find('/', i);
        const std::string_view segment =
            next == std::string_view::npos ? raw.substr(i) : raw.substr(i, next - i);
        if (segment.empty() || segment == "." || segment == "..") {
            return false;
        }
        out.push_back('/');
        out.append(segment);
        if (next == std::string_view::npos) {
            break;
        }
        i = next;
    }
    if (out.empty()) {
        out = "/";
    }
    return true;
}

std::string ParentVirtualPath(std::string_view path) {
    const size_t slash = path.rfind('/');
    if (slash == std::string_view::npos || slash == 0u) {
        return "/";
    }
    return std::string(path.substr(0, slash));
}

bool IsDirectChild(std::string_view dir, std::string_view candidate, std::string& child_name) {
    if (candidate == "/") {
        return false;
    }
    std::string_view rest;
    if (dir == "/") {
        rest = candidate.substr(1);
    } else {
        if (!candidate.starts_with(dir) || candidate.size() <= dir.size() ||
            candidate[dir.size()] != '/') {
            return false;
        }
        rest = candidate.substr(dir.size() + 1u);
    }
    if (rest.empty() || rest.find('/') != std::string_view::npos) {
        return false;
    }
    child_name = std::string(rest);
    return true;
}

} // namespace

void IosKernel::SeedDefaultNandDirs() {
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
    nand_dirs_.clear();
    nand_files_.clear();
    for (const char* dir : kDirs) {
        nand_dirs_.insert(dir);
    }
}

void IosKernel::Reset() {
    for (auto& slot : fds_) {
        slot = FdSlot{};
    }
    sysconf_ = BuildDefaultSysconf(remote_fixture_, remote_count_, sensor_bar_);
    setting_txt_ = BuildDefaultSettingTxt();
    SeedDefaultNandDirs();
    nand_host_dir_.clear();
    stm_event_registered_ = false;
    completed_disc_reads_ = 0;
    bt_hci_.Reset();
    pending_completions_.clear();
}

bool IosKernel::SetNandDirectory(const std::string& host_dir) {
    if (host_dir.empty()) {
        return false;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(host_dir, ec);
    if (ec) {
        return false;
    }
    SeedDefaultNandDirs();
    nand_host_dir_ = host_dir;
    for (const auto& dir : nand_dirs_) {
        if (dir != "/") {
            fs::create_directories(fs::path(nand_host_dir_) / dir.substr(1), ec);
            if (ec) {
                return false;
            }
        }
    }
    for (const auto& entry : fs::recursive_directory_iterator(nand_host_dir_, ec)) {
        if (ec) {
            return false;
        }
        const fs::path rel = fs::relative(entry.path(), nand_host_dir_, ec);
        if (ec || rel.empty()) {
            continue;
        }
        std::string vpath;
        if (!NormalizeNandPath("/" + rel.generic_string(), vpath)) {
            continue;
        }
        if (vpath == kSysconfPath || vpath == kSettingPath) {
            continue;
        }
        if (entry.is_directory()) {
            nand_dirs_.insert(vpath);
        } else if (entry.is_regular_file()) {
            std::ifstream in(entry.path(), std::ios::binary | std::ios::ate);
            if (!in) {
                continue;
            }
            const auto size = static_cast<size_t>(in.tellg());
            NandFile file;
            file.data.resize(size);
            in.seekg(0);
            if (size > 0) {
                in.read(reinterpret_cast<char*>(file.data.data()), static_cast<std::streamsize>(size));
            }
            nand_dirs_.insert(ParentVirtualPath(vpath));
            nand_files_[vpath] = std::move(file);
        }
    }
    return true;
}

bool IosKernel::SyncHostFile(const std::string& virtual_path, const NandFile& file) const {
    if (nand_host_dir_.empty()) {
        return true;
    }
    namespace fs = std::filesystem;
    const fs::path target = fs::path(nand_host_dir_) / virtual_path.substr(1);
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) {
        return false;
    }
    const fs::path tmp = target.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        if (!file.data.empty()) {
            out.write(reinterpret_cast<const char*>(file.data.data()),
                      static_cast<std::streamsize>(file.data.size()));
        }
        if (!out.good()) {
            return false;
        }
    }
    fs::rename(tmp, target, ec);
    return !ec;
}

bool IosKernel::RemoveHostPath(const std::string& virtual_path) const {
    if (nand_host_dir_.empty() || virtual_path == "/") {
        return true;
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::remove_all(fs::path(nand_host_dir_) / virtual_path.substr(1), ec);
    return !ec;
}

void IosKernel::EnableRemoteFixture(size_t remote_count, SensorBar bar) {
    remote_fixture_ = true;
    remote_count_ = std::clamp<size_t>(remote_count, 1u, BtHciDevice::kMaxRemotes);
    sensor_bar_ = bar;
    sysconf_ = BuildDefaultSysconf(true, remote_count_, sensor_bar_);
    bt_hci_.EnableRemoteFixture(true, remote_count_);
}

std::vector<uint8_t> IosKernel::BuildDefaultSysconf(bool remote_fixture, size_t remote_count, SensorBar bar) {
    struct SysconfEntry {
        uint8_t type;
        const char* name;
        uint8_t value;
    };
    const SysconfEntry kDefaults[] = {
        {kScTypeByte, "IPL.AR", 0},   // 4:3
        {kScTypeBool, "IPL.E60", 0},  // 60Hz off
        {kScTypeByte, "IPL.LNG", 1},  // English
        {kScTypeByte, "IPL.PGS", 0},  // Interlaced
        {kScTypeByte, "IPL.SND", 1},  // Stereo
        {kScTypeByte, "IPL.SSV", 0},  // Screen saver off
        {kScTypeByte, "BT.BAR", static_cast<uint8_t>(bar)},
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
        const auto info = BtHciDevice::RemoteDeviceInfo(remote_count);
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
    const auto it = nand_files_.find(path);
    if (it != nand_files_.end()) {
        return &it->second.data;
    }
    return nullptr;
}

IosKernel::NandFile* IosKernel::FindMutableNandFile(const std::string& path) noexcept {
    const auto it = nand_files_.find(path);
    return it != nand_files_.end() ? &it->second : nullptr;
}

bool IosKernel::DirectoryExists(const std::string& path) const noexcept {
    return nand_dirs_.find(path) != nand_dirs_.end();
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
    std::string open_path = path;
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
    } else if (NormalizeNandPath(path, open_path) && FindVirtualFile(open_path) != nullptr) {
        if ((open_path == kSysconfPath || open_path == kSettingPath) && (mode & 2u) != 0) {
            return kResultAccessInternal;
        }
        device = Device::VirtualFile;
    } else {
        return kResultNoExistsInternal;
    }

    for (size_t i = 0; i < fds_.size(); ++i) {
        if (fds_[i].device == Device::Unused) {
            fds_[i] = FdSlot{device, open_path, 0u, mode};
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

int32_t IosKernel::Write(int32_t fd, uint32_t buf_addr, int32_t length) noexcept {
    FdSlot* slot = GetSlot(fd);
    if (slot == nullptr || length < 0) {
        return kResultInvalid;
    }
    if (slot->device != Device::VirtualFile || (slot->mode & 2u) == 0u) {
        return kResultAccessInternal;
    }
    NandFile* file = FindMutableNandFile(slot->path);
    if (file == nullptr) {
        return kResultAccessInternal;
    }
    if (length == 0) {
        return 0;
    }
    const size_t len = static_cast<size_t>(length);
    std::vector<uint8_t> staging(len);
    if (!ReadGuestBytes(buf_addr, staging.data(), len)) {
        return kResultInvalid;
    }
    const size_t end = static_cast<size_t>(slot->position) + len;
    if (end > file->data.size()) {
        file->data.resize(end, 0u);
    }
    std::memcpy(file->data.data() + slot->position, staging.data(), len);
    slot->position = static_cast<uint32_t>(end);
    if (!SyncHostFile(slot->path, *file)) {
        return kResultAccessInternal;
    }
    return length;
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
    case kFsIoctlCreateDir: {
        uint8_t req[kFsFileIoctlSize]{};
        if (in_addr == 0 || in_len < kFsFileIoctlSize ||
            !ReadGuestBytes(in_addr, req, sizeof(req))) {
            return {kResultInvalid, kResultInvalid, true};
        }
        const char* raw_ptr = reinterpret_cast<const char*>(req + 6u);
        const size_t raw_len = ::strnlen(raw_ptr, 64u);
        std::string path;
        if (raw_len >= 64u || !NormalizeNandPath(std::string_view(raw_ptr, raw_len), path)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (DirectoryExists(path) || FindVirtualFile(path) != nullptr) {
            return {kResultExists, kResultExists, true};
        }
        if (!DirectoryExists(ParentVirtualPath(path))) {
            return {kResultNoExists, kResultNoExists, true};
        }
        nand_dirs_.insert(path);
        if (!nand_host_dir_.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(
                std::filesystem::path(nand_host_dir_) / path.substr(1), ec);
        }
        return {kResultOk, kResultOk, true};
    }
    case kFsIoctlCreateFile: {
        uint8_t req[kFsFileIoctlSize]{};
        if (in_addr == 0 || in_len < kFsFileIoctlSize ||
            !ReadGuestBytes(in_addr, req, sizeof(req))) {
            return {kResultInvalid, kResultInvalid, true};
        }
        const char* raw_ptr = reinterpret_cast<const char*>(req + 6u);
        const size_t raw_len = ::strnlen(raw_ptr, 64u);
        std::string path;
        if (raw_len >= 64u || !NormalizeNandPath(std::string_view(raw_ptr, raw_len), path)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (DirectoryExists(path) || FindVirtualFile(path) != nullptr) {
            return {kResultExists, kResultExists, true};
        }
        if (!DirectoryExists(ParentVirtualPath(path))) {
            return {kResultNoExists, kResultNoExists, true};
        }
        NandFile file;
        file.owner_id = ReadBe32(req + 0u);
        file.group_id = ReadBe16(req + 4u);
        file.owner_perm = req[0x46u];
        file.group_perm = req[0x47u];
        file.other_perm = req[0x48u];
        file.attr = req[0x49u];
        if (!SyncHostFile(path, file)) {
            return {kResultAccessInternal, kResultAccessInternal, true};
        }
        nand_files_.emplace(std::move(path), std::move(file));
        return {kResultOk, kResultOk, true};
    }
    case kFsIoctlDeletePath: {
        std::string raw_path;
        std::string path;
        if (in_len < 64u || !ReadGuestString(in_addr, raw_path, 64u) ||
            !NormalizeNandPath(raw_path, path) || path == "/") {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (path == kSysconfPath || path == kSettingPath) {
            return {kResultAccessInternal, kResultAccessInternal, true};
        }
        if (nand_files_.erase(path) > 0u) {
            RemoveHostPath(path);
            return {kResultOk, kResultOk, true};
        }
        if (nand_dirs_.find(path) == nand_dirs_.end()) {
            return {kResultNoExists, kResultNoExists, true};
        }
        const std::string prefix = path + "/";
        for (auto it = nand_files_.begin(); it != nand_files_.end();) {
            if (it->first.starts_with(prefix)) {
                it = nand_files_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = nand_dirs_.begin(); it != nand_dirs_.end();) {
            if (*it == path || it->starts_with(prefix)) {
                it = nand_dirs_.erase(it);
            } else {
                ++it;
            }
        }
        RemoveHostPath(path);
        return {kResultOk, kResultOk, true};
    }
    case kFsIoctlRenamePath: {
        std::string raw_from, raw_to, from, to;
        if (in_len < 128u || !ReadGuestString(in_addr, raw_from, 64u) ||
            !ReadGuestString(in_addr + 64u, raw_to, 64u) ||
            !NormalizeNandPath(raw_from, from) || !NormalizeNandPath(raw_to, to) ||
            from == "/" || to == "/") {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(ParentVirtualPath(to))) {
            return {kResultNoExists, kResultNoExists, true};
        }
        auto file_it = nand_files_.find(from);
        if (file_it != nand_files_.end()) {
            NandFile moved = std::move(file_it->second);
            nand_files_.erase(file_it);
            nand_files_[to] = std::move(moved);
            if (!nand_host_dir_.empty()) {
                RemoveHostPath(from);
                SyncHostFile(to, nand_files_[to]);
            }
            return {kResultOk, kResultOk, true};
        }
        return {kResultNoExists, kResultNoExists, true};
    }
    case kFsIoctlGetStats: {
        if (out_addr == 0 || out_len < 0x1Cu) {
            return {kResultInvalid, kResultInvalid, true};
        }
        constexpr uint32_t kBlockSize = 0x4000u;
        uint32_t used_blocks = 1u;
        for (const auto& [_, file] : nand_files_) {
            used_blocks += static_cast<uint32_t>((file.data.size() + kBlockSize - 1u) / kBlockSize);
        }
        ZeroGuestRange(out_addr, 0x1Cu);
        WriteGuestBe32(out_addr + 0x00u, kBlockSize);
        WriteGuestBe32(out_addr + 0x04u, 0x4000u);
        WriteGuestBe32(out_addr + 0x08u, used_blocks);
        WriteGuestBe32(out_addr + 0x14u, 0x1000u);
        WriteGuestBe32(out_addr + 0x18u, static_cast<uint32_t>(nand_files_.size() + 2u));
        return {kResultOk, kResultOk, true};
    }
    case kFsIoctlShutdown:
        return {kResultOk, kResultOk, true};
    case kFsIoctlReadDir: {
        std::string raw_path, path;
        if (!ReadGuestString(in_addr, raw_path) || out_addr == 0 || out_len < 4u ||
            !NormalizeNandPath(raw_path, path)) {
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
        std::string raw_path, path;
        if (in_len < 64u || !ReadGuestString(in_addr, raw_path, 64u) ||
            !NormalizeNandPath(raw_path, path) || out_addr == 0 || out_len < kFsFileIoctlSize) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(path) && FindVirtualFile(path) == nullptr) {
            return {kResultNoExists, kResultNoExists, true};
        }
        ZeroGuestRange(out_addr, kFsFileIoctlSize);
        if (const auto* nf = FindMutableNandFile(path)) {
            WriteGuestBe32(out_addr + 0u, nf->owner_id);
            WriteGuestBe16(out_addr + 4u, nf->group_id);
            const uint8_t meta[4]{nf->owner_perm, nf->group_perm, nf->other_perm, nf->attr};
            WriteGuestBytes(out_addr + 0x46u, meta, sizeof(meta));
        } else {
            WriteGuestBe16(out_addr + 4u, 1u);
        }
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
        std::string raw_path, path;
        if (!read_vec(0u, path_base, path_len) || path_len == 0u ||
            !ReadGuestString(path_base, raw_path, path_len) ||
            !NormalizeNandPath(raw_path, path)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (FindVirtualFile(path) != nullptr) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(path)) {
            return {kResultNoExists, kResultNoExists, true};
        }

        std::set<std::string> children;
        std::string child_name;
        for (const auto& dir : nand_dirs_) {
            if (IsDirectChild(path, dir, child_name)) {
                children.insert(child_name);
            }
        }
        for (const auto& [file_path, _] : nand_files_) {
            if (IsDirectChild(path, file_path, child_name)) {
                children.insert(child_name);
            }
        }
        if (IsDirectChild(path, kSysconfPath, child_name)) {
            children.insert(child_name);
        }
        if (IsDirectChild(path, kSettingPath, child_name)) {
            children.insert(child_name);
        }

        uint32_t max_count = static_cast<uint32_t>(children.size());
        if (in_count >= 2u && out_count >= 2u) {
            uint32_t max_base = 0, max_len = 0;
            uint32_t names_base = 0, names_len = 0;
            if (!read_vec(1u, max_base, max_len) || max_len < 4u ||
                !ReadGuestBe32(max_base, max_count) ||
                !read_vec(2u, names_base, names_len)) {
                return {kResultInvalid, kResultInvalid, true};
            }
            const uint32_t cap = std::min(max_count, names_len / static_cast<uint32_t>(kFsDirNameStride));
            uint32_t written = 0;
            for (const auto& name : children) {
                if (written >= cap) {
                    break;
                }
                uint8_t slot_name[kFsDirNameStride]{};
                const size_t copy_len = std::min<size_t>(name.size(), kFsDirNameStride - 1u);
                std::memcpy(slot_name, name.data(), copy_len);
                if (!WriteGuestBytes(names_base + written * static_cast<uint32_t>(kFsDirNameStride),
                                     slot_name, sizeof(slot_name))) {
                    return {kResultInvalid, kResultInvalid, true};
                }
                ++written;
            }
            max_count = written;
        }

        uint32_t count_base = 0;
        uint32_t count_len = 0;
        if (!read_vec(in_count + out_count - 1u, count_base, count_len) || count_len < 4u ||
            !WriteGuestBe32(count_base, max_count)) {
            return {kResultInvalid, kResultInvalid, true};
        }
        return {kResultOk, kResultOk, true};
    }
    if (cmd == kFsIoctlvGetUsage) {
        uint32_t path_base = 0, path_len = 0;
        uint32_t blocks_base = 0, blocks_len = 0, files_base = 0, files_len = 0;
        std::string raw_path, path;
        if (in_count != 1 || out_count != 2 || vectors_addr > UINT32_MAX - 23u ||
            !read_vec(0, path_base, path_len) || path_len == 0 || path_len > 64 ||
            path_base > UINT32_MAX - path_len || !ReadGuestString(path_base, raw_path, path_len) ||
            !NormalizeNandPath(raw_path, path) ||
            !read_vec(1, blocks_base, blocks_len) || blocks_len < 4 || blocks_base == 0 ||
            !read_vec(2, files_base, files_len) || files_len < 4 || files_base == 0) {
            return {kResultInvalid, kResultInvalid, true};
        }
        if (!DirectoryExists(path)) {
            return {kResultNoExists, kResultNoExists, true};
        }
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
        for (const auto& [file_path, entry] : nand_files_) {
            add(file_path, entry.data.size());
        }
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
