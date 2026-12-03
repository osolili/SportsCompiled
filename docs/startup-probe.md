# Native startup probe

The probe builds a small set of translated Wii Sports USA Revision 1
functions into a Linux executable. It uses the pinned WiiCompiled guest ABI
and PowerPC helpers, initializes MEM1 from the locally generated data, and
calls the game's translated `__start`. It has no graphics, audio, or
controller support and is not a playable build.

## Run the checkpoint

Complete the [translation and data initializer steps](port-plan.md) first.
The CMake graph is not needed for this probe. Use a Linux x86-64-v3 host
with Clang, a C++20 standard library, and a linker. Tested with Clang 21
and libstdc++ 15.

```sh
bash scripts/build_startup_probe.sh --check
```

Set `CXX` if Clang is not available as `clang++`. For a relocatable Clang
installation, `GCC_INSTALL_DIR` can point at the GCC directory that contains
the libstdc++ toolchain files. The executable, its logs, and its temporary
files stay in `work/rspe01_01/native-probe/`.

The regression check passes only if the probe enters `__start` at
`0x80006124`, completes all of `OSInit` (`0x800EC818`, including `IPCCltInit`,
`__OSInitSTM`, `SCInit`/`SCCheckStatus`, `__OSInitNet`, `DVDInit`,
`DVDInquiryAsync`, and `__OSStartPlayRecord`) and `__init_user` (`0x800F6F50`,
running all 119 global C++ static constructors), enters `main` (`0x80183EE4`),
completes framework initialization (including `VI`, `GX` / `CP` / `PE` /
`WGPipe`, Starlet Bluetooth `/dev/usb/oh1/57e/305` HCI init through `WUDInit` /
`WPADInit` / `KPADInit`, `AI` / `DSP` / `AX` init, `GXDrawDone`, and `EGG`
background task fibers), and reaches the unlinked `mainLoop` entry point
(`0x801838F8`) from `main` (`0x80183EE4`).

The probe maps aliased MEM1 (`0x00000000`/`0x80000000`/`0xC0000000`, 24 MiB)
and retail MEM2 (`0x10000000`/`0x90000000`/`0xD0000000`, 64 MiB), seeds
[Wii boot state](../runtime/hw/wii_boot_state.h) in low MEM1, and wires
[the Processor Interface](../runtime/hw/processor_interface.h) (`0xCC003000`,
`0xCC003004`, `0xCC003024`),
[the startup interrupt controllers](../runtime/hw/interrupt_controllers.h)
(including Hollywood audio-clock registers `0xCD800180`/`0xCD8001CC`/`0xCD8001D0`
and IPC mailbox/control registers `0xCD000000`..`0xCD00000F`),
[the Audio Interface](../runtime/hw/audio_interface.h) (`0xCD006C00`..`0xCD006C3F`),
[the DSP controller](../runtime/hw/dsp_controller.h) (`0xCC005000`..`0xCC00503F`),
[the MI controller](../runtime/hw/mi_controller.h) (`0xCC004000`..`0xCC00402F`),
[the EXI controller and internal SRAM](../runtime/hw/exi_controller.h) (with
[EXI guest-ABI handlers](../runtime/hle/exi_hle.h)),
[the SI controller](../runtime/hw/si_controller.h),
[the Video Interface](../runtime/hw/video_interface.h) (`0xCC002000`..`0xCC0020FF`,
with [VI retrace HLE](../runtime/hle/vi_hle.h)),
[the GX CP/PE interface and WGPipe](../runtime/hw/gx_interface.h),
[Starlet / IOS kernel HLE](../runtime/hle/ios_kernel.h) (with
[IOS guest-ABI handlers](../runtime/hle/ios_hle.h) and
[Bluetooth OH1 HCI device](../runtime/hle/bt_hci_device.h)),
[OSAlarm cooperators](../runtime/hle/os_alarm_hle.h), and
[OSThread fiber switching](../runtime/hle/os_thread_hle.h).
Unimplemented MMIO registers, unsupported IOS commands, and
unlinked guest functions still fail immediately rather than faking device
responses. A timeout, earlier missing function, or unrelated memory fault fails
the check.

Run `python3 -m unittest discover -s tests` to run the C++ hardware unit tests
alongside the Python converter tests.

## Next runtime goals

1. Link `mainLoop` (`0x801838F8`) and bring up disc reads, graphics presentation,
   and audio/controller loops far enough to reach the title screen.
2. Add smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU)
   after the core Wii Remote input path works.
