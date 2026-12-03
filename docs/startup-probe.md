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
`0x80006124`, runs through `__OSInterruptInit` (`0x800F1930`),
`__OSContextInit` (`0x800EEF60`), and `__OSCacheInit` (`0x800EE5E8`), and
stops at the unlinked `EXIInit` call (`0x800D8C44`) from `OSInit`
(`0x800EC818`).

The probe wires [the Processor Interface](../runtime/hw/processor_interface.h)
(`0xCC003000` cause, `0xCC003004` mask, `0xCC003024` reset code) and
[the startup interrupt-controller registers](../runtime/hw/interrupt_controllers.h)
(Hollywood PPC IRQ, MI, DSP, AI, and EXI CPR) into the checked MMIO slow
paths. Unimplemented MMIO registers and unlinked guest functions still fail
immediately rather than faking device responses. A timeout, earlier missing
function, or unrelated memory fault fails the check.

Run `python3 -m unittest discover -s tests` to run the C++ Processor Interface
and interrupt-controller unit tests alongside the Python converter tests.

## Next runtime goals

1. Implement minimal EXI/SI/boot-state support and link the remaining `OSInit`
   callees (`EXIInit`, `SIInit`, `__OSInitSram`, `__OSThreadInit`,
   `__OSInitAudioSystem`, etc.) to reach the translated game's `main`, reliably.
2. Bring up disc access, graphics, and audio far enough to reach the title
   screen. Phone-controller work comes after the core Wii Remote path works.
