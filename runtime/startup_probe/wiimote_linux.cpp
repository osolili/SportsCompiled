#include "startup_probe/wiimote_linux.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace sportscompiled::probe {

namespace {

constexpr uint16_t kCoreButtonMask = 0x9F1Fu;
constexpr uint16_t kAfBluetooth = 31u;
constexpr int kBtProtoL2cap = 0;
constexpr uint16_t kPsmHidControl = 0x0011u;
constexpr uint16_t kPsmHidInterrupt = 0x0013u;

// Kernel sockaddr_l2 ABI (avoids requiring libbluetooth-dev headers).
struct SockAddrL2 {
    sa_family_t l2_family;
    unsigned short l2_psm;
    uint8_t l2_bdaddr[6];
    unsigned short l2_cid;
    uint8_t l2_bdaddr_type;
};

bool HasVisibleIrBytes(const std::array<uint8_t, 12>& ir) noexcept {
    return std::any_of(ir.begin(), ir.end(), [](uint8_t b) { return b != 0xFFu; });
}

void UnpackBasicIrPair(std::span<const uint8_t> five_bytes, uint8_t* dst6) noexcept {
    if (five_bytes.size() < 5u) {
        return;
    }
    const uint8_t x0 = five_bytes[0];
    const uint8_t y0 = five_bytes[1];
    const uint8_t mix = five_bytes[2];
    const uint8_t x1 = five_bytes[3];
    const uint8_t y1 = five_bytes[4];
    const uint8_t x0_hi = (mix >> 4u) & 0x03u;
    const uint8_t y0_hi = (mix >> 6u) & 0x03u;
    const uint8_t x1_hi = mix & 0x03u;
    const uint8_t y1_hi = (mix >> 2u) & 0x03u;
    if (!(x0 == 0xFFu && y0 == 0xFFu && (mix & 0xF0u) == 0xF0u)) {
        dst6[0] = x0;
        dst6[1] = y0;
        dst6[2] = static_cast<uint8_t>((y0_hi << 6u) | (x0_hi << 4u) | 4u);
    }
    if (!(x1 == 0xFFu && y1 == 0xFFu && (mix & 0x0Fu) == 0x0Fu)) {
        dst6[3] = x1;
        dst6[4] = y1;
        dst6[5] = static_cast<uint8_t>((y1_hi << 6u) | (x1_hi << 4u) | 4u);
    }
}

int ConnectL2capChannel(const std::array<uint8_t, 6>& bdaddr_le, uint16_t psm) noexcept {
    const int fd = ::socket(kAfBluetooth, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC,
                            kBtProtoL2cap);
    if (fd < 0) {
        return -1;
    }
    SockAddrL2 addr{};
    addr.l2_family = kAfBluetooth;
    addr.l2_psm = psm; // Host is little-endian on x86_64/ARM64 Linux.
    std::memcpy(addr.l2_bdaddr, bdaddr_le.data(), 6u);
    const int rc = ::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        ::close(fd);
        return -1;
    }
    if (rc < 0) {
        pollfd pfd{fd, POLLOUT, 0};
        if (::poll(&pfd, 1, 1500) <= 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            ::close(fd);
            return -1;
        }
        int so_err = 0;
        socklen_t len = sizeof(so_err);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) != 0 || so_err != 0) {
            ::close(fd);
            return -1;
        }
    }
    return fd;
}

std::string ReadSmallFile(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) {
        return {};
    }
    std::string content;
    std::string line;
    while (std::getline(in, line)) {
        content += line;
        content.push_back('\n');
    }
    return content;
}

std::vector<uint8_t> MakeIrRegisterWrite(uint32_t address, std::initializer_list<uint8_t> data) {
    std::vector<uint8_t> out{
        0x16u,
        0x04u, // register space (not EEPROM)
        static_cast<uint8_t>((address >> 16u) & 0xFFu),
        static_cast<uint8_t>((address >> 8u) & 0xFFu),
        static_cast<uint8_t>(address & 0xFFu),
        static_cast<uint8_t>(data.size()),
    };
    out.insert(out.end(), data.begin(), data.end());
    out.resize(22u, 0u);
    return out;
}

} // namespace

bool ParseBluetoothMac(std::string_view mac, std::array<uint8_t, 6>& bdaddr_le) noexcept {
    if (mac.size() != 17u) {
        return false;
    }
    const auto hex_val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < 6u; ++i) {
        const size_t pos = i * 3u;
        const int hi = hex_val(mac[pos]);
        const int lo = hex_val(mac[pos + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        if (i < 5u && mac[pos + 2u] != ':' && mac[pos + 2u] != '-') {
            return false;
        }
        bdaddr_le[5u - i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool ParseWiimoteSpec(std::string_view spec, WiimoteTransport& transport, std::string& target) {
    if (spec.empty() || spec == "auto") {
        transport = WiimoteTransport::AutoHidraw;
        target = "auto";
        return true;
    }
    if (spec.front() == '/') {
        transport = WiimoteTransport::HidrawPath;
        target = std::string(spec);
        return true;
    }
    std::array<uint8_t, 6> unused{};
    if (ParseBluetoothMac(spec, unused)) {
        transport = WiimoteTransport::BluezL2capMac;
        target = std::string(spec);
        return true;
    }
    return false;
}

bool IsWiiRemoteHidrawUevent(std::string_view uevent) noexcept {
    std::string upper;
    upper.reserve(uevent.size());
    for (char ch : uevent) {
        upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    const bool known_id = upper.find("HID_ID=0005:0000057E:00000306") != std::string::npos ||
                          upper.find("HID_ID=0005:0000057E:00000330") != std::string::npos;
    if (known_id) {
        return true;
    }
    return upper.find("NINTENDO WII REMOTE") != std::string::npos ||
           upper.find("NINTENDO RVL-CNT-01") != std::string::npos;
}

bool ParseWiimoteHidReport(std::span<const uint8_t> raw, WiimoteSample& out) noexcept {
    if (!raw.empty() && raw[0] == 0xA1u) {
        raw = raw.subspan(1u);
    }
    if (raw.size() < 3u) {
        return false;
    }
    const uint8_t report_id = raw[0];
    WiimoteSample parsed;
    parsed.buttons = static_cast<uint16_t>((raw[1] | (static_cast<uint16_t>(raw[2]) << 8u)) &
                                           kCoreButtonMask);
    switch (report_id) {
    case 0x30u:
        out = parsed;
        return true;
    case 0x31u:
        if (raw.size() < 6u) return false;
        parsed.accel = {raw[3], raw[4], raw[5]};
        parsed.has_accel = true;
        out = parsed;
        return true;
    case 0x33u:
        if (raw.size() < 18u) return false;
        parsed.accel = {raw[3], raw[4], raw[5]};
        parsed.has_accel = true;
        std::copy_n(raw.data() + 6u, 12u, parsed.raw_ir.begin());
        parsed.has_ir = true;
        parsed.ir_visible = HasVisibleIrBytes(parsed.raw_ir);
        out = parsed;
        return true;
    case 0x35u:
        if (raw.size() < 22u) return false;
        parsed.accel = {raw[3], raw[4], raw[5]};
        parsed.has_accel = true;
        out = parsed;
        return true;
    case 0x37u:
        if (raw.size() < 22u) return false;
        parsed.accel = {raw[3], raw[4], raw[5]};
        parsed.has_accel = true;
        UnpackBasicIrPair(raw.subspan(6u, 5u), parsed.raw_ir.data());
        UnpackBasicIrPair(raw.subspan(11u, 5u), parsed.raw_ir.data() + 6u);
        parsed.has_ir = true;
        parsed.ir_visible = HasVisibleIrBytes(parsed.raw_ir);
        out = parsed;
        return true;
    default:
        return false;
    }
}

std::vector<std::vector<uint8_t>> BuildWiimoteInitSequence(uint8_t player_slot,
                                                           bool include_l2cap_prefix) {
    const uint8_t led_mask = static_cast<uint8_t>(0x10u << (player_slot & 3u));
    std::vector<std::vector<uint8_t>> seq{
        {0x11u, led_mask},
        {0x13u, 0x04u},
        {0x1Au, 0x04u},
        MakeIrRegisterWrite(0xB00030u, {0x08u}),
        MakeIrRegisterWrite(0xB00000u, {0x02u, 0x00u, 0x00u, 0x71u, 0x01u, 0x00u, 0xAAu, 0x00u, 0x64u}),
        MakeIrRegisterWrite(0xB0001Au, {0x63u, 0x03u}),
        MakeIrRegisterWrite(0xB00033u, {0x03u}), // Extended IR mode
        MakeIrRegisterWrite(0xB00030u, {0x08u}),
        {0x12u, 0x04u, 0x33u}, // continuous buttons, acceleration and extended IR
    };
    if (include_l2cap_prefix) {
        for (auto& cmd : seq) {
            cmd.insert(cmd.begin(), 0xA2u); // HID DATA (Output) on the interrupt channel, including -TR
        }
    }
    return seq;
}

WiimoteClient::~WiimoteClient() {
    Close();
}

void WiimoteClient::Close() noexcept {
    if (hidraw_fd_ >= 0) {
        ::close(hidraw_fd_);
        hidraw_fd_ = -1;
    }
    if (intr_fd_ >= 0) {
        ::close(intr_fd_);
        intr_fd_ = -1;
    }
    if (ctrl_fd_ >= 0) {
        ::close(ctrl_fd_);
        ctrl_fd_ = -1;
    }
    active_target_.clear();
    desc_.clear();
    has_last_state_ = false;
}

bool WiimoteClient::SendInitSequence(bool l2cap_prefix) noexcept {
    const int fd = l2cap_prefix ? intr_fd_ : hidraw_fd_;
    if (fd < 0) {
        return false;
    }
    const auto cmds = BuildWiimoteInitSequence(player_slot_, l2cap_prefix);
    for (size_t i = 0; i < cmds.size(); ++i) {
        const auto& cmd = cmds[i];
        ssize_t written;
        do {
            written = l2cap_prefix ? ::send(fd, cmd.data(), cmd.size(), MSG_NOSIGNAL) :
                                     ::write(fd, cmd.data(), cmd.size());
        } while (written < 0 && errno == EINTR);
        if (written != static_cast<ssize_t>(cmd.size())) {
            std::fprintf(stderr, "[wiimote] player %u on %s: setup command %zu/%zu "
                         "(report 0x%02x) failed: %s\n",
                         static_cast<unsigned>(player_slot_) + 1u, active_target_.c_str(),
                         i + 1, cmds.size(), static_cast<unsigned>(cmd[l2cap_prefix ? 1 : 0]),
                         written < 0 ? std::strerror(errno) : "incomplete report write");
            Close();
            return false;
        }
        // Small gap between IR camera register writes matches Wii WPAD timing.
        if (i >= 2u && i + 1 < cmds.size()) {
            ::usleep(10000);
        }
    }
    return true;
}

bool WiimoteClient::OpenHidrawPath(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        if (errno == EACCES && !warned_perm_) {
            warned_perm_ = true;
            std::fprintf(stderr,
                         "[wiimote] cannot open %s (permission denied; add udev uaccess rule "
                         "for 057e:0306 / 057e:0330 or pair via MAC)\n",
                         path.c_str());
        }
        return false;
    }
    hidraw_fd_ = fd;
    active_target_ = path;
    desc_ = path;
    return SendInitSequence(false);
}

bool WiimoteClient::OpenAutoHidraw(const std::vector<std::string>& claimed_paths) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path sys_hidraw("/sys/class/hidraw");
    if (!fs::exists(sys_hidraw, ec)) {
        return false;
    }
    std::vector<std::string> candidates;
    for (const auto& entry : fs::directory_iterator(sys_hidraw, ec)) {
        const std::string name = entry.path().filename().string();
        const std::string uevent = ReadSmallFile(entry.path() / "device/uevent");
        if (IsWiiRemoteHidrawUevent(uevent)) {
            candidates.push_back("/dev/" + name);
        }
    }
    std::sort(candidates.begin(), candidates.end());
    for (const auto& dev_path : candidates) {
        if (std::find(claimed_paths.begin(), claimed_paths.end(), dev_path) != claimed_paths.end()) {
            continue;
        }
        if (OpenHidrawPath(dev_path)) {
            return true;
        }
    }
    return false;
}

bool WiimoteClient::OpenBluezL2cap(const std::string& mac) {
    std::array<uint8_t, 6> bdaddr_le{};
    if (!ParseBluetoothMac(mac, bdaddr_le)) {
        return false;
    }
    const int ctrl = ConnectL2capChannel(bdaddr_le, kPsmHidControl);
    if (ctrl < 0) {
        return false;
    }
    const int intr = ConnectL2capChannel(bdaddr_le, kPsmHidInterrupt);
    if (intr < 0) {
        ::close(ctrl);
        return false;
    }
    ctrl_fd_ = ctrl;
    intr_fd_ = intr;
    active_target_ = mac;
    desc_ = "L2CAP " + mac;
    return SendInitSequence(true);
}

bool WiimoteClient::Open(std::string_view spec, uint8_t player_slot,
                         const std::vector<std::string>& claimed_paths) {
    Close();
    if (!ParseWiimoteSpec(spec, transport_, target_)) {
        return false;
    }
    spec_ = std::string(spec);
    player_slot_ = player_slot & 3u;
    last_scan_ = Clock::now();
    switch (transport_) {
    case WiimoteTransport::AutoHidraw:
        if (!OpenAutoHidraw(claimed_paths)) {
            desc_ = "auto hidraw (waiting for paired Wii Remote)";
        }
        return true; // Non-fatal if controller connects after launch.
    case WiimoteTransport::HidrawPath:
        return OpenHidrawPath(target_);
    case WiimoteTransport::BluezL2capMac:
        return OpenBluezL2cap(target_);
    }
    return false;
}

bool WiimoteClient::Poll(std::vector<WiimoteSample>& out,
                         const std::vector<std::string>& claimed_paths) {
    out.clear();
    const auto now = Clock::now();
    if (!IsConnected()) {
        if (transport_ == WiimoteTransport::AutoHidraw &&
            (now - last_scan_ >= std::chrono::seconds(2))) {
            last_scan_ = now;
            if (OpenAutoHidraw(claimed_paths)) {
                std::fprintf(stderr, "[wiimote] connected slot %u via %s\n",
                             static_cast<unsigned>(player_slot_ + 1u), active_target_.c_str());
            }
        }
        return false;
    }

    // Drain any control-channel HID handshake ACKs so the L2CAP socket buffer stays clear.
    if (ctrl_fd_ >= 0) {
        std::array<uint8_t, 64> ack{};
        while (::recv(ctrl_fd_, ack.data(), ack.size(), MSG_DONTWAIT) > 0) {
        }
    }

    const int read_fd = hidraw_fd_ >= 0 ? hidraw_fd_ : intr_fd_;
    std::array<uint8_t, 64> buf{};
    for (int i = 0; i < 32; ++i) {
        const ssize_t n = hidraw_fd_ >= 0 ?
                              ::read(read_fd, buf.data(), buf.size()) :
                              ::recv(read_fd, buf.data(), buf.size(), MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                break;
            }
            std::fprintf(stderr, "[wiimote] disconnected %s (%s)\n", active_target_.c_str(),
                         std::strerror(errno));
            Close();
            break;
        }
        if (n == 0) {
            Close();
            break;
        }
        WiimoteSample sample;
        if (ParseWiimoteHidReport({buf.data(), static_cast<size_t>(n)}, sample)) {
            if (!sample.has_accel && has_last_state_) {
                sample.accel = last_state_.accel;
                sample.has_accel = last_state_.has_accel;
            }
            if (!sample.has_ir && has_last_state_) {
                sample.raw_ir = last_state_.raw_ir;
                sample.has_ir = last_state_.has_ir;
                sample.ir_visible = last_state_.ir_visible;
            }
            last_state_ = sample;
            has_last_state_ = true;
            out.push_back(sample);
        }
    }
    return !out.empty();
}

} // namespace sportscompiled::probe
