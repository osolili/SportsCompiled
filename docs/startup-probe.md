# Native startup probe

The probe builds a small set of translated Wii Sports USA Revision 1
functions into a Linux executable. It uses the pinned WiiCompiled guest ABI
and PowerPC helpers, initializes MEM1 from the locally generated data, and
calls the game's translated `__start`. The default executable is headless:
it does not render graphics, output audio, or accept player input.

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

## Mount a local disc

The probe can mount the data partition extracted from your own USA Revision 1
dump using the pinned `dtk`. Set `DTK` to the verified tool and `DISC` to the
local image, then run from the repository root:

```sh
umask 077
"$DTK" disc extract --partition data "$DISC" work/rspe01_01/disc
timeout 15s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-frame
```

The mounted check exits successfully only after at least one disc read
has copied data into guest RAM and the translated `mainLoop` reaches the
end of its first iteration. It does not check for a visible frame. Omit
`--check-frame` to keep running to the next unsupported operation.

To verify the translated title scene, run:

```sh
timeout 20s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-title-scene
```

This exits successfully after both `RPSysScene::enter` and `RPSysScene::draw`
return for the same object with the USA Revision 1 title-scene vtable.
The probe logs its first read of the title music stream independently;
reading the BRSTM does not verify playback.

The probe checks the disc ID, revision, filesystem table, and extracted file
sizes. It installs the original FST in guest boot memory so the translated DVD
library can resolve filenames, and services `/dev/di` reads against the local
extract. Async read completions are delivered through the cooperative IOS
callback pump. Reads can cover the SDK's rounded file tail, including bytes
from an adjacent file. This is a read-only file view, not a general Wii drive
emulator: it does not mount an ISO/WBFS directly or serve arbitrary sectors.
Keep the extract and runtime logs in ignored `work/`.

## Render with Aurora

Configure the [pinned Aurora renderer](../runtime/renderer/README.md) to
build into `work/rspe01_01/renderer-build`, then use the same Clang and
standard library for the probe:

```sh
build=work/rspe01_01/renderer-build
bash scripts/build_startup_probe.sh --check --aurora-build "$build"
"$build/startup-probe" --disc-dir work/rspe01_01/disc --render
```

On Linux with Xvfb, the bounded integration check is:

```sh
SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy timeout 60s \
  xvfb-run -a -s '-screen 0 800x600x24 -nolisten tcp' \
  "$build/startup-probe" --disc-dir work/rspe01_01/disc --check-title-handoff
```

The normal XFB mode displays the retail title scene and its A+B prompt;
this was verified by X11 pixel capture under Xvfb. The bounded handoff
check requires title GX draws, a host present, and the same display-copy
XFB committed by guest VI with output enabled. That check does not inspect
pixels. The separate, disc-free renderer smoke verifies XFB pixel contents
using a two-frame fixture. `--preview-title` is a diagnostic that presents
the embedded framebuffer (EFB) at the VI handoff, bypassing display-copy
filtering and clear. Use `--render --audio` for live title audio, or
`--render --keyboard` for a desktop Wii Remote fixture.

## Use desktop controls

```sh
build=work/rspe01_01/renderer-build
"$build/startup-probe" --disc-dir work/rspe01_01/disc --render --keyboard
```

In the focused window, Enter sends A+B, Z or left-click sends A, X sends B,
and the arrows send the Wii Remote D-pad. The mouse emulates the sensor-bar
pointer in the rendered picture. Space or right-click sends a synthetic
accelerometer pulse and returns the remote to rest. Input goes through IOS
Bluetooth and the translated WPAD/KPAD. Desktop input was verified through
selecting Tennis and opening its player-selection screen. Run the menu path without
`--audio`; live SDL playback has been verified at the title, but a combined
audio and desktop-input run stalled on the Tennis transition.

On the first-run dialogs, choose **No** to creating a save and **Yes** to
continuing without one. The scripted check below goes farther than the
verified desktop path. The probe does not write a real Wii save or emulate
a Nunchuk or physical Wii Remote pairing.

## Play live title audio

```sh
build=work/rspe01_01/renderer-build
"$build/startup-probe" --disc-dir work/rspe01_01/disc --render --audio
```

The Aurora build sends guest AI DMA PCM to the default SDL playback device
once the title starts drawing. SDL converts from 32 kHz stereo PCM16 to the
device format as needed. The stream waits for 96 ms of PCM before playback
starts and caps its queue at 192 ms so latency cannot grow without bound.
Build SDL with a desktop audio backend (for example ALSA or PipeWire) to
hear speaker output. The probe logs the selected driver.

For a bounded check without speakers, use SDL's disk backend:

```sh
SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=disk \
  SDL_AUDIO_DISK_OUTPUT_FILE="$PWD/work/rspe01_01/native-probe/title-sdl.raw" \
  timeout 45s xvfb-run -a -s '-screen 0 800x600x24 -nolisten tcp' \
  "$build/startup-probe" --disc-dir work/rspe01_01/disc --check-title-playback
```

This requires SDL to consume at least two seconds of title PCM while Aurora
presents at least 30 title XFBs, with no dropped frames or observed empty
queues after the stream starts. The raw file contains the SDL device format
reported in the log (not necessarily 32 kHz) and can start with silence while
the game boots. Keep it in ignored `work/`.

## Check guest title audio without SDL

```sh
timeout 35s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc \
  --check-title-audio work/rspe01_01/native-probe/title-audio.wav
timeout 25s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-audio-dma
```

The [AX stereo mixer](../runtime/hw/ax_mixer.h) consumes retail AX command
lists, advances the voice cursors, and writes PCM into the guest AI DMA
buffer. The capture check requires reads from the title BRSTM, sustained
nonzero DMA output, and recurring AX lists and AID interrupts. It writes
two seconds of 32 kHz, stereo, 16-bit PCM after the first nonzero title
block. Both channels were independently matched against the local BRSTM.
Keep this game-derived WAV in ignored `work/`. The shorter `--check-audio-dma`
checks scheduling without writing a file. The mixer omits surround, aux
effects and other DSP features; these checks do not open a host audio device.

## Check scripted title-to-menu input

```sh
timeout 25s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-remote-buttons
timeout 30s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-sports-menu
timeout 30s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-player-select
```

The probe exposes one synthetic, pre-registered Wii Remote to IOS Bluetooth.
The translated game performs the WPAD setup and must read neutral, A+B press,
hold, and release on KPAD channel 0 after the title starts drawing. The
menu check then uses D-pad and A to decline the first-run save file and
confirm continuing without saving. It passes only after the retail sports
menu enters and draws for the same scene object. The player-select check
continues with Down, Up and A in the sports menu, then requires the retail
player-selection scene to enter and issue GX draws. The fixture uses
virtual NAND and does not verify physical input or pointing.

With the Aurora build, add `--render` after either menu check. This
requires the target scene's display copy to reach the enabled VI output
through the normal XFB path. Use a longer timeout on a software renderer.

## Check scripted Tennis setup and motion

```sh
timeout 30s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-tennis-scene
timeout 30s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-tennis-swing
```

Both checks drive one-player selection through IOS Bluetooth and retail
WPAD/KPAD. `--check-tennis-scene` requires the retail Tennis scene to enter
and issue GX draws. `--check-tennis-swing` additionally reads the retail
KPAD output in that scene and requires rest, a swing impulse, and a return
to rest on channel 0. The rendered check reached “Choose positions and
press A”; it does not start a match or check for a serve or hit. Append
`--render` with the Aurora build to require Tennis XFB presentation.
Allow up to 160 seconds on software Vulkan.

## What the regression check covers

The no-disc `--check` passes only if the probe enters `__start` at
`0x80006124`, completes all of `OSInit` (`0x800EC818`, including `IPCCltInit`,
`__OSInitSTM`, `SCInit`/`SCCheckStatus`, `__OSInitNet`, `DVDInit`,
`DVDInquiryAsync`, and `__OSStartPlayRecord`) and `__init_user` (`0x800F6F50`,
running all 119 global C++ static constructors), enters `main` (`0x80183EE4`),
completes framework initialization (including `VI`, `GX` / `CP` / `PE` /
`WGPipe`, Starlet Bluetooth `/dev/usb/oh1/57e/305` HCI init through `WUDInit` /
`WPADInit` / `KPADInit`, `AI` / `DSP` / `AX` init, `GXDrawDone`, and `EGG`
background task fibers), and reaches the `mainLoop` (`0x801838F8`) disc
handoff. Running without a disc stops at that handoff by design.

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
Unimplemented MMIO registers and unlinked guest functions stop the probe.
Unsupported IOS commands report an error. A timeout or unrelated memory fault
fails the relevant check.

Run `python3 -m unittest discover -s tests` to run the C++ hardware unit tests
alongside the Python converter tests.

## Next runtime goals

1. Verify interactive one-player Tennis setup and a serve or hit driven by
   Wii Remote motion in the guest game.
2. Add smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU)
   after core gameplay works.
