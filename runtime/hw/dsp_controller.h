#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Wii / GameCube DSP Interface (0xCC005000 - 0xCC00503F).
// Models the Rev 1 single-task AX mailbox exchange, control/status (DSP_CSR),
// boot-time ARAM DMA completion, and host-stepped AI DMA for 32 kHz output.
// The mailbox implementation does not execute AX commands or generate PCM.
class DspController {
public:
    static constexpr uint32_t kBaseAddress = 0xCC005000u;
    static constexpr uint32_t kEndAddress = 0xCC005040u;

    static constexpr uint32_t kRegDspMboxHi = 0xCC005000u;
    static constexpr uint32_t kRegDspMboxLo = 0xCC005002u;
    static constexpr uint32_t kRegCpuMboxHi = 0xCC005004u;
    static constexpr uint32_t kRegCpuMboxLo = 0xCC005006u;
    static constexpr uint32_t kRegCsr = 0xCC00500Au;
    static constexpr uint32_t kRegArSize = 0xCC005012u;
    static constexpr uint32_t kRegArMode = 0xCC005016u;
    static constexpr uint32_t kRegArRefresh = 0xCC00501Au;
    static constexpr uint32_t kRegArDmaMmAddrHi = 0xCC005020u;
    static constexpr uint32_t kRegArDmaMmAddrLo = 0xCC005022u;
    static constexpr uint32_t kRegArDmaArAddrHi = 0xCC005024u;
    static constexpr uint32_t kRegArDmaArAddrLo = 0xCC005026u;
    static constexpr uint32_t kRegArDmaCntHi = 0xCC005028u;
    static constexpr uint32_t kRegArDmaCntLo = 0xCC00502Au;
    static constexpr uint32_t kRegAiDmaStartHi = 0xCC005030u;
    static constexpr uint32_t kRegAiDmaStartLo = 0xCC005032u;
    static constexpr uint32_t kRegAiDmaCsr = 0xCC005036u;
    static constexpr uint32_t kRegAiDmaBytesLeft = 0xCC00503Au;

    static constexpr uint16_t kAiDmaPlay = 1u << 15;
    static constexpr uint16_t kAiDmaLengthMask = 0x7FFFu;
    static constexpr uint32_t kAiDmaBlockBytes = 32u;
    // One block holds eight stereo s16 sample frames.
    static constexpr uint32_t kAiDmaBlockPeriodNs = 250'000u;

    // DSP_CSR bits.
    static constexpr uint16_t kCsrReset = 1u << 0;
    static constexpr uint16_t kCsrPiInt = 1u << 1;
    static constexpr uint16_t kCsrHalt = 1u << 2;
    static constexpr uint16_t kCsrAidInt = 1u << 3;
    static constexpr uint16_t kCsrAidIntMask = 1u << 4;
    static constexpr uint16_t kCsrArInt = 1u << 5;
    static constexpr uint16_t kCsrArIntMask = 1u << 6;
    static constexpr uint16_t kCsrDspInt = 1u << 7;
    static constexpr uint16_t kCsrDspIntMask = 1u << 8;
    static constexpr uint16_t kCsrDmaInt = 1u << 9;
    static constexpr uint16_t kCsrArDmaInit = 1u << 10;
    static constexpr uint16_t kCsrRes = 1u << 11;

    static constexpr uint16_t kCsrW1cBits = kCsrAidInt | kCsrArInt | kCsrDspInt;
    static constexpr uint16_t kCsrWritableBits =
        kCsrPiInt | kCsrHalt | kCsrAidIntMask | kCsrArIntMask |
        kCsrDspIntMask;

    // Both mailboxes use bit 15 of the high register as their full flag.
    static constexpr uint16_t kMboxStatusBit = 0x8000u;
    static constexpr uint32_t kOsAudioInitMail = 0x80544348u;
    static constexpr uint32_t kBootRomReadyMail = 0x8071FEEDu;
    static constexpr uint32_t kAxInitMail = 0xDCD10000u;
    static constexpr uint32_t kAxResumeMail = 0xDCD10001u;
    static constexpr uint32_t kAxYieldMail = 0xDCD10002u;
    static constexpr uint32_t kAxSyncMail = 0xDCD10004u;
    static constexpr uint16_t kAxCommandListBytes = 128u;

    using AxCommandListCallback = void (*)(uint32_t physical_address,
                                            uint16_t byte_count, void* user_data);

    struct AudioDmaCallbacks {
        // Copy one complete block from Wii physical RAM, or return false.
        bool (*read)(uint32_t address, uint8_t* dst, std::size_t length,
                     void* user_data) = nullptr;
        // Raw big-endian stereo s16, exactly one block; valid only during the call.
        void (*capture)(std::span<const uint8_t> pcm, void* user_data) = nullptr;
        void* user_data = nullptr;
    };

    explicit DspController(ProcessorInterface& pi) noexcept : pi_(pi) {
        Reset();
    }

    void Reset() noexcept;

    void SetAudioDmaCallbacks(AudioDmaCallbacks callbacks) noexcept {
        audio_dma_callbacks_ = callbacks;
    }

    // Optional guest-thread handoff before the mailbox completion IRQs. The
    // callback may access guest RAM but must not re-enter this controller.
    // The Rev 1 SDK list always has OUTPUT followed by END; without a callback
    // the same SYNC/YIELD exchange occurs, but no output buffers are written.
    void SetAxCommandListCallback(AxCommandListCallback callback, void* user_data) noexcept {
        ax_command_list_callback_ = callback;
        ax_command_list_user_data_ = user_data;
    }

    // Advance on the guest thread, independently of the AI MMIO sample counter.
    // DMA and IRQs progress without capture, including after a failed RAM read.
    // Callbacks may access MMIO; nested advances are ignored.
    void AdvanceAudioDma(uint32_t elapsed_ns) noexcept;

    bool Read16(uint32_t address, uint16_t& out_value) noexcept;
    bool Write16(uint32_t address, uint16_t value) noexcept;

    bool Read32(uint32_t address, uint32_t& out_value) noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

    void RaiseInterrupt(uint16_t flags) noexcept;

private:
    enum class MailState { Stopped, Starting, BootRom, AxIdle, AxAddress, AxSync, AxYielded };

    void ResetMailbox() noexcept;
    void ServiceMailbox() noexcept;
    void HandleDspMail(uint32_t mail) noexcept;
    void PostCpuMail(uint32_t mail, bool interrupt) noexcept;
    void ReloadAudioDma() noexcept;
    void CaptureAudioDmaBlock(uint32_t address) noexcept;
    void SyncInterrupt() noexcept;

    ProcessorInterface& pi_;
    uint16_t dsp_mbox_hi_ = 0;
    uint16_t dsp_mbox_lo_ = 0;
    uint16_t cpu_mbox_hi_ = 0;
    uint16_t cpu_mbox_lo_ = 0;
    uint16_t csr_ = 0;
    uint16_t ar_size_ = 0;
    uint16_t ar_mode_ = 0;
    uint16_t ar_refresh_ = 0;
    uint32_t ar_dma_mmaddr_ = 0;
    uint32_t ar_dma_araddr_ = 0;
    uint32_t ar_dma_cnt_ = 0;
    uint16_t ai_dma_start_hi_ = 0;
    uint16_t ai_dma_start_lo_ = 0;
    uint16_t ai_dma_csr_ = 0;
    uint16_t ai_dma_blocks_left_ = 0;
    uint32_t ai_dma_source_ = 0;
    uint32_t ai_dma_phase_ns_ = 0;
    AudioDmaCallbacks audio_dma_callbacks_{};
    bool advancing_audio_dma_ = false;
    MailState mail_state_ = MailState::Stopped;
    std::size_t ax_boot_mail_index_ = 0;
    bool os_boot_aram_dma_ = false;
    AxCommandListCallback ax_command_list_callback_ = nullptr;
    void* ax_command_list_user_data_ = nullptr;
};

} // namespace sportscompiled::hw
