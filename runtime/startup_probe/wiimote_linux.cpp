#include "startup_probe/wiimote_linux.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace sportscompiled::probe {

namespace {

constexpr uint16_t kCoreButtonMask = 0x9F1Fu;

constexpr uint8_t ReportMode(WiimoteInput input) {
    return input == WiimoteInput::Motion ? 0x31 : input == WiimoteInput::Nunchuk ? 0x37 : 0x33;
}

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

std::vector<uint8_t> MakeRegisterWrite(uint32_t address, std::initializer_list<uint8_t> data) {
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

IrObservation ReadIrDots(const std::array<uint8_t, 12>& raw) noexcept {
    IrObservation visible;
    for (size_t i = 0; i < raw.size(); i += 3) {
        const unsigned high = raw[i + 2];
        const IrDot dot{raw[i] | ((high & 0x30) << 4), raw[i + 1] | ((high & 0xC0) << 2)};
        if (dot.x >= 1023 || dot.y == 0 || dot.y >= 768) continue;
        const auto end = visible.dots.begin() + visible.count;
        if (std::find(visible.dots.begin(), end, dot) == end) visible.dots[visible.count++] = dot;
    }
    return visible;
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
    if ((report_id == 0x35 || report_id == 0x37) && raw.size() >= 22) {
        const auto offset = report_id == 0x37 ? 16 : 6;
        std::copy_n(raw.begin() + offset, parsed.nunchuk.size(), parsed.nunchuk.begin());
        const auto blank = [&](uint8_t byte) {
            return std::all_of(parsed.nunchuk.begin(), parsed.nunchuk.end(),
                               [byte](uint8_t value) { return value == byte; });
        };
        parsed.has_nunchuk = !blank(0) && !blank(0xFF);
    }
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
        parsed.ir_visible = ReadIrDots(parsed.raw_ir).count != 0;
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
        parsed.ir_visible = ReadIrDots(parsed.raw_ir).count != 0;
        out = parsed;
        return true;
    default:
        return false;
    }
}

std::vector<std::vector<uint8_t>> BuildWiimoteInitSequence(uint8_t player_slot,
                                                           bool include_l2cap_prefix, WiimoteInput input) {
    const uint8_t led_mask = kPlayerLeds[player_slot % kPlayerLeds.size()];
    std::vector<std::vector<uint8_t>> seq{{0x11u, led_mask}};
    if (input == WiimoteInput::Motion) {
        // A remote might still have its IR camera on from the stock game.
        // Each continuous input report shrinks from 18 to 6 bytes.
        seq.insert(seq.end(), {{0x13, 0}, {0x1A, 0}});
    } else {
        const bool nunchuk = input == WiimoteInput::Nunchuk;
        if (nunchuk) {
            // Ask the attached extension to supply plain six-byte samples.
            seq.push_back(MakeRegisterWrite(0xA400F0u, {0x55}));
            seq.push_back(MakeRegisterWrite(0xA400FBu, {0}));
        }
        const uint8_t camera_mode = nunchuk ? 1 : 3;
        seq.insert(seq.end(), {
            {0x13u, 0x04u},
            {0x1Au, 0x04u},
            MakeRegisterWrite(0xB00030u, {0x08u}),
            MakeRegisterWrite(0xB00000u, {0x02u, 0x00u, 0x00u, 0x71u, 0x01u, 0x00u, 0xAAu, 0x00u, 0x64u}),
            MakeRegisterWrite(0xB0001Au, {0x63u, 0x03u}),
            MakeRegisterWrite(0xB00033u, {camera_mode}),
            MakeRegisterWrite(0xB00030u, {0x08u}),
        });
    }
    seq.push_back({0x12, 0x04, ReportMode(input)});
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

bool WiimoteClient::WriteCommand(std::span<const uint8_t> command) noexcept {
    const bool hidraw = hidraw_fd_ >= 0;
    if (hidraw) command = command.subspan(1); // Linux supplies the HIDP prefix.
    ssize_t written;
    do {
        written = hidraw ? ::write(hidraw_fd_, command.data(), command.size())
                         : ::send(intr_fd_, command.data(), command.size(), MSG_NOSIGNAL);
    } while (written < 0 && errno == EINTR);
    if (written >= 0 && written != static_cast<ssize_t>(command.size())) errno = EIO;
    return written == static_cast<ssize_t>(command.size());
}

bool WiimoteClient::SetPlayerLeds(uint8_t player_slot) noexcept {
    if (!IsConnected() || player_slot >= kPlayerLeds.size()) return false;
    if (!WriteCommand(std::array<uint8_t, 3>{0xA2, 0x11, kPlayerLeds[player_slot]})) return false;
    player_slot_ = player_slot;
    return true;
}

static std::filesystem::path SysfsNode(int fd) {
    struct stat st{};
    if (::fstat(fd, &st) || !S_ISCHR(st.st_mode)) return {};
    return "/sys/dev/char/" + std::to_string(major(st.st_rdev)) + ":" + std::to_string(minor(st.st_rdev));
}

void WiimoteClient::EnableRumble() {
    namespace fs = std::filesystem;
    if (hidraw_fd_ < 0 || rumble_fd_ >= 0) return;
    hidraw_devinfo hid{};
    if (::ioctl(hidraw_fd_, HIDIOCGRAWINFO, &hid) || hid.bustype != BUS_BLUETOOTH ||
        hid.vendor != 0x057e || (hid.product != 0x0306 && hid.product != 0x0330)) return;

    // hid-wiimote creates the event node asynchronously after hidraw.
    // Resolve the parent once and check the opened descriptor too, since a
    // replacement during pairing can reuse either device number.
    const auto node = SysfsNode(hidraw_fd_);
    if (node.empty()) return;
    std::error_code ec;
    const auto root = fs::canonical(node / "device", ec);
    if (ec) return;
    const auto uevent = ReadSmallFile(root / "uevent");
    if (!IsWiiRemoteHidrawUevent(uevent) || (!hid_identity_.empty() &&
        uevent.find("\nHID_UNIQ=" + hid_identity_ + "\n") == std::string::npos)) return;
    for (fs::directory_iterator inputs(root / "input", ec), end; !ec && inputs != end; inputs.increment(ec)) {
        if (ReadSmallFile(inputs->path() / "name") != "Nintendo Wii Remote\n") continue;
        std::error_code err;
        for (fs::directory_iterator events(inputs->path(), err); !err && events != end; events.increment(err)) {
            const auto name = events->path().filename().string();
            if (!name.starts_with("event")) continue;
            const int fd = ::open(("/dev/input/" + name).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            input_id id{};
            ff_effect effect{};
            effect.type = FF_RUMBLE;
            effect.id = -1;
            effect.u.rumble.strong_magnitude = 0xffff;
            effect.replay.length = 55;
            if (fs::equivalent(events->path(), SysfsNode(fd), err) && !::ioctl(fd, EVIOCGID, &id) &&
                id.bustype == hid.bustype && id.vendor == hid.vendor && id.product == hid.product &&
                !::ioctl(fd, EVIOCSFF, &effect)) {
                rumble_fd_ = fd;
                rumble_effect_ = static_cast<uint16_t>(effect.id);
                retry_rumble_at_ = {};
                return;
            }
            ::close(fd);
        }
    }
    if (rumble_retries_++ < 5) retry_rumble_at_ = Clock::now() + std::chrono::milliseconds{500};
}

bool WiimoteClient::PulseRumble() noexcept {
    if (rumble_fd_ < 0) return false;
    input_event event{};
    event.type = EV_FF;
    event.code = rumble_effect_;
    event.value = 1;
    ssize_t n;
    do {
        n = ::write(rumble_fd_, &event, sizeof(event));
    } while (n < 0 && errno == EINTR);
    return n == sizeof(event);
}

void WiimoteClient::Close() noexcept {
    if (rumble_fd_ >= 0) {
        ::close(rumble_fd_); // Removes the effect and stops any outstanding pulse.
        rumble_fd_ = -1;
    }
    retry_rumble_at_ = {};
    rumble_retries_ = 0;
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
    restore_mode_at_ = next_mode_write_ = {};
}

void WiimoteClient::RestoreReportMode() noexcept {
    if (!IsConnected() || restore_mode_at_ == Clock::time_point{}) return;
    const auto now = Clock::now();
    if (now < restore_mode_at_ || now < next_mode_write_) return;
    next_mode_write_ = now + std::chrono::milliseconds{250};
    if (WriteCommand(std::array<uint8_t, 4>{0xA2, 0x12, 0x04, ReportMode(input_)})) {
        restore_mode_at_ = {};
    } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
        std::fprintf(stderr, "[wiimote] cannot restore input on %s: %s\n",
                     active_target_.c_str(), std::strerror(errno));
        Close();
    }
}

bool WiimoteClient::SendInitSequence() noexcept {
    if (!IsConnected()) return false;
    const auto cmds = BuildWiimoteInitSequence(player_slot_, true, input_);
    for (size_t i = 0; i < cmds.size(); ++i) {
        const auto& cmd = cmds[i];
        const auto report = cmd[1];
        if (!WriteCommand(cmd)) {
            std::fprintf(stderr, "[wiimote] player %u on %s: setup command %zu/%zu "
                         "(report 0x%02x) failed: %s\n",
                         static_cast<unsigned>(player_slot_) + 1u, active_target_.c_str(),
                         i + 1, cmds.size(), static_cast<unsigned>(report), std::strerror(errno));
            Close();
            return false;
        }
        // Allow time for each register write before the next command.
        if (report == 0x16 || (report == 0x1A && input_ != WiimoteInput::Motion)) {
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
    // The device node can be reused while a controller is out of range.
    // Never send setup commands to a different remote in that case.
    std::array<char, 128> identity{};
    if (::ioctl(fd, HIDIOCGRAWUNIQ(identity.size() - 1), identity.data()) < 0) identity[0] = 0;
    if (!hid_identity_.empty() && hid_identity_ != identity.data()) {
        ::close(fd);
        return false;
    }
    hidraw_fd_ = fd;
    active_target_ = path;
    desc_ = path;
    if (!SendInitSequence()) return false;
    hid_identity_ = identity.data();
    return true;
}

static bool IsClaimed(const std::string& target, const std::vector<std::string>& claimed) {
    for (const auto& other : claimed) {
        if (target == other) return true;
        if (target.starts_with('/') && other.starts_with('/')) {
            std::error_code ec;
            if (std::filesystem::equivalent(target, other, ec)) return true;
        } else {
            std::array<uint8_t, 6> a{}, b{};
            if (ParseBluetoothMac(target, a) && ParseBluetoothMac(other, b) && a == b) return true;
        }
    }
    return false;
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
        if (IsClaimed(dev_path, claimed_paths)) {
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
    return SendInitSequence();
}

bool WiimoteClient::Open(std::string_view spec, uint8_t player_slot,
                         const std::vector<std::string>& claimed_paths, WiimoteInput input) {
    Close();
    if (!ParseWiimoteSpec(spec, transport_, target_)) {
        return false;
    }
    if (transport_ != WiimoteTransport::AutoHidraw && IsClaimed(target_, claimed_paths)) {
        std::fprintf(stderr, "[wiimote] %s already belongs to another player\n", target_.c_str());
        return false;
    }
    hid_identity_.clear();
    player_slot_ = player_slot;
    input_ = input;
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

bool WiimoteClient::Reconnect(const std::vector<std::string>& claimed_paths) {
    if (IsConnected()) return true;
    const auto now = Clock::now();
    if (now - last_scan_ < std::chrono::seconds(1)) return false;
    last_scan_ = now;
    if (transport_ == WiimoteTransport::AutoHidraw || !hid_identity_.empty())
        return OpenAutoHidraw(claimed_paths);
    if (IsClaimed(target_, claimed_paths)) return false;
    if (transport_ == WiimoteTransport::HidrawPath) return OpenHidrawPath(target_);
    return OpenBluezL2cap(target_);
}

bool WiimoteClient::Poll(std::vector<WiimoteSample>& out,
                         const std::vector<std::string>& claimed_paths) {
    out.clear();
    if (!IsConnected()) {
        if (transport_ == WiimoteTransport::AutoHidraw && Reconnect(claimed_paths)) {
            std::fprintf(stderr, "[wiimote] connected slot %u via %s\n",
                         static_cast<unsigned>(player_slot_ + 1u), active_target_.c_str());
        }
        return false;
    }

    if (retry_rumble_at_ != Clock::time_point{} && Clock::now() >= retry_rumble_at_) {
        retry_rumble_at_ = {};
        EnableRumble();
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
        auto raw = std::span<const uint8_t>{buf.data(), static_cast<size_t>(n)};
        if (raw.front() == 0xA1) raw = raw.subspan(1);
        if (raw.size() < 3) continue;
        const auto id = raw.front();
        if (id != ReportMode(input_)) {
            // A status report resets the data reporting mode. Linux also
            // selects its own mode after a status change. Let it finish,
            // then reassert continuous reporting without stalling the game
            // or re-running the camera setup for every connected player.
            if ((id == 0x20 || (id >= 0x30 && id <= 0x3F)) && restore_mode_at_ == Clock::time_point{})
                restore_mode_at_ = Clock::now() + std::chrono::milliseconds{40};
            continue;
        }
        WiimoteSample sample;
        if (ParseWiimoteHidReport(raw, sample)) out.push_back(sample);
    }
    RestoreReportMode();
    return !out.empty();
}

} // namespace sportscompiled::probe
