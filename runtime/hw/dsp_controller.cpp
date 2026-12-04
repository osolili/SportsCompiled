#include "hw/dsp_controller.h"

#include <array>

namespace sportscompiled::hw {

namespace {

constexpr uint32_t kDmaPhysicalAddressMask = 0x1FFFFFE0u;

// __DSP_boot_task command/value pairs, with the mailbox's status bit removed.
// The IRAM source, byte length, and entry vector identify the RSPE01_01 AX
// task (ogws axDspSlave / axDspSlaveLength / axDspInitVector).
constexpr std::array<uint32_t, 10> kRev1AxBoot{
    0x00F3A001u, 0x003AC840u, // IRAM source
    0x00F3C002u, 0u,          // IRAM destination
    0x00F3A002u, 0x2000u,     // IRAM length
    0x00F3B002u, 0u,
    0x00F3D001u, 0x0010u,     // initial entry point
};
constexpr uint32_t kAxCommandListHeader = 0x3ABE0000u | DspController::kAxCommandListBytes;

uint32_t NormalizeAddress(uint32_t address) noexcept {
    if (address >= 0xCD005000u && address < 0xCD005040u) {
        return address - 0x01000000u;
    }
    return address;
}

} // namespace

void DspController::Reset() noexcept {
    ResetMailbox();
    csr_ = 0;
    ar_size_ = 0;
    ar_mode_ = 0;
    ar_refresh_ = 0;
    ar_dma_mmaddr_ = 0;
    ar_dma_araddr_ = 0;
    ar_dma_cnt_ = 0;
    ai_dma_start_hi_ = 0;
    ai_dma_start_lo_ = 0;
    ai_dma_csr_ = 0;
    ai_dma_blocks_left_ = 0;
    ai_dma_source_ = 0;
    ai_dma_phase_ns_ = 0;
    SyncInterrupt();
}

void DspController::ResetMailbox() noexcept {
    dsp_mbox_hi_ = 0;
    dsp_mbox_lo_ = 0;
    cpu_mbox_hi_ = 0;
    cpu_mbox_lo_ = 0;
    mail_state_ = MailState::Stopped;
    ax_boot_mail_index_ = 0;
    os_boot_aram_dma_ = false;
}

void DspController::ServiceMailbox() noexcept {
    if ((csr_ & kCsrHalt) != 0 || (cpu_mbox_hi_ & kMboxStatusBit) != 0) {
        return;
    }

    if (mail_state_ == MailState::Starting) {
        // __OSInitAudioSystem runs its temporary DSP init program; DSPInit
        // later starts the boot ROM. Both mails are polled, not IRQs.
        mail_state_ = os_boot_aram_dma_ ? MailState::Stopped : MailState::BootRom;
        PostCpuMail(os_boot_aram_dma_ ? kOsAudioInitMail : kBootRomReadyMail, false);
        return;
    }
    if (mail_state_ == MailState::AxSync) {
        mail_state_ = MailState::AxYielded;
        PostCpuMail(kAxYieldMail, true);
        return;
    }
    if ((dsp_mbox_hi_ & kMboxStatusBit) != 0 && mail_state_ != MailState::Stopped) {
        dsp_mbox_hi_ &= static_cast<uint16_t>(~kMboxStatusBit);
        HandleDspMail((static_cast<uint32_t>(dsp_mbox_hi_) << 16) | dsp_mbox_lo_);
    }
}

void DspController::HandleDspMail(uint32_t mail) noexcept {
    switch (mail_state_) {
    case MailState::BootRom:
        if (mail != kRev1AxBoot[ax_boot_mail_index_]) {
            ax_boot_mail_index_ = (mail == kRev1AxBoot.front()) ? 1u : 0u;
        } else if (++ax_boot_mail_index_ == kRev1AxBoot.size()) {
            ax_boot_mail_index_ = 0;
            mail_state_ = MailState::AxIdle;
            PostCpuMail(kAxInitMail, true);
        }
        break;
    case MailState::AxIdle:
        // The size in AXOut's BABE0080 mail is a byte count, not u16 words.
        if (mail == kAxCommandListHeader) {
            mail_state_ = MailState::AxAddress;
        }
        break;
    case MailState::AxAddress:
        // The SDK's Rev 1 lists always end with OUTPUT (or OUTPUT_DPL2)
        // then END. In axDspSlave, OUTPUT waits for the CPU to consume SYNC
        // before command processing continues. Do not overwrite that mail
        // with the YIELD raised by END, even when interrupts are masked.
        if (ax_command_list_callback_ != nullptr) {
            ax_command_list_callback_(mail & kDmaPhysicalAddressMask, kAxCommandListBytes,
                                      ax_command_list_user_data_);
        }
        mail_state_ = MailState::AxSync;
        PostCpuMail(kAxSyncMail, true);
        break;
    case MailState::AxYielded:
        // AX dispatches these SDK CDD1xxxx mails using only the low half.
        switch (static_cast<uint16_t>(mail)) {
        case 0x0000u: // RESUME: run the AX resume vector and acknowledge it.
            mail_state_ = MailState::AxIdle;
            PostCpuMail(kAxResumeMail, true);
            break;
        case 0x0002u: // RESET: return to the ROM, not a DSP_DONE IRQ.
            mail_state_ = MailState::BootRom;
            PostCpuMail(kBootRomReadyMail, false);
            break;
        case 0x0003u: // CONTINUE: accept another command list without an ACK.
            mail_state_ = MailState::AxIdle;
            break;
        default: // NEW_UCODE and task switching are not implemented.
            break;
        }
        break;
    case MailState::Starting:
    case MailState::Stopped:
    case MailState::AxSync:
        break;
    }
}

void DspController::PostCpuMail(uint32_t mail, bool interrupt) noexcept {
    cpu_mbox_hi_ = static_cast<uint16_t>(mail >> 16) | kMboxStatusBit;
    cpu_mbox_lo_ = static_cast<uint16_t>(mail);
    if (interrupt) {
        RaiseInterrupt(kCsrDspInt);
    }
}

void DspController::AdvanceAudioDma(uint32_t elapsed_ns) noexcept {
    if (advancing_audio_dma_) {
        return;
    }

    advancing_audio_dma_ = true;
    while (ai_dma_blocks_left_ != 0) {
        const uint32_t until_block = kAiDmaBlockPeriodNs - ai_dma_phase_ns_;
        if (elapsed_ns < until_block) {
            ai_dma_phase_ns_ += elapsed_ns;
            break;
        }
        elapsed_ns -= until_block;
        ai_dma_phase_ns_ = 0;

        const uint32_t source = ai_dma_source_;
        ai_dma_source_ = (ai_dma_source_ + kAiDmaBlockBytes) & kDmaPhysicalAddressMask;
        const bool completed = --ai_dma_blocks_left_ == 0;
        if (completed) {
            // Latch the next buffer before an IRQ handler can reprogram the registers.
            ReloadAudioDma();
            csr_ |= kCsrAidInt;
        }

        CaptureAudioDmaBlock(source);
        if (completed) {
            SyncInterrupt();
        }
    }
    advancing_audio_dma_ = false;
}

void DspController::ReloadAudioDma() noexcept {
    ai_dma_source_ = (static_cast<uint32_t>(ai_dma_start_hi_) << 16) | ai_dma_start_lo_;
    ai_dma_blocks_left_ = ai_dma_csr_ & kAiDmaLengthMask;
}

void DspController::CaptureAudioDmaBlock(uint32_t address) noexcept {
    const auto callbacks = audio_dma_callbacks_;
    if (callbacks.read == nullptr || callbacks.capture == nullptr) {
        return;
    }
    std::array<uint8_t, kAiDmaBlockBytes> pcm{};
    if (callbacks.read(address, pcm.data(), pcm.size(), callbacks.user_data)) {
        callbacks.capture(pcm, callbacks.user_data);
    }
}

bool DspController::Read16(uint32_t address, uint16_t& out_value) noexcept {
    switch (NormalizeAddress(address)) {
    case kRegDspMboxHi:
        out_value = dsp_mbox_hi_;
        return true;
    case kRegDspMboxLo:
        out_value = dsp_mbox_lo_;
        return true;
    case kRegCpuMboxHi:
        out_value = cpu_mbox_hi_;
        return true;
    case kRegCpuMboxLo:
        out_value = cpu_mbox_lo_;
        if ((cpu_mbox_hi_ & kMboxStatusBit) != 0) {
            // A low read consumes the mail, but does not acknowledge the CSR.
            cpu_mbox_hi_ &= static_cast<uint16_t>(~kMboxStatusBit);
            ServiceMailbox();
        }
        return true;
    case kRegCsr:
        out_value = csr_;
        return true;
    case kRegArSize:
        out_value = ar_size_;
        return true;
    case kRegArMode:
        out_value = ar_mode_;
        return true;
    case kRegArRefresh:
        out_value = ar_refresh_;
        return true;
    case kRegArDmaMmAddrHi:
        out_value = static_cast<uint16_t>(ar_dma_mmaddr_ >> 16);
        return true;
    case kRegArDmaMmAddrLo:
        out_value = static_cast<uint16_t>(ar_dma_mmaddr_ & 0xFFFFu);
        return true;
    case kRegArDmaArAddrHi:
        out_value = static_cast<uint16_t>(ar_dma_araddr_ >> 16);
        return true;
    case kRegArDmaArAddrLo:
        out_value = static_cast<uint16_t>(ar_dma_araddr_ & 0xFFFFu);
        return true;
    case kRegArDmaCntHi:
        out_value = static_cast<uint16_t>(ar_dma_cnt_ >> 16);
        return true;
    case kRegArDmaCntLo:
        out_value = static_cast<uint16_t>(ar_dma_cnt_ & 0xFFFFu);
        return true;
    case kRegAiDmaStartHi:
        out_value = ai_dma_start_hi_;
        return true;
    case kRegAiDmaStartLo:
        out_value = ai_dma_start_lo_;
        return true;
    case kRegAiDmaCsr:
        out_value = ai_dma_csr_;
        return true;
    case kRegAiDmaBytesLeft:
        // The SDK exposes bytes by multiplying this block counter by 32.
        out_value = ai_dma_blocks_left_;
        return true;
    default:
        return false;
    }
}

bool DspController::Write16(uint32_t address, uint16_t value) noexcept {
    switch (NormalizeAddress(address)) {
    case kRegDspMboxHi:
        dsp_mbox_hi_ = static_cast<uint16_t>(value & ~kMboxStatusBit);
        return true;
    case kRegDspMboxLo:
        dsp_mbox_lo_ = value;
        dsp_mbox_hi_ |= kMboxStatusBit;
        ServiceMailbox();
        return true;
    case kRegCsr: {
        const uint16_t remaining_irqs =
            static_cast<uint16_t>((csr_ & kCsrW1cBits) & ~(value & kCsrW1cBits));
        const bool is_reset_write = (value & (kCsrReset | kCsrRes)) != 0;
        csr_ = static_cast<uint16_t>(remaining_irqs | (value & kCsrWritableBits));
        if (is_reset_write) {
            // Reset abandons the current task and starts again when released.
            ResetMailbox();
            mail_state_ = MailState::Starting;
            csr_ &= static_cast<uint16_t>(~kCsrDspInt);
        } else {
            ServiceMailbox();
        }
        SyncInterrupt();
        return true;
    }
    case kRegArSize:
        ar_size_ = value;
        return true;
    case kRegArMode:
        ar_mode_ = value;
        return true;
    case kRegArRefresh:
        ar_refresh_ = value;
        return true;
    case kRegArDmaMmAddrHi:
        ar_dma_mmaddr_ = (ar_dma_mmaddr_ & 0x0000FFFFu) | (static_cast<uint32_t>(value) << 16);
        return true;
    case kRegArDmaMmAddrLo:
        ar_dma_mmaddr_ = (ar_dma_mmaddr_ & 0xFFFF0000u) | value;
        return true;
    case kRegArDmaArAddrHi:
        ar_dma_araddr_ = (ar_dma_araddr_ & 0x0000FFFFu) | (static_cast<uint32_t>(value) << 16);
        return true;
    case kRegArDmaArAddrLo:
        ar_dma_araddr_ = (ar_dma_araddr_ & 0xFFFF0000u) | value;
        return true;
    case kRegArDmaCntHi:
        ar_dma_cnt_ = (ar_dma_cnt_ & 0x0000FFFFu) | (static_cast<uint32_t>(value) << 16);
        return true;
    case kRegArDmaCntLo:
        ar_dma_cnt_ = (ar_dma_cnt_ & 0xFFFF0000u) | value;
        if (mail_state_ == MailState::Starting && (csr_ & kCsrHalt) != 0 &&
            ar_dma_mmaddr_ == 0x01000000u && ar_dma_araddr_ == 0u && ar_dma_cnt_ == 32u) {
            os_boot_aram_dma_ = true;
        }
        csr_ |= kCsrArInt;
        SyncInterrupt();
        return true;
    case kRegAiDmaStartHi:
        ai_dma_start_hi_ = static_cast<uint16_t>(value & (kDmaPhysicalAddressMask >> 16));
        return true;
    case kRegAiDmaStartLo:
        ai_dma_start_lo_ = static_cast<uint16_t>(value & kDmaPhysicalAddressMask);
        return true;
    case kRegAiDmaCsr:
        ai_dma_csr_ = value;
        if ((value & kAiDmaPlay) == 0) {
            ai_dma_blocks_left_ = 0;
            ai_dma_phase_ns_ = 0;
        } else if (ai_dma_blocks_left_ == 0) {
            ReloadAudioDma();
        }
        return true;
    default:
        return false;
    }
}

bool DspController::Read32(uint32_t address, uint32_t& out_value) noexcept {
    if ((address & 3u) != 0) {
        return false;
    }
    uint16_t hi = 0;
    uint16_t lo = 0;
    if (!Read16(address, hi) || !Read16(address + 2u, lo)) {
        return false;
    }
    out_value = (static_cast<uint32_t>(hi) << 16) | lo;
    return true;
}

bool DspController::Write32(uint32_t address, uint32_t value) noexcept {
    if ((address & 3u) != 0) {
        return false;
    }
    const uint16_t hi = static_cast<uint16_t>(value >> 16);
    const uint16_t lo = static_cast<uint16_t>(value & 0xFFFFu);
    return Write16(address, hi) && Write16(address + 2u, lo);
}

void DspController::RaiseInterrupt(uint16_t flags) noexcept {
    csr_ |= (flags & kCsrW1cBits);
    SyncInterrupt();
}

void DspController::SyncInterrupt() noexcept {
    const uint16_t pending =
        static_cast<uint16_t>(csr_ & (csr_ >> 1) & kCsrW1cBits);
    pi_.SetInterrupt(ProcessorInterface::kIntDsp, pending != 0);
}

} // namespace sportscompiled::hw
