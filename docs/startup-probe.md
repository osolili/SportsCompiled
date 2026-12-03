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
`0x80006124` and stops at the `0xCC003004` write from `__OSInterruptInit`
(`0x800F1930`). The address is the Processor Interface interrupt-mask
register; see [Dolphin's register definitions](https://github.com/dolphin-emu/dolphin/blob/44f6a703cbf2c49cbb31264126afc28a0debd827/Source/Core/Core/HW/ProcessorInterface.h)
and [handler](https://github.com/dolphin-emu/dolphin/blob/44f6a703cbf2c49cbb31264126afc28a0debd827/Source/Core/Core/HW/ProcessorInterface.cpp).
This is the first unimplemented device access observed with the probe's
minimal boot state. The probe does not fake a device response. A timeout,
earlier missing function, or unrelated memory fault fails the check.

## Next runtime goals

1. Implement only the Processor Interface behavior needed by startup,
   with tests for mask writes and pending-interrupt behavior. Re-run the
   real DOL and verify execution progresses past `__OSInterruptInit`.
2. Fill in the Wii boot state and remaining OS services on that path.
   The next target is reaching the translated game's `main`, reliably.
3. Bring up disc access, graphics, and audio far enough to reach the title
   screen. Phone-controller work comes after the core Wii Remote path works.
