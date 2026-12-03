#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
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

    BtHciDevice() { Reset(); }

    void Reset();
    void Open();
    void Close(std::vector<BtAsyncCompletion>& completions);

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

    static bool DeliverHeldRead(HeldRead& read, std::deque<std::vector<uint8_t>>& queue,
                                BtAsyncCompletion& out, const BtGuestMemory& mem) noexcept;

    bool open_ = false;
    HeldRead event_read_{};
    HeldRead acl_read_{};
    std::deque<std::vector<uint8_t>> events_;
    std::deque<std::vector<uint8_t>> acl_in_;
    std::array<uint8_t, 248> local_name_{};
    std::array<uint8_t, 3> class_of_device_{0x00u, 0x1Fu, 0x00u};
    uint8_t scan_enable_ = 0u;
    uint8_t inquiry_mode_ = 0u;
    uint16_t page_timeout_ = 0x2000u;
};

} // namespace sportscompiled::hle
