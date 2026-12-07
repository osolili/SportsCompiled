# Native startup probe

The probe builds a small set of translated Wii Sports USA Revision 1
functions into a Linux executable. It uses the pinned WiiCompiled guest ABI
and PowerPC helpers, initializes MEM1 from the locally generated data, and
calls the game's translated `__start`. The default executable is headless:
it does not render graphics, output audio, or accept player input.

## Run the checkpoint

Complete the [translation and data initializer steps](port-plan.md) first.
For Raspberry Pi 4, use the [ARM64 instructions](raspberry-pi-4.md).
For the desktop headless build, use a Linux x86-64-v3 host
with Clang, a C++20 standard library, and a linker. Tested with Clang 21
and libstdc++ 15.

```sh
bash scripts/build_startup_probe.sh --check
```

Pass `--all-functions` to compile and link all `14,161` translated functions
via generated unity shards (`work/rspe01_01/native-probe/unity_shards/`) while
keeping `InvokeDirectCpu` HLE hooks intact.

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
filtering and clear. Use `--render --audio` for live audio, `--render --keyboard` for desktop
Wii Remote controls, repeatable `--render --wiimote [auto|/dev/hidrawX|MAC]` for
real Linux Bluetooth Wii Remotes (`RVL-CNT-01` / `RVL-CNT-01-TR`), or repeatable
`--render --dsu [HOST[:PORT][/SLOT]]` (with optional `--dsu-gyro`) for 1P–4P LAN
Cemuhook DSU controllers. Interactive `--render` frames are paced to `59.94 Hz`
(`16.683 ms` NTSC) so fast `120 Hz`+ monitors stay at 1.0x speed.

## Use real Wii Remotes, desktop, and phone (DSU) controls

[Linux Bluetooth dependencies, pairing and the standalone controller check](wii-remotes-linux.md) cover Ubuntu and Raspberry Pi OS.

```sh
build=work/rspe01_01/renderer-build
"$build/startup-probe" --disc-dir work/rspe01_01/disc --render --audio --wiimote --wiimote --nand-dir work/rspe01_01/nand
"$build/startup-probe" --disc-dir work/rspe01_01/disc --render --keyboard --nand-dir work/rspe01_01/nand
"$build/startup-probe" --disc-dir work/rspe01_01/disc --render --audio \
  --dsu 192.168.1.50:26760/1 --dsu-gyro --nand-dir work/rspe01_01/nand
```

With repeatable `--wiimote [SPEC]` (defaults to `auto`, up to 4 remotes; supports
`/dev/hidrawX` for OS-paired Nintendo `057E:0306` / `057E:0330` controllers or a
Bluetooth MAC `AA:BB:CC:DD:EE:FF` for direct BlueZ L2CAP in Sync / `1+2` mode),
the probe streams `100 Hz` buttons, 8-bit XYZ accelerometer bytes, and Extended
12-byte sensor-bar IR blobs directly into `BtHciDevice`. Physical Wii Remote
pairing still needs a hardware test. If a setup write fails, the probe reports
the player, target, and failed report. Auto discovery retries on its next scan.
`test_wiimote_linux` and `test_bt_remote_fixture` cover report decoding, setup
write failures, and `100 Hz` queueing.

In the focused desktop window (`--keyboard`), Enter sends A+B, Z or left-click
sends A, X sends B, and the arrows send the Wii Remote D-pad. The mouse emulates
the sensor-bar pointer in the rendered picture (and acts as pointer backup for
player 1 when `--wiimote` sees no IR bar). On the Tennis court, Space or
right-click sends a synthetic accelerometer sweep and returns the remote to rest.
With repeatable `--dsu [HOST[:PORT][/SLOT]]` (up to 4 remotes; defaults to
`127.0.0.1:26760/0`), the probe polls Cemuhook DSU (`v1001`) UDP servers such
as `WiiMoteDSU` or iOS `DSU Controller`, mapping Cross/Square/Triangle/Circle to
`A`/`B`/`1`/`2`, Share/Options/PS to `-`/`+`/Home, D-pad, touchpad or Right Stick
to sensor-bar pointer coordinates, and converting DS4-frame IMU accelerometer G
values `(ax, az, -ay)` to Wii Remote HID bytes (player 1 can be combined with
`--keyboard`). Pass `--dsu-gyro` to integrate DSU pitch/yaw gyro degrees/s into
virtual IR cursor coordinates without wall-clamp drift (`L3`/`R3`, `1+2`, `-++`,
or hold/double-tap `-` recenters). Live testing with an iPhone on LAN (`slot 1`)
verified Title `A+B`, real `RPSports.dat` save creation, Sports Menu, Player
Select, and Tennis with speaker audio; note iOS Wi-Fi DSU packet bursts
(`~35 Hz`) are less responsive for fast swings than real Wii Remotes.

On the first-run dialogs, choose **No** to creating a save and **Yes** to
continuing without one—or pass `--nand-dir PATH` (such as
`work/rspe01_01/nand`) to persist `/title/00010000/52535045/data/`
(`RPSports.dat` and `banner.bin`) across boots. Up to four paired Wii Remotes
are supported; the probe does not yet emulate a Nunchuk extension.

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
hear speaker output. The probe logs the selected driver, and in interactive
`--render --audio` mode falls back cleanly to muted playback if no playback
device opens.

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

## Check a scripted Tennis match, serve, point, and game

```sh
timeout 45s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-tennis-match
timeout 45s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-tennis-serve
timeout 60s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-tennis-point
timeout 90s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-tennis-game
```

These checks point at **Single Game** and press A using the synthetic Wii
Remote. The match check requires the retail game to reach on-court play.
The serve check then presses A to toss the ball, releases A, and sends a
rotating accelerometer sweep. It requires the retail motion classifier
to request a human serve action and the retail collision code to register
contact between that player's racket and the tossed ball. A toss or a
KPAD motion sample alone does not pass. The point check continues after
serve contact through the rally until the retail game returns to court
play with a non-zero point score. The full-game check re-serves on
subsequent points until the Single Game concludes (`games 3-0`) and enters
the post-match results phase (`phase 12`).

Append `--render` (optionally with `--audio`) with the Aurora build to
also require presentation of the on-court, post-serve, post-point, or
results XFBs. Allow up to 240 seconds on software Vulkan. With
`SDL_AUDIODRIVER=disk`, `--check-tennis-game --render --audio` also
verifies continuous non-silent SDL audio streaming through the full match.

## Check Baseball, Bowling, and Golf entry (`--all-functions`)

```sh
bash scripts/build_startup_probe.sh --all-functions
probe=work/rspe01_01/native-probe/startup-probe
disc=work/rspe01_01/disc
timeout 45s "$probe" --disc-dir "$disc" --check-baseball-scene
timeout 45s "$probe" --disc-dir "$disc" --check-bowling-scene
timeout 45s "$probe" --disc-dir "$disc" --check-golf-scene
```

The scene checks select the sport, complete one-player setup and verify GX draws.
Golf continues through Course Select to the tee.

## Check a Bowling roll

The headless check uses the all-functions build and a local disc extract.

```sh
timeout 90s work/rspe01_01/native-probe/startup-probe \
  --disc-dir work/rspe01_01/disc --check-bowling-roll
```

The check holds B, swings, and releases B through the emulated Wii Remote. It reads
player one’s first roll from the retail scorecard and requires at least one pin down.

With a configured Aurora build, run the same check with presentation enabled.
It exits after Aurora presents a Bowling frame following the score.

```sh
bash scripts/build_startup_probe.sh --all-functions --aurora-build work/rspe01_01/renderer-build
work/rspe01_01/renderer-build/startup-probe --disc-dir work/rspe01_01/disc \
  --check-bowling-roll --render
```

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

See the [current milestones](../STATUS.md#next-goals) for hardware validation and platform work.
