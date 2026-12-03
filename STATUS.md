# Status

## 2026-12-03

The [native startup probe](docs/startup-probe.md) now clears `OSInit`, `__init_user`, and `main` (`0x80183EE4`) framework and system initialization (`RPSysSystem` / `EGG` setup, `VI`, `GX` / `CP` / `PE` / `WGPipe`, Bluetooth `/dev/usb/oh1/57e/305` `WUDInit` / `WPADInit` / `KPADInit`, `AIInit` / `DSPInit` / `AXInit`, `GXDrawDone` `PE_FINISH` IRQ handling, and `EGG::TaskThread` cooperative fiber scheduling), reaching the unlinked `mainLoop` boundary (`0x801838F8`). This remains a headless checkpoint, not a playable build.

Next step: link `mainLoop` (`0x801838F8`) and bring up disc asset streaming, rendered frame output, and controller/audio loops toward reaching the title screen.

## 2026-12-02

Repository created as **SportsCompiled**. Upstream candidates and reference revisions are pinned. The first target is Wii Sports USA Revision 1 (`RSPE01_01`).

Verified `sys/main.dol` from a local dump against the `ogws` checksum. The pinned WiiCompiled CLI built without changes on .NET 10. The strict entry-point-only translation emitted 2,224 functions; adding the revision's `ogws` symbols raised that to 14,161. The translator emitted a runtime configuration, a data initializer, and a 72-shard CMake graph without Mario Kart Wii runtime hooks.

The [native startup probe](docs/startup-probe.md) calls the translated `__start` on Linux x86-64. With aliased MEM1/MEM2 backing, [Wii boot state](runtime/hw/wii_boot_state.h), [the Processor Interface](runtime/hw/processor_interface.h), [interrupt controllers](runtime/hw/interrupt_controllers.h), [DSP](runtime/hw/dsp_controller.h), [MI](runtime/hw/mi_controller.h), [EXI/SRAM](runtime/hw/exi_controller.h), [SI](runtime/hw/si_controller.h), and [Starlet / IOS kernel HLE](runtime/hle/ios_kernel.h) implemented and unit-tested, `__start` (`0x80006124`) now completes all of `OSInit` (`IPCCltInit`, `__OSInitSTM`, `SCInit`, `SCCheckStatus`, `__OSInitNet`, `DVDInit`, `DVDInquiryAsync`, `__OSStartPlayRecord`) and `__init_user` (executing all 119 global C++ constructors), reaching the translated game's `main` (`0x80183EE4`). This is a headless checkpoint, not a playable build.

The dump stays outside this repository; game-derived C++ and data stay in ignored `work/`.

Smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU) waits until the core port is in place.

Next step: link `main` (`0x80183EE4`) and bring up disc access, graphics (VI/GX), and audio subsystems toward reaching the title screen.
