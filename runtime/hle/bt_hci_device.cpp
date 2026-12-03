#include "hle/bt_hci_device.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace sportscompiled::hle {

namespace {

constexpr int32_t kIpcOk = 0;
constexpr int32_t kIpcEinval = -4;

constexpr uint8_t kHciSuccess = 0x00u;
constexpr uint8_t kHciUnknownCommand = 0x01u;
constexpr uint8_t kHciEventCommandComplete = 0x0Eu;

constexpr uint16_t kMaxStoredKeys = 16u;
constexpr uint16_t kAclBufferSize = 339u;
constexpr uint8_t kScoBufferSize = 64u;
constexpr uint16_t kAclBufferCount = 10u;

uint16_t ReadLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint16_t ReadBe16(const uint8_t* p) noexcept {
    return (static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]);
}

uint32_t ReadBe32(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

void PutLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

bool ReadVecEntry(const BtGuestMemory& mem, uint32_t vectors_addr, uint32_t idx, uint32_t& base,
                  uint32_t& len) noexcept {
    uint8_t raw[8]{};
    if (mem.read_bytes == nullptr || vectors_addr == 0u ||
        !mem.read_bytes(vectors_addr + idx * 8u, raw, sizeof(raw), mem.user_data)) {
        return false;
    }
    base = ReadBe32(raw);
    len = ReadBe32(raw + 4);
    return true;
}

} // namespace

void BtHciDevice::Reset() {
    open_ = false;
    event_read_ = {};
    acl_read_ = {};
    ResetControllerState();
}

void BtHciDevice::ResetControllerState() {
    events_.clear();
    acl_in_.clear();
    local_name_.fill(0);
    std::memcpy(local_name_.data(), "Wii", 4);
    class_of_device_ = {0x00u, 0x1Fu, 0x00u};
    scan_enable_ = 0u;
    inquiry_mode_ = 0u;
    page_timeout_ = 0x2000u;
}

void BtHciDevice::Open() {
    open_ = true;
    event_read_ = {};
    acl_read_ = {};
    ResetControllerState();
}

void BtHciDevice::Close(std::vector<BtAsyncCompletion>& completions) {
    for (HeldRead* read : {&event_read_, &acl_read_}) {
        if (read->active) {
            read->active = false;
            if (read->callback != 0u) {
                completions.push_back({read->callback, read->callback_arg, kIpcEinval});
            }
        }
    }
    open_ = false;
    events_.clear();
    acl_in_.clear();
}

BtTransferOutcome BtHciDevice::Ioctlv(uint32_t cmd, uint32_t in_count, uint32_t out_count,
                                      uint32_t vectors_addr, uint32_t callback,
                                      uint32_t callback_arg, bool async, const BtGuestMemory& mem,
                                      std::vector<BtAsyncCompletion>& cancelled) noexcept {
    if (!open_ || mem.read_bytes == nullptr) {
        return {kIpcEinval, kIpcEinval, true};
    }

    if (cmd == kUsbCtrlMsg && in_count == 6u && out_count == 1u) {
        uint32_t req_type_addr = 0, req_type_len = 0;
        uint32_t wlen_addr = 0, wlen_len = 0;
        uint32_t data_addr = 0, data_len = 0;
        if (!ReadVecEntry(mem, vectors_addr, 0u, req_type_addr, req_type_len) ||
            !ReadVecEntry(mem, vectors_addr, 4u, wlen_addr, wlen_len) ||
            !ReadVecEntry(mem, vectors_addr, 6u, data_addr, data_len) || req_type_len < 1u ||
            wlen_len < 2u) {
            return {kIpcEinval, kIpcEinval, true};
        }
        uint8_t bm_req_type = 0;
        uint8_t wlen_bytes[2]{};
        if (!mem.read_bytes(req_type_addr, &bm_req_type, 1u, mem.user_data) ||
            !mem.read_bytes(wlen_addr, wlen_bytes, 2u, mem.user_data)) {
            return {kIpcEinval, kIpcEinval, true};
        }
        const uint16_t wlen = ReadLe16(wlen_bytes);
        if (bm_req_type != 0x20u || wlen > data_len) {
            return {kIpcEinval, kIpcEinval, true};
        }
        std::vector<uint8_t> command(wlen);
        if (wlen > 0u && !mem.read_bytes(data_addr, command.data(), wlen, mem.user_data)) {
            return {kIpcEinval, kIpcEinval, true};
        }
        ExecuteHciCommand(command.data(), command.size());
        if (async) {
            if (callback != 0u) {
                cancelled.push_back({callback, callback_arg, static_cast<int32_t>(wlen)});
            }
            return {kIpcOk, 0, false};
        }
        return {kIpcOk, static_cast<int32_t>(wlen), true};
    }

    if ((cmd == kUsbBlkMsg || cmd == kUsbIntrMsg) && in_count == 2u && out_count == 1u) {
        uint32_t ep_addr = 0, ep_len = 0;
        uint32_t len_addr = 0, len_vec_len = 0;
        uint32_t data_addr = 0, data_len = 0;
        if (!ReadVecEntry(mem, vectors_addr, 0u, ep_addr, ep_len) ||
            !ReadVecEntry(mem, vectors_addr, 1u, len_addr, len_vec_len) ||
            !ReadVecEntry(mem, vectors_addr, 2u, data_addr, data_len) || ep_len < 1u ||
            len_vec_len < 2u) {
            return {kIpcEinval, kIpcEinval, true};
        }
        uint8_t endpoint = 0;
        uint8_t len_bytes[2]{};
        if (!mem.read_bytes(ep_addr, &endpoint, 1u, mem.user_data) ||
            !mem.read_bytes(len_addr, len_bytes, 2u, mem.user_data)) {
            return {kIpcEinval, kIpcEinval, true};
        }
        const uint16_t length = ReadBe16(len_bytes);
        if (length > data_len) {
            return {kIpcEinval, kIpcEinval, true};
        }
        if (cmd == kUsbBlkMsg && endpoint == kEpAclOut) {
            if (async) {
                if (callback != 0u) {
                    cancelled.push_back({callback, callback_arg, static_cast<int32_t>(length)});
                }
                return {kIpcOk, 0, false};
            }
            return {kIpcOk, static_cast<int32_t>(length), true};
        }
        if (async && ((cmd == kUsbIntrMsg && endpoint == kEpEvents) ||
                      (cmd == kUsbBlkMsg && endpoint == kEpAclIn))) {
            HeldRead& target = (endpoint == kEpEvents) ? event_read_ : acl_read_;
            if (target.active && target.callback != 0u) {
                cancelled.push_back({target.callback, target.callback_arg, kIpcEinval});
            }
            target = {true, data_addr, length, callback, callback_arg};
            return {kIpcOk, 0, false};
        }
    }

    std::fprintf(stderr, "[ios-bt] unsupported usb ioctlv cmd=0x%x in=%u out=%u async=%d\n",
                 cmd, in_count, out_count, async ? 1 : 0);
    return {kIpcEinval, kIpcEinval, true};
}

bool BtHciDevice::DeliverHeldRead(HeldRead& read, std::deque<std::vector<uint8_t>>& queue,
                                  BtAsyncCompletion& out, const BtGuestMemory& mem) noexcept {
    if (!read.active || queue.empty() || mem.write_bytes == nullptr) {
        return false;
    }
    const auto pkt = std::move(queue.front());
    queue.pop_front();
    const uint32_t size = static_cast<uint32_t>(std::min<size_t>(pkt.size(), read.length));
    if (size > 0u && !mem.write_bytes(read.buffer, pkt.data(), size, mem.user_data)) {
        read.active = false;
        out = {read.callback, read.callback_arg, kIpcEinval};
        return read.callback != 0u;
    }
    read.active = false;
    out = {read.callback, read.callback_arg, static_cast<int32_t>(size)};
    return read.callback != 0u;
}

bool BtHciDevice::PopReadyCompletion(BtAsyncCompletion& out, const BtGuestMemory& mem) noexcept {
    if (!open_) {
        return false;
    }
    if (DeliverHeldRead(event_read_, events_, out, mem)) {
        return true;
    }
    if (DeliverHeldRead(acl_read_, acl_in_, out, mem)) {
        return true;
    }
    return false;
}

void BtHciDevice::QueueCommandComplete(uint16_t opcode, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> event;
    event.reserve(5u + payload.size());
    event.push_back(kHciEventCommandComplete);
    event.push_back(static_cast<uint8_t>(3u + payload.size()));
    event.push_back(1u); // Num HCI Command Packets
    PutLe16(event, opcode);
    event.insert(event.end(), payload.begin(), payload.end());
    events_.push_back(std::move(event));
}

void BtHciDevice::ExecuteHciCommand(const uint8_t* data, size_t size) {
    if (data == nullptr || size < 3u) {
        return;
    }
    const uint16_t opcode = ReadLe16(data);
    const size_t param_len = data[2];
    const uint8_t* params = data + 3;
    const size_t avail = std::min(param_len, size - 3u);
    const uint8_t ogf = static_cast<uint8_t>((opcode >> 10) & 0x3Fu);

    switch (ogf) {
    case 0x03u: // Host Controller & Baseband
        HandleBasebandCommand(opcode, params, avail);
        return;
    case 0x04u: // Informational Parameters
        HandleInfoCommand(opcode);
        return;
    case 0x3Fu: // Broadcom BCM2045 vendor patch/control
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    default:
        std::fprintf(stderr, "[ios-bt] unhandled HCI opcode 0x%04x (ogf=0x%02x)\n", opcode, ogf);
        QueueCommandComplete(opcode, {kHciUnknownCommand});
        return;
    }
}

void BtHciDevice::HandleBasebandCommand(uint16_t opcode, const uint8_t* params, size_t len) {
    const uint16_t ocf = opcode & 0x03FFu;
    switch (ocf) {
    case 0x0003u: // Reset
        ResetControllerState();
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    case 0x000Du: { // Read Stored Link Key
        std::vector<uint8_t> body = {kHciSuccess};
        PutLe16(body, kMaxStoredKeys);
        PutLe16(body, 0u);
        QueueCommandComplete(opcode, body);
        return;
    }
    case 0x0011u: { // Write Stored Link Key
        const uint8_t count = len >= 1u ? params[0] : 0u;
        QueueCommandComplete(opcode, {kHciSuccess, count});
        return;
    }
    case 0x0012u: { // Delete Stored Link Key
        std::vector<uint8_t> body = {kHciSuccess};
        PutLe16(body, 0u);
        QueueCommandComplete(opcode, body);
        return;
    }
    case 0x0013u: // Change Local Name
        if (len >= local_name_.size()) {
            std::memcpy(local_name_.data(), params, local_name_.size());
        }
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    case 0x0014u: { // Read Local Name
        std::vector<uint8_t> body = {kHciSuccess};
        body.insert(body.end(), local_name_.begin(), local_name_.end());
        QueueCommandComplete(opcode, body);
        return;
    }
    case 0x0018u: // Write Page Timeout
        if (len >= 2u) {
            page_timeout_ = ReadLe16(params);
        }
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    case 0x0019u: // Read Scan Enable
        QueueCommandComplete(opcode, {kHciSuccess, scan_enable_});
        return;
    case 0x001Au: // Write Scan Enable
        if (len >= 1u) {
            scan_enable_ = params[0];
        }
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    case 0x0023u: // Read Class of Device
        QueueCommandComplete(opcode, {kHciSuccess, class_of_device_[0], class_of_device_[1],
                                      class_of_device_[2]});
        return;
    case 0x0024u: // Write Class of Device
        if (len >= 3u) {
            std::copy(params, params + 3, class_of_device_.begin());
        }
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    case 0x0028u: // Write Automatic Flush Timeout
    case 0x0037u: { // Write Link Supervision Timeout
        std::vector<uint8_t> body = {kHciSuccess};
        PutLe16(body, len >= 2u ? ReadLe16(params) : 0u);
        QueueCommandComplete(opcode, body);
        return;
    }
    case 0x0035u: // Host Number Of Completed Packets (no event)
        return;
    case 0x0045u: // Write Inquiry Mode
        if (len >= 1u) {
            inquiry_mode_ = params[0];
        }
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    case 0x0001u: // Set Event Mask
    case 0x0005u: // Set Event Filter
    case 0x000Au: // Write PIN Type
    case 0x0016u: // Write Connection Accept Timeout
    case 0x001Cu: // Write Page Scan Activity
    case 0x001Eu: // Write Inquiry Scan Activity
    case 0x0020u: // Write Authentication Enable
    case 0x0022u: // Write Encryption Mode
    case 0x0031u: // Set Controller To Host Flow Control
    case 0x0033u: // Host Buffer Size
    case 0x003Au: // Write Current IAC LAP
    case 0x003Fu: // Set AFH Host Channel Classification
    case 0x0043u: // Write Inquiry Scan Type
    case 0x0047u: // Write Page Scan Type
        QueueCommandComplete(opcode, {kHciSuccess});
        return;
    default:
        std::fprintf(stderr, "[ios-bt] unhandled baseband HCI opcode 0x%04x\n", opcode);
        QueueCommandComplete(opcode, {kHciUnknownCommand});
        return;
    }
}

void BtHciDevice::HandleInfoCommand(uint16_t opcode) {
    switch (opcode & 0x03FFu) {
    case 0x0001u: { // Read Local Version Information (BCM2045)
        std::vector<uint8_t> body = {kHciSuccess, 0x03u};
        PutLe16(body, 0x40A7u);
        body.push_back(0x03u);
        PutLe16(body, 0x000Fu);
        PutLe16(body, 0x430Eu);
        QueueCommandComplete(opcode, body);
        return;
    }
    case 0x0003u: // Read Local Supported Features
        QueueCommandComplete(
            opcode, {kHciSuccess, 0xFFu, 0xFFu, 0x8Du, 0xFEu, 0x9Bu, 0xF9u, 0x00u, 0x80u});
        return;
    case 0x0005u: { // Read Buffer Size
        std::vector<uint8_t> body = {kHciSuccess};
        PutLe16(body, kAclBufferSize);
        body.push_back(kScoBufferSize);
        PutLe16(body, kAclBufferCount);
        PutLe16(body, 0u);
        QueueCommandComplete(opcode, body);
        return;
    }
    case 0x0009u: // Read BD_ADDR
        QueueCommandComplete(opcode, {kHciSuccess, 0x11u, 0x22u, 0x33u, 0x44u, 0x17u, 0x00u});
        return;
    default:
        std::fprintf(stderr, "[ios-bt] unhandled info HCI opcode 0x%04x\n", opcode);
        QueueCommandComplete(opcode, {kHciUnknownCommand});
        return;
    }
}

} // namespace sportscompiled::hle
