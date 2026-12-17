#pragma once

#include "hle/nunchuk.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

namespace sportscompiled::hle {

struct BtGuestMemory {
    void* user_data = nullptr;
    bool (*read_bytes)(uint32_t address, uint8_t* dst, size_t length, void* user_data) = nullptr;
    bool (*write_bytes)(uint32_t address, const uint8_t* src, size_t length,
                        void* user_data) = nullptr;
};

struct BtAsyncCompletion {
    uint32_t callback = 0;
    uint32_t callback_arg = 0;
    int32_t result = 0;
};

struct BtTransferOutcome {
    int32_t ios_return = 0;
    int32_t callback_result = 0;
    bool invoke_callback = true;
};

// Minimal Starlet OH1 Bluetooth host-controller USB device (/dev/usb/oh1/57e/305)
// handling HCI control transfers, queued event/ACL reads, and BCM2045 init.
class BtHciDevice {
public:
    static constexpr uint32_t kUsbCtrlMsg = 0u;
    static constexpr uint32_t kUsbBlkMsg = 1u;
    static constexpr uint32_t kUsbIntrMsg = 2u;

    static constexpr uint8_t kEpEvents = 0x81u;
    static constexpr uint8_t kEpAclIn = 0x82u;
    static constexpr uint8_t kEpAclOut = 0x02u;
    static constexpr size_t kMaxRemotes = 4u;

    // Called on the IOS pump thread for a complete HCI ACL packet (4-byte header, no H4
    // type byte). The packet view is valid only during the call. The handler may enqueue
    // replies, but must not reenter transfer or device lifecycle methods.
    using AclOutHandler = void (*)(BtHciDevice& device, std::span<const uint8_t> packet,
                                   void* user_data) noexcept;

    BtHciDevice() { Reset(); }

    void Reset();
    void Open();
    void Close(std::vector<BtAsyncCompletion>& completions);

    // Opt-in deterministic, pre-registered RVL-CNT-01 fixture(s). Configure
    // before Open, on the IOS pump thread. No physical device or network is consulted.
    void EnableRemoteFixture(bool enabled = true, size_t remote_count = 1u) noexcept;
    size_t RemoteFixtureCount() const noexcept { return remote_enabled_ ? remote_count_ : 0u; }
    void EnableNunchuk(size_t slot);
    void SetNunchukTables(size_t slot, const Nunchuk::Tables& tables);
    void SetNunchukSample(size_t slot, const Nunchuk::Sample& input);
    // WPAD core-button mask (A+B = 0x0C00). Request one input sample; if the
    // queue is full, the latest requested sample is retried by the IOS pump.
    void SetRemoteButtons(uint16_t buttons) { SetRemoteButtons(0u, buttons); }
    void SetRemoteButtons(size_t slot, uint16_t buttons);
    // Raw 1024x768 IR sensor center (neutral: 512,384), with no axis conversion.
    // Off-sensor centers are hidden; edge centers are clamped to keep both dots valid.
    // Like buttons, request a sample on the IOS pump thread, but only in IR report modes.
    void SetRemotePointer(uint16_t center_x, uint16_t center_y, bool visible) {
        SetRemotePointer(0u, center_x, center_y, visible);
    }
    void SetRemotePointer(size_t slot, uint16_t center_x, uint16_t center_y, bool visible);
    static std::array<uint8_t, 12> EncodePointerIr(uint16_t center_x, uint16_t center_y, bool visible);
    // Replace synthetic two-dot IR with raw 12-byte Extended IR camera data from a real
    // Wii Remote (4 blobs x 3 bytes, unused slots 0xFF).
    void SetRemoteRawIr(size_t slot, std::span<const uint8_t> raw_ir12);
    // Queue a chronological HID input sample (buttons, 8-bit XYZ accel, optional 12-byte IR)
    // so 100 Hz hardware reports preserve full swing waveforms across retrace frames.
    void PushRemoteInputSample(size_t slot, uint16_t buttons, std::array<uint8_t, 3> accel,
                               std::span<const uint8_t> raw_ir12 = {});
    // Raw 8-bit accelerometer samples (0x80 = 0G, 0x9A = +1G). Requests a sample on
    // the IOS pump thread in accelerometer report modes.
    void SetRemoteAccel(uint8_t x, uint8_t y, uint8_t z) { SetRemoteAccel(0u, x, y, z); }
    void SetRemoteAccel(size_t slot, uint8_t x, uint8_t y, uint8_t z);
    static std::array<uint8_t, 0x461> RemoteDeviceInfo(size_t remote_count = 1u) noexcept; // Raw BT.DINF value

    // The caller owns user_data and must detach the handler before it expires. The
    // binding survives resets and takes priority over the built-in ACL fixture.
    void SetAclOutHandler(AclOutHandler handler, void* user_data = nullptr) noexcept {
        acl_out_handler_ = handler;
        acl_out_user_data_ = user_data;
    }

    // Same thread as Ioctlv/PopReadyCompletion. Copy a complete unprefixed HCI packet
    // into the pending IN queue; return false for a closed device, bad length, or full queue.
    bool QueueAclIn(std::span<const uint8_t> packet);
    bool QueueHciEvent(std::span<const uint8_t> packet);

    bool IsOpen() const noexcept { return open_; }
    size_t QueuedEventCount() const noexcept { return events_.size(); }

    BtTransferOutcome Ioctlv(uint32_t cmd, uint32_t in_count, uint32_t out_count,
                             uint32_t vectors_addr, uint32_t callback, uint32_t callback_arg,
                             bool async, const BtGuestMemory& mem,
                             std::vector<BtAsyncCompletion>& cancelled) noexcept;

    bool PopReadyCompletion(BtAsyncCompletion& out, const BtGuestMemory& mem) noexcept;

private:
    struct HeldRead {
        bool active = false;
        uint32_t buffer = 0;
        uint32_t length = 0;
        uint32_t callback = 0;
        uint32_t callback_arg = 0;
    };

    void ExecuteHciCommand(const uint8_t* data, size_t size);
    void HandleBasebandCommand(uint16_t opcode, const uint8_t* params, size_t len);
    void HandleInfoCommand(uint16_t opcode);
    void QueueCommandComplete(uint16_t opcode, const std::vector<uint8_t>& payload);
    void ResetControllerState();

    struct RemoteChannel {
        uint16_t psm = 0;
        uint16_t cid = 0;
        uint16_t guest_cid = 0;
        uint8_t connect_id = 0;
        uint8_t config_id = 0;
        bool configured_here = false;
        bool configured_by_guest = false;

        bool Ready() const noexcept { return configured_here && configured_by_guest; }
    };

    struct RemoteInputSample {
        uint16_t buttons = 0;
        std::array<uint8_t, 3> accel{0x80u, 0x80u, 0x9Au};
        std::array<uint8_t, 12> raw_ir{
            0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
            0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};
        Nunchuk::Sample extension = Nunchuk::kRest;
        bool has_raw_ir = false;
    };

    struct RemoteState {
        std::array<RemoteChannel, 2> channels{{{0x11u, 0x40u}, {0x13u, 0x41u}}};
        std::array<uint8_t, 0x1700> eeprom{};
        std::array<uint8_t, 16> key{};
        std::array<uint8_t, 6> address{};
        std::vector<uint8_t> l2cap_frame;
        std::deque<RemoteInputSample> pending_samples;
        std::array<uint8_t, 12> raw_ir{
            0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
            0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu};
        std::array<uint8_t, 3> accel{0x80u, 0x80u, 0x9Au};
        uint16_t handle = 0x000Bu;
        Nunchuk extension;
        bool read_extension = false;
        uint16_t read_address = 0;
        uint16_t read_remaining = 0;
        uint16_t buttons = 0;
        uint16_t completed_packets = 0;
        uint8_t next_signal = 0;
        uint8_t report_mode = 0x30u;
        uint8_t status_flags = 0;
        uint8_t role = 0;
        bool has_key = false;
        bool keys_read = false;
        bool requested = false;
        bool page_attempted = false;
        bool connected = false;
        bool remote_initiated = false;
        bool auth_pending = false;
        bool pin_pending = false;
        bool report_requested = false;
    };

    static std::array<uint8_t, 6> RemoteAddress(size_t slot) noexcept;
    RemoteState* FindRemoteByAddress(std::span<const uint8_t> address) noexcept;
    RemoteState* FindRemoteByHandle(uint16_t handle) noexcept;
    bool HandleRemoteHci(uint16_t opcode, std::span<const uint8_t> params);
    void ResetRemoteLink(RemoteState& remote);
    void PumpRemote();
    void PumpRemoteReports(RemoteState& remote);
    bool SendInputReport(RemoteState& remote, const RemoteInputSample& sample);
    void ReceiveRemoteAcl(std::span<const uint8_t> packet);
    void ReceiveRemoteSignal(RemoteState& remote, std::span<const uint8_t> frame);
    void ReceiveRemoteReport(RemoteState& remote, RemoteChannel& channel,
                             std::span<const uint8_t> payload);
    void RemoteConnectionComplete(uint8_t status, uint16_t handle,
                                  std::span<const uint8_t> address);
    void RemoteDisconnect(RemoteState& remote, uint8_t reason);
    uint8_t NextRemoteSignal(RemoteState& remote) noexcept;
    bool SendRemoteData(const RemoteState& remote, uint16_t cid, std::span<const uint8_t> payload);
    bool SendRemoteSignal(const RemoteState& remote, uint8_t code, uint8_t id,
                          std::span<const uint8_t> payload);
    bool SendRemoteReport(const RemoteState& remote, uint8_t id,
                          std::span<const uint8_t> payload);
    void QueueRemoteEvent(uint8_t code, std::span<const uint8_t> payload);
    void QueueCommandStatus(uint16_t opcode, uint8_t status);

    static bool DeliverHeldRead(HeldRead& read, std::deque<std::vector<uint8_t>>& queue,
                                BtAsyncCompletion& out, const BtGuestMemory& mem) noexcept;

    bool open_ = false;
    HeldRead event_read_{};
    HeldRead acl_read_{};
    std::deque<std::vector<uint8_t>> events_;
    std::deque<std::vector<uint8_t>> acl_in_;
    AclOutHandler acl_out_handler_ = nullptr;
    void* acl_out_user_data_ = nullptr;
    std::array<uint8_t, 248> local_name_{};
    std::array<uint8_t, 3> class_of_device_{0x00u, 0x1Fu, 0x00u};
    uint8_t scan_enable_ = 0u;
    uint8_t inquiry_mode_ = 0u;
    uint16_t page_timeout_ = 0x2000u;
    bool remote_enabled_ = false;
    size_t remote_count_ = 1u;
    size_t pump_cursor_ = 0u;
    std::array<RemoteState, kMaxRemotes> remotes_{};
};

} // namespace sportscompiled::hle
