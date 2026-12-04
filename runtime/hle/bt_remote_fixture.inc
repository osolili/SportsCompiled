// Included by bt_hci_device.cpp. The fixture shares the OH1 transport queues.

namespace {

constexpr uint16_t kIrSensorWidth = 1024u;
constexpr uint16_t kIrSensorHeight = 768u;
constexpr uint16_t kIrHalfSpacing = 48u;
constexpr uint8_t kIrEnabled = 0x08u;
constexpr uint8_t kAccelReportMode = 0x31u;
constexpr uint8_t kIrReportMode = 0x33u;
constexpr std::array<uint8_t, 3> kNominalAccel{0x80u, 0x80u, 0x9Au};

} // namespace

void BtHciDevice::EnableRemoteFixture(bool enabled) noexcept {
    if (open_ || remote_enabled_ == enabled) {
        return;
    }
    remote_enabled_ = enabled;
    remote_ = {};
    if (enabled) {
        remote_.key = kInitialKey;
        remote_.has_key = true;
        // Two copies of a synthetic 10-byte accelerometer calibration.
        // Zero G = 0x80 on each axis, one G = 0x9A. Rev 1 checks the
        // sum of bytes 0 through 8 plus 0x55 against byte 9.
        constexpr std::array<uint8_t, 10> calibration{
            0x80, 0x80, 0x80, 0x00, 0x9A, 0x9A, 0x9A, 0x00, 0x00, 0xA3};
        for (const size_t slot : {0x16u, 0x20u}) {
            std::copy(calibration.begin(), calibration.end(), remote_.eeprom.begin() + slot);
        }
    }
}

std::array<uint8_t, 0x461> BtHciDevice::RemoteDeviceInfo() noexcept {
    std::array<uint8_t, 0x461> out{};
    out[0] = 1u;
    for (const size_t slot : {0x001u, 0x2BDu}) {
        std::reverse_copy(kRemoteAddress.begin(), kRemoteAddress.end(), out.begin() + slot);
        std::memcpy(out.data() + slot + kRemoteAddress.size(), kRemoteName, sizeof(kRemoteName));
    }
    return out;
}

void BtHciDevice::SetRemoteButtons(uint16_t buttons) {
    if (remote_enabled_) {
        remote_.buttons = buttons & kCoreButtons;
        remote_.report_requested = true;
    }
}

void BtHciDevice::SetRemotePointer(uint16_t center_x, uint16_t center_y, bool visible) {
    if (!remote_enabled_) {
        return;
    }
    remote_.pointer = {};
    if (visible && center_x < kIrSensorWidth && center_y < kIrSensorHeight) {
        // WPAD rejects raw X=1023 or Y=0, even when the dot has a valid size.
        remote_.pointer = {
            std::clamp<uint16_t>(center_x, kIrHalfSpacing, kIrSensorWidth - 2u - kIrHalfSpacing),
            std::max<uint16_t>(center_y, 1u), true};
    }
    if (remote_.report_mode == kIrReportMode) {
        remote_.report_requested = true;
    }
}

void BtHciDevice::SetRemoteAccel(uint8_t x, uint8_t y, uint8_t z) {
    if (!remote_enabled_) {
        return;
    }
    remote_.accel = {x, y, z};
    if (remote_.report_mode == kAccelReportMode || remote_.report_mode == kIrReportMode) {
        remote_.report_requested = true;
    }
}

void BtHciDevice::ResetRemoteLink() {
    for (auto& channel : remote_.channels) {
        channel = {channel.psm, channel.cid};
    }
    remote_.l2cap_frame.clear();
    remote_.read_address = 0u;
    remote_.read_remaining = 0u;
    remote_.buttons = 0u;
    remote_.pointer = {};
    remote_.accel = kNominalAccel;
    remote_.completed_packets = 0u;
    remote_.next_signal = 0u;
    remote_.report_mode = 0x30u;
    remote_.status_flags = 0u;
    remote_.role = 0u;
    remote_.requested = false;
    remote_.connected = false;
    remote_.remote_initiated = false;
    remote_.auth_pending = false;
    remote_.pin_pending = false;
    remote_.report_requested = false;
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

void BtHciDevice::RemoteConnectionComplete(uint8_t status, std::span<const uint8_t> address) {
    std::vector<uint8_t> body = {status};
    PutLe16(body, status == kHciSuccess ? kRemoteHandle : 0u);
    body.insert(body.end(), address.begin(), address.end());
    body.insert(body.end(), {0x01, 0x00}); // ACL link, encryption disabled
    QueueRemoteEvent(0x03, body);
}

void BtHciDevice::RemoteDisconnect(uint8_t reason) {
    // Drop stale ACL data and return any outstanding guest ACL credits before
    // the stack releases this connection handle.
    if (remote_.completed_packets != 0u) {
        std::vector<uint8_t> credits = {1};
        PutLe16(credits, kRemoteHandle);
        PutLe16(credits, remote_.completed_packets);
        QueueRemoteEvent(0x13, credits);
    }
    std::vector<uint8_t> body = {kHciSuccess};
    PutLe16(body, kRemoteHandle);
    body.push_back(reason);
    QueueRemoteEvent(0x05, body);
    acl_in_.clear();
    ResetRemoteLink();
}

bool BtHciDevice::HandleRemoteHci(uint16_t opcode, std::span<const uint8_t> p) {
    constexpr uint8_t kUnknownConnection = 0x02;
    constexpr uint8_t kBadParameters = 0x12;
    constexpr uint8_t kPageTimeout = 0x04;
    constexpr uint8_t kAuthenticationFailure = 0x05;
    constexpr uint8_t kKeyMissing = 0x06;
    const bool remote_addr = p.size() >= 6 &&
                             std::equal(kRemoteAddress.begin(), kRemoteAddress.end(), p.begin());
    const bool remote_handle = p.size() >= 2 && remote_.connected &&
                               ReadLe16(p.data()) == kRemoteHandle;
    const auto address_body = [](uint8_t status, std::span<const uint8_t> address) {
        std::vector<uint8_t> body = {status};
        body.insert(body.end(), address.begin(), address.end());
        return body;
    };
    const auto handle_body = [](uint8_t status, uint16_t handle = kRemoteHandle) {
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
                               remote_handle ? kHciSuccess : kUnknownConnection;
        auto body = handle_body(status, p.size() >= 2 ? ReadLe16(p.data()) : 0u);
        body.insert(body.end(), extra);
        QueueCommandComplete(opcode, body);
    };
    const auto finish_auth = [&](uint8_t status) {
        remote_.auth_pending = false;
        remote_.pin_pending = false;
        QueueRemoteEvent(0x06, handle_body(status));
    };

    switch (opcode) {
    case 0x0C0D: { // Read Stored Link Key
        const bool valid = p.size() == 7u && p[6] <= 1u;
        const bool found = valid && remote_.has_key && (remote_addr || p[6] == 1u);
        if (found) {
            auto keys = address_body(1u, kRemoteAddress); // number of keys, then record
            keys.insert(keys.end(), remote_.key.begin(), remote_.key.end());
            QueueRemoteEvent(0x15, keys);
            remote_.keys_read = true;
        }
        std::vector<uint8_t> body = {valid ? kHciSuccess : kBadParameters};
        PutLe16(body, 1u);
        PutLe16(body, found ? 1u : 0u);
        QueueCommandComplete(opcode, body);
        return true;
    }
    case 0x0C11: { // Write Stored Link Key
        const bool valid = !p.empty() && p.size() == 1u + 22u * p[0];
        uint8_t written = 0u;
        if (valid) {
            for (size_t offset = 1u; offset < p.size(); offset += 22u) {
                if (std::equal(kRemoteAddress.begin(), kRemoteAddress.end(), p.data() + offset)) {
                    std::copy_n(p.data() + offset + 6u, remote_.key.size(), remote_.key.begin());
                    remote_.has_key = true;
                    written = 1u;
                }
            }
        }
        QueueCommandComplete(opcode, {valid ? kHciSuccess : kBadParameters, written});
        return true;
    }
    case 0x0C12: { // Delete Stored Link Key
        const bool valid = p.size() == 7u && p[6] <= 1u;
        const bool removed = valid && remote_.has_key && (remote_addr || p[6] == 1u);
        if (removed) {
            remote_.has_key = false;
            remote_.keys_read = false;
        }
        QueueCommandComplete(opcode, {valid ? kHciSuccess : kBadParameters,
                                      static_cast<uint8_t>(removed), 0u});
        return true;
    }
    case 0x0401: { // Inquiry; at most one fixture result, with no wall-clock timer
        if (async_cmd(5)) {
            if (!remote_.connected) {
                auto body = address_body(1u, kRemoteAddress);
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
            constexpr std::array<uint8_t, 1> done{kHciSuccess};
            QueueRemoteEvent(0x01, done);
        }
        return true;
    }
    case 0x0402: // Inquiry Cancel
        QueueCommandComplete(opcode, {p.empty() ? kHciSuccess : kBadParameters});
        return true;
    case 0x0405: // Create Connection (guest-initiated channel setup)
        if (async_cmd(13, !remote_addr || (!remote_.connected && !remote_.requested))) {
            RemoteConnectionComplete(remote_addr ? kHciSuccess : kPageTimeout, p.first(6));
            if (remote_addr) {
                remote_.connected = true;
                remote_.page_attempted = true;
            }
        }
        return true;
    case 0x0409: // Accept Connection Request
    case 0x040A: // Reject Connection Request
        if (async_cmd(7, remote_.requested && remote_addr)) {
            remote_.requested = false;
            if (opcode == 0x0409u) {
                remote_.role = p[6] == 0u ? 0u : 1u;
                if (remote_.role == 0u) {
                    auto role = address_body(kHciSuccess, kRemoteAddress);
                    role.push_back(0u);
                    QueueRemoteEvent(0x12, role);
                }
                remote_.connected = true;
                remote_.remote_initiated = true;
            }
            RemoteConnectionComplete(opcode == 0x0409u ? kHciSuccess : p[6], kRemoteAddress);
        }
        return true;
    case 0x0406: // Disconnect
        if (async_cmd(3, remote_handle)) {
            RemoteDisconnect(0x16); // connection terminated by the local host
        }
        return true;
    case 0x0411: // Authentication Requested, then key or legacy Bluetooth PIN
        if (async_cmd(2, remote_handle)) {
            remote_.auth_pending = true;
            remote_.pin_pending = false;
            QueueRemoteEvent(0x17, kRemoteAddress);
        }
        return true;
    case 0x040B: // Link Key Request Reply
    case 0x040C: // Link Key Request Negative Reply
    case 0x040D: // PIN Code Request Reply
    case 0x040E: { // PIN Code Request Negative Reply
        constexpr std::array<size_t, 4> lengths{22, 6, 23, 6};
        const bool valid = p.size() == lengths[opcode - 0x040Bu];
        const bool pin_reply = opcode >= 0x040Du;
        const bool expected = remote_addr && remote_.auth_pending && remote_.pin_pending == pin_reply;
        QueueCommandComplete(opcode, address_body(valid ? (expected ? kHciSuccess : kUnknownConnection)
                                                        : kBadParameters,
                                                 p.size() >= 6 ? p.first(6) :
                                                                 std::span<const uint8_t>{kRemoteAddress}));
        if (!valid || !expected) {
            return true;
        }
        if (opcode == 0x040Bu) {
            const bool match = remote_.has_key && std::equal(remote_.key.begin(), remote_.key.end(),
                                                            p.begin() + 6);
            finish_auth(match ? kHciSuccess : kAuthenticationFailure);
        } else if (opcode == 0x040Cu) {
            remote_.pin_pending = true;
            QueueRemoteEvent(0x16, kRemoteAddress);
        } else if (opcode == 0x040Du) {
            const bool match = p[6] == 6u &&
                (std::equal(kRemoteAddress.begin(), kRemoteAddress.end(), p.begin() + 7) ||
                 std::equal(kLocalAddress.begin(), kLocalAddress.end(), p.begin() + 7));
            if (match) {
                remote_.has_key = true;
                remote_.key = kInitialKey;
                std::vector<uint8_t> key(kRemoteAddress.begin(), kRemoteAddress.end());
                key.insert(key.end(), remote_.key.begin(), remote_.key.end());
                key.push_back(0u); // combination key
                QueueRemoteEvent(0x18, key);
            }
            finish_auth(match ? kHciSuccess : kAuthenticationFailure);
        } else {
            finish_auth(kKeyMissing);
        }
        return true;
    }
    case 0x0419: // Remote Name Request
        if (async_cmd(10)) {
            auto body = address_body(remote_addr ? kHciSuccess : kPageTimeout, p.first(6));
            body.resize(7u + 248u, 0u);
            if (remote_addr) {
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
        if (!async_cmd(opcode == 0x040Fu ? 4u : opcode == 0x0413u ? 3u : 2u, remote_handle)) {
            return true;
        }
        auto body = handle_body(kHciSuccess);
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
        if (async_cmd(opcode == 0x0803u ? 10u : 2u, remote_handle)) {
            auto body = handle_body(kHciSuccess);
            body.push_back(opcode == 0x0803u ? 2u : 0u);
            PutLe16(body, opcode == 0x0803u ? ReadLe16(p.data() + 2) : 0u);
            QueueRemoteEvent(0x14, body);
        }
        return true;
    case 0x0809: handle_reply(2, {remote_.role}); return true; // Role Discovery
    case 0x080B: // Switch Role
        if (async_cmd(7, remote_.connected && remote_addr)) {
            remote_.role = p[6];
            auto role = address_body(kHciSuccess, kRemoteAddress);
            role.push_back(remote_.role);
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

uint8_t BtHciDevice::NextRemoteSignal() noexcept {
    if (++remote_.next_signal == 0u) {
        ++remote_.next_signal;
    }
    return remote_.next_signal;
}

bool BtHciDevice::SendRemoteData(uint16_t cid, std::span<const uint8_t> payload) {
    if (payload.size() > kAclBufferSize - 4u) {
        return false;
    }
    std::vector<uint8_t> packet;
    packet.reserve(8u + payload.size());
    PutLe16(packet, kRemoteHandle | 0x2000u); // beginning of an L2CAP PDU
    PutLe16(packet, static_cast<uint16_t>(payload.size() + 4u));
    PutLe16(packet, static_cast<uint16_t>(payload.size()));
    PutLe16(packet, cid);
    packet.insert(packet.end(), payload.begin(), payload.end());
    return QueueAclIn(packet);
}

bool BtHciDevice::SendRemoteSignal(uint8_t code, uint8_t id, std::span<const uint8_t> payload) {
    std::vector<uint8_t> cmd = {code, id};
    PutLe16(cmd, static_cast<uint16_t>(payload.size()));
    cmd.insert(cmd.end(), payload.begin(), payload.end());
    return SendRemoteData(kSignalCid, cmd);
}

bool BtHciDevice::SendRemoteReport(uint8_t id, std::span<const uint8_t> payload) {
    const auto& channel = remote_.channels[1];
    if (!channel.Ready()) {
        return false;
    }
    std::vector<uint8_t> body = {0xA1, id};
    PutLe16(body, remote_.buttons);
    body.insert(body.end(), payload.begin(), payload.end());
    return SendRemoteData(channel.guest_cid, body);
}

void BtHciDevice::PumpRemote() {
    if (!remote_.page_attempted && remote_.keys_read && remote_.has_key &&
        (scan_enable_ & 2u) != 0u && events_.size() < kMaxQueuedExternalEvents) {
        std::vector<uint8_t> request(kRemoteAddress.begin(), kRemoteAddress.end());
        request.insert(request.end(), kRemoteClass.begin(), kRemoteClass.end());
        request.push_back(1u); // ACL link
        QueueRemoteEvent(0x04, request);
        remote_.requested = true;
        remote_.page_attempted = true;
    }
    if (!remote_.connected) {
        return;
    }
    if (remote_.completed_packets != 0u && events_.size() < kMaxQueuedExternalEvents) {
        std::vector<uint8_t> credits = {1};
        PutLe16(credits, kRemoteHandle);
        PutLe16(credits, remote_.completed_packets);
        QueueRemoteEvent(0x13, credits);
        remote_.completed_packets = 0u;
    }

    // The pre-registered remote opens HID Control first, followed by Interrupt
    // once Control is configured in both directions. The console may instead
    // open the channels itself after an outgoing page.
    for (auto& channel : remote_.channels) {
        if (acl_in_.size() >= kAclBufferCount) {
            break;
        }
        std::vector<uint8_t> args;
        if (channel.guest_cid != 0u && channel.config_id == 0u && !channel.configured_here) {
            PutLe16(args, channel.guest_cid);
            PutLe16(args, 0u); // flags
            args.insert(args.end(), {0x01, 0x02, 0xB9, 0x00}); // MTU 185
            const uint8_t id = NextRemoteSignal();
            if (SendRemoteSignal(0x04, id, args)) {
                channel.config_id = id;
            }
        } else if (remote_.remote_initiated && channel.guest_cid == 0u &&
                   channel.connect_id == 0u &&
                   (channel.psm == 0x11u || remote_.channels[0].Ready())) {
            PutLe16(args, channel.psm);
            PutLe16(args, channel.cid);
            const uint8_t id = NextRemoteSignal();
            if (SendRemoteSignal(0x02, id, args)) {
                channel.connect_id = id;
            }
        }
    }

    while (remote_.read_remaining != 0u && acl_in_.size() < kAclBufferCount) {
        const uint16_t chunk = std::min<uint16_t>(remote_.read_remaining, 16u);
        const uint16_t address = remote_.read_address;
        std::array<uint8_t, 19> data{static_cast<uint8_t>((chunk - 1u) << 4),
                                     static_cast<uint8_t>(address >> 8), static_cast<uint8_t>(address)};
        std::copy_n(remote_.eeprom.data() + address, chunk, data.data() + 3);
        if (!SendRemoteReport(0x21, data)) {
            break;
        }
        remote_.read_address += chunk;
        remote_.read_remaining -= chunk;
    }
    if (remote_.report_requested && acl_in_.size() < kAclBufferCount) {
        std::array<uint8_t, 15> data{};
        std::copy(remote_.accel.begin(), remote_.accel.end(), data.begin());
        std::fill(data.begin() + 3, data.end(), 0xFFu);
        const auto& pointer = remote_.pointer;
        if (remote_.report_mode == kIrReportMode && pointer.visible &&
            (remote_.status_flags & kIrEnabled) != 0u) {
            constexpr uint8_t kDotSize = 4u;
            const auto write_dot = [&](size_t offset, uint16_t x) {
                // Extended IR: X and Y low bytes, then YYXXSSSS.
                data[offset] = static_cast<uint8_t>(x);
                data[offset + 1u] = static_cast<uint8_t>(pointer.y);
                data[offset + 2u] = static_cast<uint8_t>(
                    ((pointer.y >> 2u) & 0xC0u) | ((x >> 4u) & 0x30u) | kDotSize);
            };
            write_dot(3u, pointer.x - kIrHalfSpacing);
            write_dot(6u, pointer.x + kIrHalfSpacing);
        }
        const size_t size = remote_.report_mode == kIrReportMode ? data.size() :
                            remote_.report_mode == kAccelReportMode ? 3u : 0u;
        if (SendRemoteReport(remote_.report_mode, std::span{data}.first(size))) {
            remote_.report_requested = false;
        }
    }
}

void BtHciDevice::ReceiveRemoteAcl(std::span<const uint8_t> packet) {
    const uint16_t flags = ReadLe16(packet.data());
    if (!remote_.connected || (flags & 0x0FFFu) != kRemoteHandle) {
        return;
    }
    // Acknowledge even rejected L2CAP frames: they still used an ACL credit.
    if (remote_.completed_packets != std::numeric_limits<uint16_t>::max()) {
        ++remote_.completed_packets;
    }
    if ((flags & 0xC000u) != 0u) {
        return; // no broadcast traffic
    }
    auto& frame = remote_.l2cap_frame;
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
        ReceiveRemoteSignal(body);
    } else {
        for (auto& channel : remote_.channels) {
            if (channel.cid == cid && channel.Ready()) {
                ReceiveRemoteReport(channel, body);
                break;
            }
        }
    }
}

void BtHciDevice::ReceiveRemoteSignal(std::span<const uint8_t> frame) {
    const auto by_cid = [&](uint16_t cid) -> RemoteChannel* {
        for (auto& channel : remote_.channels) {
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
            auto channel = std::find_if(remote_.channels.begin(), remote_.channels.end(),
                                        [&](const RemoteChannel& c) { return c.psm == psm; });
            const bool available = channel != remote_.channels.end() && channel->guest_cid == 0u &&
                                   channel->connect_id == 0u && guest_cid >= 0x40u &&
                                   std::none_of(remote_.channels.begin(), remote_.channels.end(),
                                                [&](const auto& c) { return c.guest_cid == guest_cid; });
            PutLe16(reply, available ? channel->cid : 0u);
            PutLe16(reply, guest_cid);
            PutLe16(reply, available ? 0u : channel == remote_.channels.end() ? 2u : 4u);
            PutLe16(reply, 0u);
            if (SendRemoteSignal(0x03, id, reply) && available) {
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
                RemoteDisconnect(0x13);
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
                SendRemoteSignal(0x01, id, reply);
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
            if (SendRemoteSignal(0x05, id, reply) && result == 0u) {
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
                    RemoteDisconnect(0x13);
                    return;
                }
                channel->config_id = 0u;
                channel->configured_here = true;
                if (channel->psm == 0x13u) {
                    remote_.report_requested = true;
                }
            }
            break;
        }
        case 0x06: { // Disconnection Request
            auto* channel = size == 4u ? by_cid(ReadLe16(args.data())) : nullptr;
            if (channel != nullptr && channel->guest_cid == ReadLe16(args.data() + 2u) &&
                channel->guest_cid != 0u && SendRemoteSignal(0x07, id, args)) {
                *channel = {channel->psm, channel->cid};
                remote_.remote_initiated = false; // no immediate link/channel retry
                remote_.read_remaining = 0u;
                remote_.report_requested = false;
            }
            break;
        }
        case 0x08: // Echo Request
            SendRemoteSignal(0x09, id, args);
            break;
        case 0x0A: // Information Request
            if (size == 2u) {
                reply.assign(args.begin(), args.end());
                if (ReadLe16(args.data()) == 2u) { // extended features: basic only
                    reply.insert(reply.end(), {0, 0, 0, 0, 0, 0});
                } else {
                    PutLe16(reply, 1u); // not supported
                }
                SendRemoteSignal(0x0B, id, reply);
            }
            break;
        case 0x01: case 0x07: case 0x09: case 0x0B:
            break;
        default:
            PutLe16(reply, 0u); // command not understood
            SendRemoteSignal(0x01, id, reply);
            break;
        }
    }
}

void BtHciDevice::ReceiveRemoteReport(RemoteChannel& channel, std::span<const uint8_t> payload) {
    if (payload.empty()) {
        return;
    }
    const bool control = channel.psm == 0x11u;
    if (control && payload[0] == 0x15u) { // virtual-cable unplug
        RemoteDisconnect(0x13);
        return;
    }
    if (control && payload[0] == 0x52u) { // HID SET_REPORT (output)
        constexpr std::array<uint8_t, 1> success{0x00};
        SendRemoteData(channel.guest_cid, success);
    } else if (payload[0] != 0xA2u) {
        return;
    }
    if (payload.size() < 3u || !remote_.channels[1].Ready()) {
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
        remote_.status_flags = (remote_.status_flags & 0x0Fu) | (flags & 0xF0u);
        break;
    case 0x12: // data report mode
        if (payload.size() != 4u ||
            (payload[3] != 0x30u && payload[3] != 0x31u && payload[3] != kIrReportMode)) {
            error = 0x07u;
        } else {
            remote_.report_mode = payload[3];
            remote_.report_requested = true;
        }
        break;
    case 0x13: { // IR enable
        const bool enabled = (flags & 4u) != 0u;
        const bool was_enabled = (remote_.status_flags & kIrEnabled) != 0u;
        remote_.status_flags = (remote_.status_flags & ~kIrEnabled) | (enabled ? kIrEnabled : 0u);
        if (enabled != was_enabled && remote_.pointer.visible &&
            remote_.report_mode == kIrReportMode) {
            remote_.report_requested = true;
        }
        break;
    }
    case 0x14: // speaker enable
        remote_.status_flags = (remote_.status_flags & ~0x04u) | (flags & 4u);
        break;
    case 0x15: { // status: LEDs/IR/speaker flags, reserved, protocol, battery
        const std::array<uint8_t, 4> status{remote_.status_flags, 0u, 0u, 0xC0u};
        if (SendRemoteReport(0x20, status)) {
            // WPAD requests status again after its EEPROM handshake. Provide
            // a fresh data sample once that handshake has finished.
            remote_.report_requested = true;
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
            static_cast<size_t>(address) + length <= remote_.eeprom.size()) {
            std::copy_n(payload.data() + 7u, length, remote_.eeprom.data() + address);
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
        if ((flags & 0x0Eu) == 0u && payload[3] == 0u && length != 0u &&
            static_cast<size_t>(address) + length <= remote_.eeprom.size()) {
            remote_.read_address = address;
            remote_.read_remaining = length;
        } else {
            // Wii Remote sends a fixed-size read result; the low nibble is
            // the error and the unused high nibble is 0xF.
            const std::array<uint8_t, 19> failed{
                0xF8, static_cast<uint8_t>(address >> 8), static_cast<uint8_t>(address)};
            SendRemoteReport(0x21, failed);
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
        SendRemoteReport(0x22, ack);
    }
}
