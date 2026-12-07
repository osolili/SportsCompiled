# Status

## 2026-12-06

The ARM64 headless executable completed a one-player Tennis Single Game and reached results (phase 12) on QEMU’s Pi 4 Model B running 64-bit Raspberry Pi OS Lite. The packaged graphical executable also presented the Tennis results screen at 640 × 480 and exited successfully under Cortex-A72 user emulation with Mesa Venus forwarding to the development GPU. An in-match capture contained non-silent stereo PCM. The 987 observed on-court frame intervals had a median of 218.3 ms and a 95th percentile of 579.9 ms in this emulated configuration. Physical Pi 4 frame times, HDMI audio, Bluetooth pairing and sensor-bar tracking still need hardware. The transfer build also scored a seven-pin Bowling roll, entered Baseball and drew the Golf course in ARM64 user emulation.

The [Linux controller setup](docs/wii-remotes-linux.md) includes an optional BlueZ setup helper, a udev rule for the two Nintendo Bluetooth product IDs, and a standalone `--check-wiimote` command. On the Pi OS guest, virtual RVL-CNT-01 and RVL-CNT-01-TR devices received extended IR setup and continuous-report commands through the real `hid-wiimote` kernel driver. Both reported A+B, two IR dots and changing acceleration. Both hidraw nodes matched the active-seat permission rule. Running the setup helper twice on the Pi OS guest left the BlueZ service enabled and active. A separate run with no IR dots failed the check while still detecting buttons and motion.

The interactive path now queues motion while the remote points away from the bar. Desktop sessions launched with one and two `--wiimote` arguments reached Single Game results with synthetic HID button, pointer and swing reports through the normal controller backend. The two-player run selected separate guest Miis and registered the second remote at the A+B confirmation screen. The rendered Tennis checkpoint also reports on-court median and 95th-percentile frame intervals for the physical Pi test.

## 2026-12-05

The [Raspberry Pi 4 ARM64 build](docs/raspberry-pi-4.md) scored seven pins
in headless Bowling on QEMU's Pi 4 Model B with Raspberry Pi OS Lite 64-bit
(Trixie, kernel `6.18.65+rpt-rpi-v8`, 4 KiB pages). A separate headless
Cortex-A72 user-mode run scored nine. The ARM64 graphical build scored seven
at 640 × 480, presented the lane after scoring, and produced non-silent stereo
audio through SDL's disk driver. That run used Mesa Venus and the development
PC's GPU. Physical Pi frame times and speaker output still require hardware.

The [Bowling roll check](docs/startup-probe.md#check-a-bowling-roll) now plays
the first delivery through to scoring with a scripted Wii Remote. The retail
scorecard recorded nine and six pins in two headless runs and seven pins in
the Aurora run. Aurora also presented the lane after scoring. A separate
gutter-ball run confirmed that the check fails when all ten pins stay up.

The Linux Wii Remote backend now closes the connection if a setup write
fails and identifies the player, device, and report in the error message.
A simulated device write failure exercised the normal launcher path.
Physical pairing still needs a hardware test.

## 2026-12-04

[BtHciDevice](runtime/hle/bt_hci_device.h) and [IosKernel](runtime/hle/ios_kernel.h)
now support up to four paired Wii Remotes (`kMaxRemotes = 4`, sequential pairing
handshakes on handles `0x000B`–`0x000E`, per-slot `BT.DINF`, raw 12-byte
Extended IR dots via `SetRemoteRawIr`, and queued `100 Hz` sample replay via
`PushRemoteInputSample`).

The desktop Aurora runner ([probe.cpp](runtime/startup_probe/probe.cpp)) now:
- Paces presented interactive frames to NTSC `59.94 Hz` (`16.683 ms`, verified by
  `--check-title-playback` at `120` title presents / `64644` audio frames with
  `0` dropped and `0` empty periods), preventing `2x` double-speed execution on
  `120 Hz`+ gaming monitors.
- Supports repeatable `--wiimote [auto|/dev/hidrawX|MAC]`
  ([wiimote_linux.h](runtime/startup_probe/wiimote_linux.h)) for real Wii
  Remotes (`057E:0306`) and Wii Remote Plus (`057E:0330`) via Linux `hidraw` or
  BlueZ L2CAP (`PSM 0x11`/`0x13`), verified by unit tests (`test_wiimote_linux`,
  `test_bt_remote_fixture`; physical Wii Remote pairing not yet tested).
- Supports repeatable `--dsu [HOST[:PORT][/SLOT]]` + `--dsu-gyro` with live-tested
  iOS `DSU Controller` fixes: DS4 `Square/Cross/Circle/Triangle` bitmasks,
  DS4-to-Wii accel transform `(ax, az, -ay)` so flat face-up keeps `KPAD` cursor
  visible, unclamped off-screen virtual gyro angle tracking, single-finger hold
  or double-tap `-` (plus `1+2` / `-++` / `L3`/`R3`) recenter, and burst
  swing-peak preservation. Live test with an iPhone on Wi-Fi (`192.168.1.174:26760/1`)
  created `RPSports.dat` and entered Sports Menu, Player Select, and Tennis
  with live speaker audio; physical iOS DSU Wi-Fi throttling (`~35 Hz` bursts)
  still drops fast swings compared to native `100 Hz` Wii Remotes.

## 2026-12-03

`--check-tennis-match` selects **Single Game** with the scripted Wii Remote
and reaches on-court play. `--check-tennis-serve` tosses with A, releases it,
then verifies a motion-classified human swing made racket/ball contact.
`--check-tennis-point` continues from serve contact through the rally until
the retail game awards a point (`0-1`) and returns to court play.
`--check-tennis-game` re-serves between points until the retail game finishes
a Single Game (`3-0`, `0-4`) and enters the results phase (`phase 12`).
All four checks passed headless and with Aurora presentation (`--render --audio`).
With `SDL_AUDIODRIVER=disk`, `--check-tennis-game --render --audio` also
confirmed non-silent stereo PCM streaming through the full Tennis match to
results. Patching Aurora's viewport bias from `340.0f` to `342.0f` resolved the
court's top-left rectangular rendering artifact, and deduplicating per-slot
`GX_AURORA_LOAD_ARRAYBASE` packets in the Aurora bridge prevented the 128 MiB
staging overflow. Physical speaker output during gameplay is not yet tested.

A non-blocking Cemuhook DSU (`v1001`) UDP receiver (`--dsu [HOST[:PORT]]`,
default `127.0.0.1:26760`, slot `0`) now feeds Wii Remote buttons, pointer
(touchpad or Right Stick), and accelerometer bytes into IOS Bluetooth for LAN
phone apps such as `WiiMoteDSU`. Unit and loopback UDP tests verify packet
decoding and probe handshake; physical phone Wi-Fi pairing on LAN and
multi-device play remain unverified on this workstation.

With `--all-functions` (`scripts/build_startup_probe.sh --all-functions`,
building all `14,161` functions via 72 unity shards while keeping
`InvokeDirectCpu` HLE hooks active) and two unsplit trailing `blr` stubs
registered (`0x80269610`, `0x802DBC10`), all four core sports — Tennis
(`--check-tennis-game`), Baseball (`--check-baseball-scene`), Bowling
(`--check-bowling-scene`), and Golf through Course Select onto the course
(`--check-golf-scene`) — now enter and present cleanly both headless and
under Aurora (`--render`).

[IosKernel](runtime/hle/ios_kernel.h) also now implements `/dev/fs` file
creation, read/write/seek, directory enumeration, rename, and deletion, with
host-directory save persistence via `--nand-dir PATH`. A two-boot `--render
--dsu --nand-dir` check verified Wii Sports writing retail `RPSports.dat`
(`131072` bytes) and `banner.bin` (`29344` bytes) on boot 1 and loading the
saved file straight past the title `A+B` prompt into the sports menu on
boot 2.

## Next goals

1. Test real Wii Remote / Wii Remote Plus (`--wiimote`) + USB IR sensor bar
   across 1P–2P Tennis, Baseball, Bowling, and Golf on desktop Linux.
2. Measure Raspberry Pi 4 Vulkan presentation and frame pacing on physical
   hardware, starting with Tennis and Bowling at 640 × 480.
3. Add clean ALSA/PipeWire detection hints so fresh Aurora CMake builds without
   `-dev` packages enable desktop audio out of the box.
4. Continue lifting / optimizing hot gameplay paths and optionally add Nunchuk
   extension reporting in IOS Bluetooth HLE if Boxing is pursued later.

The static probe's `--check-tennis-scene` drives a synthetic Wii Remote
through one-player selection and reaches the retail Tennis scene.
`--check-tennis-swing` verifies that retail KPAD reads rest, a synthetic
accelerometer impulse, and a return to rest. With Aurora, the check also
presented the court's “Choose positions and press A” screen. Space or
right-click sends the on-court sweep in desktop mode.

The [native startup probe](docs/startup-probe.md) can mount a local USA Revision 1 data partition, load real disc data through `/dev/di`, and complete the first iteration of translated `mainLoop` (`0x801838F8`). The no-disc check still verifies startup through `OSInit`, `__init_user`, and `main`'s framework initialization before stopping at the disc handoff.

With a disc mounted, `--check-title-scene` verifies that the retail title scene's translated enter and draw return for the same object. The game also reads its title music stream. GX records display lists into guest RAM and decodes complete packets on replay.

The [optional Aurora build](runtime/renderer/README.md) shows the real title artwork and A+B prompt through GX display copy and guest VI (`--render`), verified by X11 pixel capture under Xvfb. Wii Sports copies the EFB at the start of the next guest frame; preserving EFB contents across host frames fixes the black XFB. A two-frame synthetic pixel test covers this behavior without a disc.

`--check-title-audio WAV` captures two seconds of 32 kHz stereo title music from guest AX output through AI DMA. Both channels matched the local disc's BRSTM samples after alignment. `--check-audio-dma` remains the short timing check for recurring AX lists and AID interrupts. The mixer is a dry stereo implementation.

The Aurora build now plays live title audio through SDL with `--render --audio`. The bounded playback check passed with the SDL disk driver and the default ALSA route to PipeWire's virtual sink. The disk output matched the independently verified guest DMA capture after resampling. Physical speaker output was not tested.

`--check-remote-buttons` pairs one scripted Wii Remote through IOS Bluetooth and verifies neutral, A+B press, hold and release in retail WPAD/KPAD. `--check-sports-menu` navigates both first-run save prompts with D-pad and A, then verifies that the retail sports menu enters and draws. With `--render`, it also verifies the menu's GX display copy reaches the guest-selected XFB. This uses a virtual NAND and does not verify real save files, physical input or gameplay.

`--render --keyboard` now accepts desktop keyboard and mouse input through the same guest Wii Remote path. X11 input and pixel captures verified the D-pad highlight, pointing, one-player Tennis setup, Single Game start, `Z` toss, `Space` serve swing, and a completed point (`2nd Bounce`) with `--render --audio --keyboard` (`SDL_AUDIODRIVER=dummy`). `--check-player-select` repeats the menu-to-player-selection transition headless or through the normal VI handoff. Live audio is verified at the title with SDL's disk driver and ALSA; speaker output during Tennis is not yet tested.

## 2026-12-02

Repository created as **SportsCompiled**. Upstream candidates and reference revisions are pinned. The first target is Wii Sports USA Revision 1 (`RSPE01_01`).

Verified `sys/main.dol` from a local dump against the `ogws` checksum. The pinned WiiCompiled CLI built without changes on .NET 10. The strict entry-point-only translation emitted 2,224 functions; adding the revision's `ogws` symbols raised that to 14,161. The translator emitted a runtime configuration, a data initializer, and a 72-shard CMake graph without Mario Kart Wii runtime hooks.

The [native startup probe](docs/startup-probe.md) calls the translated `__start` on Linux x86-64. With aliased MEM1/MEM2 backing, [Wii boot state](runtime/hw/wii_boot_state.h), [the Processor Interface](runtime/hw/processor_interface.h), [interrupt controllers](runtime/hw/interrupt_controllers.h), [DSP](runtime/hw/dsp_controller.h), [MI](runtime/hw/mi_controller.h), [EXI/SRAM](runtime/hw/exi_controller.h), [SI](runtime/hw/si_controller.h), and [Starlet / IOS kernel HLE](runtime/hle/ios_kernel.h) implemented and unit-tested, `__start` (`0x80006124`) now completes all of `OSInit` (`IPCCltInit`, `__OSInitSTM`, `SCInit`, `SCCheckStatus`, `__OSInitNet`, `DVDInit`, `DVDInquiryAsync`, `__OSStartPlayRecord`) and `__init_user` (executing all 119 global C++ constructors), reaching the translated game's `main` (`0x80183EE4`). This is a headless checkpoint, not a playable build.

The dump stays outside this repository; game-derived C++ and data stay in ignored `work/`.

Smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU) waits until the core port is in place.

Next step: link `main` (`0x80183EE4`) and bring up disc access, graphics (VI/GX), and audio subsystems toward reaching the title screen.
