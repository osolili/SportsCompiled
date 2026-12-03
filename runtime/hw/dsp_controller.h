#pragma once

#include <cstdint>

#include "hw/processor_interface.h"

namespace sportscompiled::hw {

// Wii / GameCube DSP Interface (0xCC005000 - 0xCC00503F).
// Models DSP mailboxes, control/status register (DSP_CSR), ARAM size, and
// synchronous ARAM DMA completion needed by __OSInitAudioSystem and OSInterrupt.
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

    // CPU mailbox status bit (bit 15 of DSP_CPUMBOX_H).
    static constexpr uint16_t kCpuMboxStatusBit = 0x8000u;
    // Standard Nintendo DSP boot ROM initialization completion mail.
    static constexpr uint32_t kDspInitDoneMail = 0xDCD10000u;
    // __DSP_boot_task final mailbox command (bit 31 stripped by hardware write).
    static constexpr uint32_t kMailSetStartVectorLow31 = 0x00F3D001u;

    explicit DspController(ProcessorInterface& pi) noexcept : pi_(pi) {
        Reset();
    }

    void Reset() noexcept;

    bool Read16(uint32_t address, uint16_t& out_value) noexcept;
    bool Write16(uint32_t address, uint16_t value) noexcept;

    bool Read32(uint32_t address, uint32_t& out_value) noexcept;
    bool Write32(uint32_t address, uint32_t value) noexcept;

    void RaiseInterrupt(uint16_t flags) noexcept;

private:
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
    uint16_t ai_dma_bytes_left_ = 0;
    bool pending_init_mail_ = false;
    bool awaiting_start_vector_ = false;
};

} // namespace sportscompiled::hw
