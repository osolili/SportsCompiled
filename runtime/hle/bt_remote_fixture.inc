// Included by bt_hci_device.cpp. The fixture shares the OH1 transport queues.

namespace {

constexpr uint16_t kIrSensorWidth = 1024u;
constexpr uint16_t kIrSensorHeight = 768u;
constexpr uint16_t kIrHalfSpacing = 48u;
constexpr uint8_t kIrEnabled = 0x08u;
constexpr uint8_t kAccelReportMode = 0x31u;
constexpr uint8_t kIrReportMode = 0x33u;
constexpr bool HasIr(uint8_t mode) { return mode == kIrReportMode || mode == 0x37; }
constexpr bool HasExtension(uint8_t mode) { return mode == 0x32 || mode == 0x35 || mode == 0x37; }
constexpr std::array<uint8_t, 3> kNominalAccel{0x80u, 0x80u, 0x9Au};

} // namespace

std::array<uint8_t, 6> BtHciDevice::RemoteAddress(size_t slot) noexcept {
    auto addr = kRemoteAddress;
    addr[0] = static_cast<uint8_t>(addr[0] + slot);
    return addr;
}

BtHciDevice::RemoteState* BtHciDevice::FindRemoteByAddress(std::span<const uint8_t> address) noexcept {
    if (address.size() < 6u) {
        return nullptr;
    }
    for (size_t i = 0; i < remote_count_; ++i) {
        if (std::equal(remotes_[i].address.begin(), remotes_[i].address.end(), address.begin())) {
            return &remotes_[i];
        }
    }
    return nullptr;
}

BtHciDevice::RemoteState* BtHciDevice::FindRemoteByHandle(uint16_t handle) noexcept {
    for (size_t i = 0; i < remote_count_; ++i) {
        if (remotes_[i].connected && remotes_[i].handle == handle) {
            return &remotes_[i];
        }
    }
    return nullptr;
}

void BtHciDevice::EnableRemoteFixture(bool enabled, size_t remote_count) noexcept {
    const size_t clamped_count =
        enabled ? std::clamp<size_t>(remote_count, 1u, kMaxRemotes) : 0u;
    if (open_ || (remote_enabled_ == enabled && remote_count_ == (enabled ? clamped_count : 1u))) {
        return;
    }
    remote_enabled_ = enabled;
    remote_count_ = enabled ? clamped_count : 1u;
    pump_cursor_ = 0u;
    for (size_t i = 0; i < remotes_.size(); ++i) {
        remotes_[i] = {};
        remotes_[i].address = RemoteAddress(i);
        remotes_[i].handle = static_cast<uint16_t>(kRemoteHandle + i);
        if (enabled && i < remote_count_) {
            remotes_[i].key = kInitialKey;
            remotes_[i].has_key = true;
            // Two copies of a synthetic 10-byte accelerometer calibration.
            // Zero G = 0x80 on each axis, one G = 0x9A. Rev 1 checks the
            // sum of bytes 0 through 8 plus 0x55 against byte 9.
            constexpr std::array<uint8_t, 10> calibration{
                0x80, 0x80, 0x80, 0x00, 0x9A, 0x9A, 0x9A, 0x00, 0x00, 0xA3};
            for (const size_t slot : {0x16u, 0x20u}) {
                std::copy(calibration.begin(), calibration.end(), remotes_[i].eeprom.begin() + slot);
            }
        }
    }
}

std::array<uint8_t, 0x461> BtHciDevice::RemoteDeviceInfo(size_t remote_count) noexcept {
    std::array<uint8_t, 0x461> out{};
    const size_t count = std::clamp<size_t>(remote_count, 1u, kMaxRemotes);
    out[0] = static_cast<uint8_t>(count);
    for (size_t i = 0; i < count; ++i) {
        const auto addr = RemoteAddress(i);
        for (const size_t base : {0x001u, 0x2BDu}) {
            const size_t slot = base + i * 70u;
            std::reverse_copy(addr.begin(), addr.end(), out.begin() + slot);
            std::memcpy(out.data() + slot + addr.size(), kRemoteName, sizeof(kRemoteName));
        }
    }
    return out;
}

void BtHciDevice::EnableNunchuk(size_t slot) {
    if (remote_enabled_ && !open_ && slot < remote_count_) remotes_[slot].extension.attached = true;
}

void BtHciDevice::SetNunchukTables(size_t slot, const Nunchuk::Tables& tables) {
    if (remote_enabled_ && slot < remote_count_) remotes_[slot].extension.SetTables(tables);
}

void BtHciDevice::SetNunchukSample(size_t slot, const Nunchuk::Sample& input) {
    if (!remote_enabled_ || slot >= remote_count_) return;
    auto& remote = remotes_[slot];
    remote.extension.sample = input;
    if (HasExtension(remote.report_mode)) remote.report_requested = true;
}

void BtHciDevice::SetRemoteButtons(size_t slot, uint16_t buttons) {
    if (remote_enabled_ && slot < remote_count_) {
        remotes_[slot].buttons = buttons & kCoreButtons;
        remotes_[slot].report_requested = true;
    }
}

std::array<uint8_t, 12> BtHciDevice::EncodePointerIr(uint16_t center_x, uint16_t center_y, bool visible) {
    std::array<uint8_t, 12> dots;
    dots.fill(0xFFu);
    if (visible && center_x < kIrSensorWidth && center_y < kIrSensorHeight) {
        // WPAD rejects X=1023 and Y=0. Keep both dots inside its usable range.
        const auto x = std::clamp<uint16_t>(center_x, kIrHalfSpacing, kIrSensorWidth - 2u - kIrHalfSpacing);
        const auto y = std::max<uint16_t>(center_y, 1u);
        const auto write_dot = [&](size_t offset, uint16_t dot_x) {
            dots[offset] = static_cast<uint8_t>(dot_x);
            dots[offset + 1u] = static_cast<uint8_t>(y);
            dots[offset + 2u] = static_cast<uint8_t>(((y >> 2u) & 0xC0u) | ((dot_x >> 4u) & 0x30u) | 4u);
        };
        write_dot(0u, x - kIrHalfSpacing);
        write_dot(3u, x + kIrHalfSpacing);
    }
    return dots;
}

void BtHciDevice::SetRemotePointer(size_t slot, uint16_t center_x, uint16_t center_y, bool visible) {
    SetRemoteRawIr(slot, EncodePointerIr(center_x, center_y, visible));
}

void BtHciDevice::SetRemoteRawIr(size_t slot, std::span<const uint8_t> raw_ir12) {
    if (!remote_enabled_ || slot >= remote_count_ || raw_ir12.size() != 12u) {
        return;
    }
    auto& remote = remotes_[slot];
    std::copy_n(raw_ir12.data(), 12u, remote.raw_ir.begin());
    if (HasIr(remote.report_mode)) {
        remote.report_requested = true;
    }
}

void BtHciDevice::PushRemoteInputSample(size_t slot, uint16_t buttons, std::array<uint8_t, 3> accel,
                                        std::span<const uint8_t> raw_ir12) {
    if (!remote_enabled_ || slot >= remote_count_) {
        return;
    }
    auto& remote = remotes_[slot];
    RemoteInputSample sample;
    sample.buttons = buttons & kCoreButtons;
    sample.accel = accel;
    sample.extension = remote.extension.sample;
    if (raw_ir12.size() == 12u) {
        std::copy_n(raw_ir12.data(), 12u, sample.raw_ir.begin());
        sample.has_raw_ir = true;
        remote.raw_ir = sample.raw_ir;
    }
    remote.buttons = sample.buttons;
    remote.accel = sample.accel;
    if (remote.pending_samples.size() >= 8u) {
        remote.pending_samples.pop_front();
    }
    remote.pending_samples.push_back(sample);
}

void BtHciDevice::SetRemoteAccel(size_t slot, uint8_t x, uint8_t y, uint8_t z) {
    if (!remote_enabled_ || slot >= remote_count_) {
        return;
    }
    auto& remote = remotes_[slot];
    remote.accel = {x, y, z};
    if (remote.report_mode == kAccelReportMode || remote.report_mode == 0x35 || HasIr(remote.report_mode)) {
        remote.report_requested = true;
    }
}

void BtHciDevice::ResetRemoteLink(RemoteState& remote) {
    for (auto& channel : remote.channels) {
        channel = {channel.psm, channel.cid};
    }
    remote.l2cap_frame.clear();
    remote.pending_samples.clear();
    remote.extension.ResetLink();
    remote.read_extension = false;
    remote.read_address = 0u;
    remote.read_remaining = 0u;
    remote.buttons = 0u;
    remote.raw_ir.fill(0xFFu);
    remote.accel = kNominalAccel;
    remote.completed_packets = 0u;
    remote.next_signal = 0u;
    remote.report_mode = 0x30u;
    remote.status_flags = 0u;
    remote.role = 0u;
    remote.requested = false;
    remote.connected = false;
    remote.remote_initiated = false;
    remote.auth_pending = false;
    remote.pin_pending = false;
    remote.report_requested = false;
}

void BtHciDevice::QueueRemoteEvent(uint8_t code, std::span<const uint8_t> payload) {
    std::vector<uint8_t> event = {code, static_cast<uint8_t>(payload.size())};
    event.insert(event.end(), payload.begin(), payload.end());
    events_.push_back(std::move(event));
}

void BtHciDevice::QueueCommandStatus(uint16_t opcode, uint8_t status) {
    const std::array<uint8_t, 4> body{
        status, 1, static_cast<uint8_t>(opcode), static_cast<uint8_t>(opcode >> 8)};
    QueueRemoteEvent(0x0F, body);
}

void BtHciDevice::RemoteConnectionComplete(uint8_t status, uint16_t handle,
                                             std::span<const uint8_t> address) {
    std::vector<uint8_t> body = {status};
    PutLe16(body, status == kHciSuccess ? handle : 0u);
    body.insert(body.end(), address.begin(), address.end());
    body.insert(body.end(), {0x01, 0x00}); // ACL link, encryption disabled
    QueueRemoteEvent(0x03, body);
}

void BtHciDevice::RemoteDisconnect(RemoteState& remote, uint8_t reason) {
    // Drop stale ACL data and return any outstanding guest ACL credits before
    // the stack releases this connection handle.
    if (remote.completed_packets != 0u) {
        std::vector<uint8_t> credits = {1};
        PutLe16(credits, remote.handle);
        PutLe16(credits, remote.completed_packets);
        QueueRemoteEvent(0x13, credits);
    }
    std::vector<uint8_t> body = {kHciSuccess};
    PutLe16(body, remote.handle);
    body.push_back(reason);
    QueueRemoteEvent(0x05, body);
    const uint16_t handle = remote.handle;
    for (auto it = acl_in_.begin(); it != acl_in_.end();) {
        if (it->size() >= 2u && (ReadLe16(it->data()) & 0x0FFFu) == handle) {
            it = acl_in_.erase(it);
        } else {
            ++it;
        }
    }
    ResetRemoteLink(remote);
}

bool BtHciDevice::HandleRemoteHci(uint16_t opcode, std::span<const uint8_t> p) {
    constexpr uint8_t kUnknownConnection = 0x02;
    constexpr uint8_t kBadParameters = 0x12;
    constexpr uint8_t kPageTimeout = 0x04;
    constexpr uint8_t kAuthenticationFailure = 0x05;
    constexpr uint8_t kKeyMissing = 0x06;
    RemoteState* by_addr = p.size() >= 6 ? FindRemoteByAddress(p.first(6)) : nullptr;
    RemoteState* by_handle = p.size() >= 2 ? FindRemoteByHandle(ReadLe16(p.data())) : nullptr;
    const auto address_body = [](uint8_t status, std::span<const uint8_t> address) {
        std::vector<uint8_t> body = {status};
        body.insert(body.end(), address.begin(), address.end());
        return body;
    };
    const auto handle_body = [](uint8_t status, uint16_t handle) {
        std::vector<uint8_t> body = {status};
        PutLe16(body, handle);
        return body;
    };
    const auto async_cmd = [&](size_t len, bool connection_known = true) {
        const uint8_t status = p.size() != len ? kBadParameters :
                               connection_known ? kHciSuccess : kUnknownConnection;
        QueueCommandStatus(opcode, status);
        return status == kHciSuccess;
    };
    const auto handle_reply = [&](size_t len, std::initializer_list<uint8_t> extra) {
        const uint8_t status = p.size() != len ? kBadParameters :
                               by_handle != nullptr ? kHciSuccess : kUnknownConnection;
        auto body = handle_body(status, p.size() >= 2 ? ReadLe16(p.data()) : 0u);
        body.insert(body.end(), extra);
        QueueCommandComplete(opcode, body);
    };
    const auto finish_auth = [&](RemoteState* target, uint8_t status) {
        const uint16_t handle = target != nullptr ? target->handle : kRemoteHandle;
        if (target != nullptr) {
            target->auth_pending = false;
            target->pin_pending = false;
        }
        QueueRemoteEvent(0x06, handle_body(status, handle));
    };

    switch (opcode) {
    case 0x0C0D: { // Read Stored Link Key
        const bool valid = p.size() == 7u && p[6] <= 1u;
        uint16_t found = 0u;
        if (valid) {
            std::vector<uint8_t> keys = {0u};
            for (size_t i = 0; i < remote_count_; ++i) {
                auto& r = remotes_[i];
                if (r.has_key && (p[6] == 1u || &r == by_addr)) {
                    keys.insert(keys.end(), r.address.begin(), r.address.end());
                    keys.insert(keys.end(), r.key.begin(), r.key.end());
                    r.keys_read = true;
                    ++found;
                }
            }
            if (found != 0u) {
                keys[0] = static_cast<uint8_t>(found);
                QueueRemoteEvent(0x15, keys);
            }
        }
        std::vector<uint8_t> body = {valid ? kHciSuccess : kBadParameters};
        PutLe16(body, static_cast<uint16_t>(remote_enabled_ ? remote_count_ : 16u));
        PutLe16(body, found);
        QueueCommandComplete(opcode, body);
        return true;
    }
    case 0x0C11: { // Write Stored Link Key
        const bool valid = !p.empty() && p.size() == 1u + 22u * p[0];
        uint8_t written = 0u;
        if (valid) {
            for (size_t offset = 1u; offset < p.size(); offset += 22u) {
                if (auto* target = FindRemoteByAddress(p.subspan(offset, 6u))) {
                    std::copy_n(p.data() + offset + 6u, target->key.size(), target->key.begin());
                    target->has_key = true;
                    ++written;
                }
            }
        }
        QueueCommandComplete(opcode, {valid ? kHciSuccess : kBadParameters, written});
        return true;
    }
    case 0x0C12: { // Delete Stored Link Key
        const bool valid = p.size() == 7u && p[6] <= 1u;
        uint16_t removed = 0u;
        if (valid) {
            for (size_t i = 0; i < remote_count_; ++i) {
                auto& r = remotes_[i];
                if (r.has_key && (p[6] == 1u || &r == by_addr)) {
                    r.has_key = false;
                    r.keys_read = false;
                    ++removed;
                }
            }
        }
        std::vector<uint8_t> body = {valid ? kHciSuccess : kBadParameters};
        PutLe16(body, removed);
        QueueCommandComplete(opcode, body);
        return true;
    }
    case 0x0401: { // Inquiry; reports enabled fixtures that are not connected
        if (async_cmd(5)) {
            for (size_t i = 0; i < remote_count_; ++i) {
                const auto& r = remotes_[i];
                if (!r.connected) {
                    auto body = address_body(1u, r.address);
                    body.insert(body.end(), {0x01, 0x00});
                    if (inquiry_mode_ == 0u) {
                        body.push_back(0u);
                    }
                    body.insert(body.end(), kRemoteClass.begin(), kRemoteClass.end());
                    PutLe16(body, 0u);
                    if (inquiry_mode_ != 0u) {
                        body.push_back(0xD8u);
                    }
                    QueueRemoteEvent(inquiry_mode_ == 0u ? 0x02u : 0x22u, body);
                }
            }
            constexpr std::array<uint8_t, 1> done{kHciSuccess};
            QueueRemoteEvent(0x01, done);
        }
        return true;
    }
    case 0x0402: // Inquiry Cancel
        QueueCommandComplete(opcode, {p.empty() ? kHciSuccess : kBadParameters});
        return true;
    case 0x0405: // Create Connection (guest-initiated channel setup)
        if (async_cmd(13, by_addr == nullptr || (!by_addr->connected && !by_addr->requested))) {
            if (by_addr != nullptr) {
                RemoteConnectionComplete(kHciSuccess, by_addr->handle, p.first(6));
                by_addr->connected = true;
                by_addr->page_attempted = true;
            } else {
                RemoteConnectionComplete(kPageTimeout, 0u, p.first(6));
            }
        }
        return true;
    case 0x0409: // Accept Connection Request
    case 0x040A: // Reject Connection Request
        if (async_cmd(7, by_addr != nullptr && by_addr->requested)) {
            by_addr->requested = false;
            if (opcode == 0x0409u) {
                by_addr->role = p[6] == 0u ? 0u : 1u;
                if (by_addr->role == 0u) {
                    auto role = address_body(kHciSuccess, by_addr->address);
                    role.push_back(0u);
                    QueueRemoteEvent(0x12, role);
                }
                by_addr->connected = true;
                by_addr->remote_initiated = true;
            }
            RemoteConnectionComplete(opcode == 0x0409u ? kHciSuccess : p[6], by_addr->handle,
                                     by_addr->address);
        }
        return true;
    case 0x0406: // Disconnect
        if (async_cmd(3, by_handle != nullptr)) {
            RemoteDisconnect(*by_handle, 0x16); // connection terminated by the local host
        }
        return true;
    case 0x0411: // Authentication Requested, then key or legacy Bluetooth PIN
        if (async_cmd(2, by_handle != nullptr)) {
            by_handle->auth_pending = true;
            by_handle->pin_pending = false;
            QueueRemoteEvent(0x17, by_handle->address);
        }
        return true;
    case 0x040B: // Link Key Request Reply
    case 0x040C: // Link Key Request Negative Reply
    case 0x040D: // PIN Code Request Reply
    case 0x040E: { // PIN Code Request Negative Reply
        constexpr std::array<size_t, 4> lengths{22, 6, 23, 6};
        const bool valid = p.size() == lengths[opcode - 0x040Bu];
        const bool pin_reply = opcode >= 0x040Du;
        const bool expected = by_addr != nullptr && by_addr->auth_pending &&
                              by_addr->pin_pending == pin_reply;
        QueueCommandComplete(opcode, address_body(valid ? (expected ? kHciSuccess : kUnknownConnection)
                                                        : kBadParameters,
                                                 p.size() >= 6 ? p.first(6) :
                                                                 std::span<const uint8_t>{kRemoteAddress}));
        if (!valid || !expected) {
            return true;
        }
        if (opcode == 0x040Bu) {
            const bool match = by_addr->has_key && std::equal(by_addr->key.begin(), by_addr->key.end(),
                                                              p.begin() + 6);
            finish_auth(by_addr, match ? kHciSuccess : kAuthenticationFailure);
        } else if (opcode == 0x040Cu) {
            by_addr->pin_pending = true;
            QueueRemoteEvent(0x16, by_addr->address);
        } else if (opcode == 0x040Du) {
            const bool match = p[6] == 6u &&
                (std::equal(by_addr->address.begin(), by_addr->address.end(), p.begin() + 7) ||
                 std::equal(kLocalAddress.begin(), kLocalAddress.end(), p.begin() + 7));
            if (match) {
                by_addr->has_key = true;
                by_addr->key = kInitialKey;
                std::vector<uint8_t> key(by_addr->address.begin(), by_addr->address.end());
                key.insert(key.end(), by_addr->key.begin(), by_addr->key.end());
                key.push_back(0u); // combination key
                QueueRemoteEvent(0x18, key);
            }
            finish_auth(by_addr, match ? kHciSuccess : kAuthenticationFailure);
        } else {
            finish_auth(by_addr, kKeyMissing);
        }
        return true;
    }
    case 0x0419: // Remote Name Request
        if (async_cmd(10)) {
            auto body = address_body(by_addr != nullptr ? kHciSuccess : kPageTimeout, p.first(6));
            body.resize(7u + 248u, 0u);
            if (by_addr != nullptr) {
                std::memcpy(body.data() + 7u, kRemoteName, sizeof(kRemoteName));
            }
            QueueRemoteEvent(0x07, body);
        }
        return true;
    case 0x040F: // Change Connection Packet Type
    case 0x0413: // Set Connection Encryption
    case 0x041B: // Read Remote Supported Features
    case 0x041D: // Read Remote Version Information
    case 0x041F: { // Read Clock Offset
        if (!async_cmd(opcode == 0x040Fu ? 4u : opcode == 0x0413u ? 3u : 2u, by_handle != nullptr)) {
            return true;
        }
        auto body = handle_body(kHciSuccess, by_handle->handle);
        uint8_t event = 0u;
        switch (opcode) {
        case 0x040F: event = 0x1D; body.insert(body.end(), p.begin() + 2, p.end()); break;
        case 0x0413: event = 0x08; body.push_back(p[2]); break;
        case 0x041B:
            event = 0x0B;
            body.insert(body.end(), {0xBC, 0x02, 0x04, 0x38, 0x08, 0x00, 0x00, 0x00});
            break;
        case 0x041D: event = 0x0C; body.insert(body.end(), {3, 0x0F, 0, 0, 0}); break;
        case 0x041F: event = 0x1C; PutLe16(body, 0u); break;
        }
        QueueRemoteEvent(event, body);
        return true;
    }
    case 0x0803: // Sniff Mode
    case 0x0804: // Exit Sniff Mode
        if (async_cmd(opcode == 0x0803u ? 10u : 2u, by_handle != nullptr)) {
            auto body = handle_body(kHciSuccess, by_handle->handle);
            body.push_back(opcode == 0x0803u ? 2u : 0u);
            PutLe16(body, opcode == 0x0803u ? ReadLe16(p.data() + 2) : 0u);
            QueueRemoteEvent(0x14, body);
        }
        return true;
    case 0x0809:
        handle_reply(2, {by_handle != nullptr ? by_handle->role : uint8_t{0u}});
        return true; // Role Discovery
    case 0x080B: // Switch Role
        if (async_cmd(7, by_addr != nullptr && by_addr->connected)) {
            by_addr->role = p[6];
            auto role = address_body(kHciSuccess, by_addr->address);
            role.push_back(by_addr->role);
            QueueRemoteEvent(0x12, role);
        }
        return true;
    case 0x080C: handle_reply(2, {5, 0}); return true; // Read Link Policy
    case 0x080D: handle_reply(4, {}); return true; // Write Link Policy
    case 0x080E: QueueCommandComplete(opcode, {kHciSuccess, 5, 0}); return true;
    case 0x080F: QueueCommandComplete(opcode, {p.size() == 2 ? kHciSuccess : kBadParameters}); return true;
    case 0x1403: handle_reply(2, {0xFF}); return true; // Read Link Quality
    case 0x1405: handle_reply(2, {0xD8}); return true; // Read RSSI
    default:
        return false;
    }
}

uint8_t BtHciDevice::NextRemoteSignal(RemoteState& remote) noexcept {
    if (++remote.next_signal == 0u) {
        ++remote.next_signal;
    }
    return remote.next_signal;
}

bool BtHciDevice::SendRemoteData(const RemoteState& remote, uint16_t cid,
                                 std::span<const uint8_t> payload) {
    if (payload.size() > kAclBufferSize - 4u) {
        return false;
    }
    std::vector<uint8_t> packet;
    packet.reserve(8u + payload.size());
    PutLe16(packet, remote.handle | 0x2000u); // beginning of an L2CAP PDU
    PutLe16(packet, static_cast<uint16_t>(payload.size() + 4u));
    PutLe16(packet, static_cast<uint16_t>(payload.size()));
    PutLe16(packet, cid);
    packet.insert(packet.end(), payload.begin(), payload.end());
    return QueueAclIn(packet);
}

bool BtHciDevice::SendRemoteSignal(const RemoteState& remote, uint8_t code, uint8_t id,
                                   std::span<const uint8_t> payload) {
    std::vector<uint8_t> cmd = {code, id};
    PutLe16(cmd, static_cast<uint16_t>(payload.size()));
    cmd.insert(cmd.end(), payload.begin(), payload.end());
    return SendRemoteData(remote, kSignalCid, cmd);
}

bool BtHciDevice::SendRemoteReport(const RemoteState& remote, uint8_t id,
                                   std::span<const uint8_t> payload) {
    const auto& channel = remote.channels[1];
    if (!channel.Ready()) {
        return false;
    }
    std::vector<uint8_t> body = {0xA1, id};
    PutLe16(body, remote.buttons);
    body.insert(body.end(), payload.begin(), payload.end());
    return SendRemoteData(remote, channel.guest_cid, body);
}

bool BtHciDevice::SendInputReport(RemoteState& remote, const RemoteInputSample& sample) {
    std::array<uint8_t, 19> data;
    data.fill(0xFF);
    auto out = std::span{data};
    const auto mode = remote.report_mode;
    if (mode != 0x30 && mode != 0x32) std::copy(sample.accel.begin(), sample.accel.end(), out.begin());
    if (HasIr(mode) && (remote.status_flags & kIrEnabled) && sample.has_raw_ir) {
        if (mode == 0x37) {
            const auto packed = PackBasicIr(sample.raw_ir);
            std::copy(packed.begin(), packed.end(), out.begin() + 3);
        } else {
            std::copy(sample.raw_ir.begin(), sample.raw_ir.end(), out.begin() + 3);
        }
    }
    size_t length = 0;
    switch (mode) {
    case 0x30: break;
    case 0x31: length = 3; break;
    case 0x33: length = 15; break;
    case 0x32: length = 8; remote.extension.Read(0, out.first(8), sample.extension); break;
    case 0x35: length = 19; remote.extension.Read(0, out.subspan(3), sample.extension); break;
    case 0x37: length = 19; remote.extension.Read(0, out.subspan(13), sample.extension); break;
    default: return false;
    }
    const auto saved = remote.buttons;
    remote.buttons = sample.buttons;
    const bool sent = SendRemoteReport(remote, mode, out.first(length));
    remote.buttons = saved;
    return sent;
}

void BtHciDevice::PumpRemoteReports(RemoteState& remote) {
    if (!remote.connected) {
        return;
    }
    if (remote.completed_packets != 0u && events_.size() < kMaxQueuedExternalEvents) {
        std::vector<uint8_t> credits = {1};
        PutLe16(credits, remote.handle);
        PutLe16(credits, remote.completed_packets);
        QueueRemoteEvent(0x13, credits);
        remote.completed_packets = 0u;
    }

    // The pre-registered remote opens HID Control first, followed by Interrupt
    // once Control is configured in both directions.
    for (auto& channel : remote.channels) {
        if (acl_in_.size() >= kAclBufferCount) {
            break;
        }
        std::vector<uint8_t> args;
        if (channel.guest_cid != 0u && channel.config_id == 0u && !channel.configured_here) {
            PutLe16(args, channel.guest_cid);
            PutLe16(args, 0u); // flags
            args.insert(args.end(), {0x01, 0x02, 0xB9, 0x00}); // MTU 185
            const uint8_t id = NextRemoteSignal(remote);
            if (SendRemoteSignal(remote, 0x04, id, args)) {
                channel.config_id = id;
            }
        } else if (remote.remote_initiated && channel.guest_cid == 0u &&
                   channel.connect_id == 0u &&
                   (channel.psm == 0x11u || remote.channels[0].Ready())) {
            PutLe16(args, channel.psm);
            PutLe16(args, channel.cid);
            const uint8_t id = NextRemoteSignal(remote);
            if (SendRemoteSignal(remote, 0x02, id, args)) {
                channel.connect_id = id;
            }
        }
    }

    while (remote.read_remaining != 0u && acl_in_.size() < kAclBufferCount) {
        const uint16_t chunk = std::min<uint16_t>(remote.read_remaining, 16u);
        const uint16_t address = remote.read_address;
        std::array<uint8_t, 19> data{static_cast<uint8_t>((chunk - 1u) << 4),
                                     static_cast<uint8_t>(address >> 8), static_cast<uint8_t>(address)};
        if (remote.read_extension) {
            remote.extension.Read(address, std::span{data}.subspan(3, chunk), remote.extension.sample);
        } else {
            std::copy_n(remote.eeprom.data() + address, chunk, data.data() + 3);
        }
        if (!SendRemoteReport(remote, 0x21, data)) {
            break;
        }
        remote.read_address += chunk;
        remote.read_remaining -= chunk;
    }
    while (!remote.pending_samples.empty() && acl_in_.size() < kAclBufferCount) {
        if (!SendInputReport(remote, remote.pending_samples.front())) break;
        remote.pending_samples.pop_front();
        remote.report_requested = false;
    }
    if (remote.report_requested && acl_in_.size() < kAclBufferCount) {
        const RemoteInputSample latest{remote.buttons, remote.accel, remote.raw_ir, remote.extension.sample, true};
        if (SendInputReport(remote, latest)) remote.report_requested = false;
    }
}

void BtHciDevice::PumpRemote() {
    for (size_t step = 0; step < remote_count_; ++step) {
        const size_t idx = (pump_cursor_ + step) % remote_count_;
        PumpRemoteReports(remotes_[idx]);
    }
    pump_cursor_ = (pump_cursor_ + 1u) % remote_count_;

    bool handshaking = false;
    for (size_t i = 0; i < remote_count_; ++i) {
        const auto& r = remotes_[i];
        if (r.requested || r.auth_pending || r.read_remaining != 0u ||
            r.completed_packets != 0u ||
            (r.connected && (!r.channels[0].Ready() || !r.channels[1].Ready()))) {
            handshaking = true;
            break;
        }
    }
    if (!handshaking && (scan_enable_ & 2u) != 0u && events_.empty() && acl_in_.empty()) {
        for (size_t i = 0; i < remote_count_; ++i) {
            auto& r = remotes_[i];
            if (!r.page_attempted && r.keys_read && r.has_key && !r.connected) {
                std::vector<uint8_t> request(r.address.begin(), r.address.end());
                request.insert(request.end(), kRemoteClass.begin(), kRemoteClass.end());
                request.push_back(1u); // ACL link
                QueueRemoteEvent(0x04, request);
                r.requested = true;
                r.page_attempted = true;
                break;
            }
        }
    }
}

void BtHciDevice::ReceiveRemoteAcl(std::span<const uint8_t> packet) {
    const uint16_t flags = ReadLe16(packet.data());
    RemoteState* remote = FindRemoteByHandle(flags & 0x0FFFu);
    if (remote == nullptr) {
        return;
    }
    // Acknowledge even rejected L2CAP frames: they still used an ACL credit.
    if (remote->completed_packets != std::numeric_limits<uint16_t>::max()) {
        ++remote->completed_packets;
    }
    if ((flags & 0xC000u) != 0u) {
        return; // no broadcast traffic
    }
    auto& frame = remote->l2cap_frame;
    if ((flags & 0x3000u) != 0x1000u) {
        frame.clear();
    } else if (frame.empty()) {
        return;
    }
    const auto payload = packet.subspan(4u);
    if (frame.size() + payload.size() > kMaxRemoteL2capSize) {
        frame.clear();
        return;
    }
    frame.insert(frame.end(), payload.begin(), payload.end());
    if (frame.size() < 4u) {
        return;
    }
    const size_t expected = 4u + ReadLe16(frame.data());
    if (expected > kMaxRemoteL2capSize || frame.size() > expected) {
        frame.clear();
        return;
    }
    if (frame.size() != expected) {
        return;
    }
    // Detach the assembled frame: a HID virtual-cable unplug can reset state
    // during dispatch.
    const auto complete = std::move(frame);
    frame.clear();
    const uint16_t cid = ReadLe16(complete.data() + 2u);
    const auto body = std::span{complete}.subspan(4u);
    if (cid == kSignalCid) {
        ReceiveRemoteSignal(*remote, body);
    } else {
        for (auto& channel : remote->channels) {
            if (channel.cid == cid && channel.Ready()) {
                ReceiveRemoteReport(*remote, channel, body);
                break;
            }
        }
    }
}

void BtHciDevice::ReceiveRemoteSignal(RemoteState& remote, std::span<const uint8_t> frame) {
    const auto by_cid = [&](uint16_t cid) -> RemoteChannel* {
        for (auto& channel : remote.channels) {
            if (channel.cid == cid) {
                return &channel;
            }
        }
        return nullptr;
    };
    while (frame.size() >= 4u) {
        const uint8_t code = frame[0];
        const uint8_t id = frame[1];
        const uint16_t size = ReadLe16(frame.data() + 2);
        if (size > frame.size() - 4u) {
            return;
        }
        const auto args = frame.subspan(4u, size);
        frame = frame.subspan(4u + size);
        if (id == 0u) {
            continue;
        }
        std::vector<uint8_t> reply;
        switch (code) {
        case 0x02: { // Connection Request
            if (size != 4u) {
                break;
            }
            const uint16_t psm = ReadLe16(args.data());
            const uint16_t guest_cid = ReadLe16(args.data() + 2u);
            auto channel = std::find_if(remote.channels.begin(), remote.channels.end(),
                                        [&](const RemoteChannel& c) { return c.psm == psm; });
            const bool available = channel != remote.channels.end() && channel->guest_cid == 0u &&
                                   channel->connect_id == 0u && guest_cid >= 0x40u &&
                                   std::none_of(remote.channels.begin(), remote.channels.end(),
                                                [&](const auto& c) { return c.guest_cid == guest_cid; });
            PutLe16(reply, available ? channel->cid : 0u);
            PutLe16(reply, guest_cid);
            PutLe16(reply, available ? 0u : channel == remote.channels.end() ? 2u : 4u);
            PutLe16(reply, 0u);
            if (SendRemoteSignal(remote, 0x03, id, reply) && available) {
                channel->guest_cid = guest_cid;
            }
            break;
        }
        case 0x03: { // Connection Response
            if (size != 8u) {
                break;
            }
            auto* channel = by_cid(ReadLe16(args.data() + 2u));
            const uint16_t result = ReadLe16(args.data() + 4u);
            if (channel == nullptr || channel->connect_id != id || result == 1u) {
                break; // pending is followed by a response with the same ID
            }
            const uint16_t guest_cid = ReadLe16(args.data());
            if (result != 0u || guest_cid < 0x40u) {
                RemoteDisconnect(remote, 0x13);
                return;
            }
            channel->connect_id = 0u;
            channel->guest_cid = guest_cid;
            break;
        }
        case 0x04: { // Configuration Request; basic mode, MTU and flush options
            if (size < 4u) {
                break;
            }
            auto* channel = by_cid(ReadLe16(args.data()));
            if (channel == nullptr || channel->guest_cid == 0u) {
                PutLe16(reply, 2u); // Command Reject: invalid CID
                PutLe16(reply, ReadLe16(args.data()));
                PutLe16(reply, 0u);
                SendRemoteSignal(remote, 0x01, id, reply);
                break;
            }
            const uint16_t flags = ReadLe16(args.data() + 2u);
            std::vector<uint8_t> unknown;
            auto options = args.subspan(4u);
            bool valid = true;
            while (!options.empty()) {
                if (options.size() < 2u || options[1] > options.size() - 2u) {
                    valid = false;
                    break;
                }
                const auto option = options.first(2u + options[1]);
                const uint8_t type = option[0] & 0x7Fu;
                if ((type != 1u && type != 2u) || option[1] != 2u) {
                    if ((option[0] & 0x80u) == 0u) {
                        unknown.insert(unknown.end(), option.begin(), option.end());
                    }
                }
                options = options.subspan(option.size());
            }
            const uint16_t result = !valid || flags != 0u ? 2u : unknown.empty() ? 0u : 3u;
            PutLe16(reply, channel->guest_cid);
            PutLe16(reply, 0u);
            PutLe16(reply, result);
            if (result == 3u) {
                reply.insert(reply.end(), unknown.begin(), unknown.end());
            }
            if (SendRemoteSignal(remote, 0x05, id, reply) && result == 0u) {
                channel->configured_by_guest = true;
            }
            break;
        }
        case 0x05: { // Configuration Response
            if (size < 6u) {
                break;
            }
            auto* channel = by_cid(ReadLe16(args.data()));
            if (channel != nullptr && channel->config_id == id &&
                ReadLe16(args.data() + 2u) == 0u) {
                if (ReadLe16(args.data() + 4u) != 0u) {
                    RemoteDisconnect(remote, 0x13);
                    return;
                }
                channel->config_id = 0u;
                channel->configured_here = true;
                if (channel->psm == 0x13u) {
                    remote.report_requested = true;
                }
            }
            break;
        }
        case 0x06: { // Disconnection Request
            auto* channel = size == 4u ? by_cid(ReadLe16(args.data())) : nullptr;
            if (channel != nullptr && channel->guest_cid == ReadLe16(args.data() + 2u) &&
                channel->guest_cid != 0u && SendRemoteSignal(remote, 0x07, id, args)) {
                *channel = {channel->psm, channel->cid};
                remote.remote_initiated = false; // no immediate link/channel retry
                remote.read_remaining = 0u;
                remote.report_requested = false;
            }
            break;
        }
        case 0x08: // Echo Request
            SendRemoteSignal(remote, 0x09, id, args);
            break;
        case 0x0A: // Information Request
            if (size == 2u) {
                reply.assign(args.begin(), args.end());
                if (ReadLe16(args.data()) == 2u) { // extended features: basic only
                    reply.insert(reply.end(), {0, 0, 0, 0, 0, 0});
                } else {
                    PutLe16(reply, 1u); // not supported
                }
                SendRemoteSignal(remote, 0x0B, id, reply);
            }
            break;
        case 0x01: case 0x07: case 0x09: case 0x0B:
            break;
        default:
            PutLe16(reply, 0u); // command not understood
            SendRemoteSignal(remote, 0x01, id, reply);
            break;
        }
    }
}

void BtHciDevice::ReceiveRemoteReport(RemoteState& remote, RemoteChannel& channel,
                                      std::span<const uint8_t> payload) {
    if (payload.empty()) {
        return;
    }
    const bool control = channel.psm == 0x11u;
    if (control && payload[0] == 0x15u) { // virtual-cable unplug
        RemoteDisconnect(remote, 0x13);
        return;
    }
    if (control && payload[0] == 0x52u) { // HID SET_REPORT (output)
        constexpr std::array<uint8_t, 1> success{0x00};
        SendRemoteData(remote, channel.guest_cid, success);
    } else if (payload[0] != 0xA2u) {
        return;
    }
    if (payload.size() < 3u || !remote.channels[1].Ready()) {
        return;
    }
    const uint8_t report = payload[1];
    const uint8_t flags = payload[2];
    uint8_t error = 0u;
    switch (report) {
    case 0x10: // rumble only
    case 0x18: // speaker stream (no speaker sink)
        return;
    case 0x11: // LEDs
        remote.status_flags = (remote.status_flags & 0x0Fu) | (flags & 0xF0u);
        break;
    case 0x12: // data report mode
        if (payload.size() != 4u ||
            (payload[3] != 0x30u && payload[3] != 0x31u && payload[3] != kIrReportMode &&
             !(remote.extension.attached && HasExtension(payload[3])))) {
            error = 0x07u;
        } else {
            remote.report_mode = payload[3];
            remote.report_requested = true;
        }
        break;
    case 0x13: { // IR enable
        const bool enabled = (flags & 4u) != 0u;
        const bool was_enabled = (remote.status_flags & kIrEnabled) != 0u;
        remote.status_flags = (remote.status_flags & ~kIrEnabled) | (enabled ? kIrEnabled : 0u);
        if (enabled != was_enabled && HasIr(remote.report_mode) &&
            std::any_of(remote.raw_ir.begin(), remote.raw_ir.end(), [](uint8_t byte) { return byte != 0xFFu; })) {
            remote.report_requested = true;
        }
        break;
    }
    case 0x14: // speaker enable
        remote.status_flags = (remote.status_flags & ~0x04u) | (flags & 4u);
        break;
    case 0x15: { // status: LEDs/IR/speaker flags, reserved, protocol, battery
        const uint8_t status_bits = remote.status_flags | (remote.extension.attached ? 2u : 0u);
        const std::array<uint8_t, 4> status{status_bits, 0u, 0u, 0xC0u};
        if (SendRemoteReport(remote, 0x20, status)) {
            // WPAD requests status again after its EEPROM handshake. Provide
            // a fresh data sample once that handshake has finished.
            remote.report_requested = true;
        }
        return;
    }
    case 0x16: { // EEPROM / register write
        if (payload.size() < 7u || payload[6] == 0u || payload[6] > 16u ||
            payload[6] > payload.size() - 7u) {
            error = 0x07u;
            break;
        }
        const uint16_t address = ReadBe16(payload.data() + 4u);
        const uint8_t length = payload[6];
        if ((flags & 0x0Eu) == 0u && payload[3] == 0u &&
            static_cast<size_t>(address) + length <= remote.eeprom.size()) {
            std::copy_n(payload.data() + 7u, length, remote.eeprom.data() + address);
        } else if ((flags & 0x04u) && payload[3] == 0xA4u) {
            if (!remote.extension.Write(address, payload.subspan(7, length))) error = 0x08u;
        } else if ((flags & 0x04u) == 0u || (payload[3] != 0xA2u && payload[3] != 0xB0u)) {
            error = 0x08u;
        }
        break;
    }
    case 0x17: { // EEPROM read; report 0x21 (not ACK 0x22)
        if (payload.size() != 8u) {
            return;
        }
        const uint16_t address = ReadBe16(payload.data() + 4u);
        const uint16_t length = ReadBe16(payload.data() + 6u);
        // Rev 1 probes EEPROM 0x1770 to distinguish development hardware.
        // This is a retail fixture, so reject it and serve calibration at 0.
        const bool extension = remote.extension.attached && (flags & 4) && payload[3] == 0xA4 &&
                               address + length <= 256;
        if (length != 0 && (extension || ((flags & 0x0Eu) == 0u && payload[3] == 0u &&
            static_cast<size_t>(address) + length <= remote.eeprom.size()))) {
            remote.read_extension = extension;
            remote.read_address = address;
            remote.read_remaining = length;
        } else {
            // Wii Remote sends a fixed-size read result; the low nibble is
            // the error and the unused high nibble is 0xF.
            const std::array<uint8_t, 19> failed{
                0xF8, static_cast<uint8_t>(address >> 8), static_cast<uint8_t>(address)};
            SendRemoteReport(remote, 0x21, failed);
        }
        return;
    }
    case 0x19: // speaker mute
    case 0x1A: // IR logic enable
        break;
    default:
        return;
    }
    if ((flags & 0x02u) != 0u || report == 0x16u) {
        const std::array<uint8_t, 2> ack{report, error};
        SendRemoteReport(remote, 0x22, ack);
    }
}
