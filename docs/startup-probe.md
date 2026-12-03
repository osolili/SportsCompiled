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
`0x80006124`, completes `__OSInterruptInit` (`0x800F1930`),
`__OSContextInit` (`0x800EEF60`), `__OSCacheInit` (`0x800EE5E8`),
`EXIInit` (`0x800D8C44`), `SIInit` (`0x80140C34`), `__OSInitSram`
(`0x800F347C`), `__OSThreadInit` (`0x800F3EC4`), `__OSInitAudioSystem`
(`0x800EDE5C`), `__OSInitMemoryProtection` (`0x800F2A94`), `ReportOSInfo`
(`0x800EC588`), `ClearArena` (`0x800EC18C`), and `ClearMEM2Arena`
(`0x800EC368`), and stops at the unlinked `IPCCltInit` call (`0x800E4438`)
from `OSInit` (`0x800EC818`).

The probe maps aliased MEM1 (`0x00000000`/`0x80000000`/`0xC0000000`, 24 MiB)
and retail MEM2 (`0x10000000`/`0x90000000`/`0xD0000000`, 64 MiB), seeds
[Wii boot state](../runtime/hw/wii_boot_state.h) in low MEM1, and wires
[the Processor Interface](../runtime/hw/processor_interface.h) (`0xCC003000`,
`0xCC003004`, `0xCC003024`),
[the startup interrupt controllers](../runtime/hw/interrupt_controllers.h)
(including Hollywood audio-clock registers `0xCD800180`/`0xCD8001CC`/`0xCD8001D0`),
[the DSP controller](../runtime/hw/dsp_controller.h) (`0xCC005000`..`0xCC00502B`),
[the MI controller](../runtime/hw/mi_controller.h) (`0xCC004000`..`0xCC00402F`),
[the EXI controller and internal SRAM](../runtime/hw/exi_controller.h) (with
[EXI guest-ABI handlers](../runtime/hle/exi_hle.h)),
[the SI controller](../runtime/hw/si_controller.h), and `VI_VICLK`
(`0xCC00206C`). Unimplemented MMIO registers and unlinked guest functions
still fail immediately rather than faking device responses. A timeout, earlier
missing function, or unrelated memory fault fails the check.

Run `python3 -m unittest discover -s tests` to run the C++ hardware unit tests
alongside the Python converter tests.

## Next runtime goals

1. Implement Starlet IPC, STM, SC (`SYSCONF`), NWC24/RTC, and DVD init support
   on the remaining `OSInit` path (`IPCCltInit`, `__OSInitSTM`, `SCInit`,
   `__OSInitNet`, `DVDInit`, `__init_user`) to reach the translated game's
   `main`, reliably.
2. Bring up disc access, graphics, and audio far enough to reach the title
   screen. Phone-controller work comes after the core Wii Remote path works.
