# Status

## 2026-12-02

Repository created as **SportsCompiled**. Upstream candidates and reference revisions are pinned. The first target is Wii Sports USA Revision 1 (`RSPE01_01`).

Verified `sys/main.dol` from a local dump against the `ogws` checksum. The pinned WiiCompiled CLI built without changes on .NET 10. The strict entry-point-only translation emitted 2,224 functions; adding the revision's `ogws` symbols raised that to 14,161. The translator emitted a runtime configuration, a data initializer, and a 72-shard CMake graph without Mario Kart Wii runtime hooks.

The [native startup probe](docs/startup-probe.md) calls the translated `__start` on Linux x86-64. With aliased MEM1/MEM2 backing, [Wii boot state](runtime/hw/wii_boot_state.h), [the Processor Interface](runtime/hw/processor_interface.h), [interrupt controllers](runtime/hw/interrupt_controllers.h), [EXI/SRAM](runtime/hw/exi_controller.h), and [SI](runtime/hw/si_controller.h) implemented and unit-tested, `OSInit` now completes `__OSInterruptInit`, `__OSContextInit`, `__OSCacheInit`, `EXIInit`, `SIInit`, `__OSInitSram`, and `__OSThreadInit`, stopping at the unlinked `__OSInitAudioSystem` call (`0x800EDE5C`). This is a headless checkpoint, not a playable build.

The dump stays outside this repository; game-derived C++ and data stay in ignored `work/`.

Smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU) waits until the core port is in place.

Next step: implement minimal DSP/audio, memory protection, and Starlet IPC support to advance `OSInit` toward `main`.
