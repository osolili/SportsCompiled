# Status

## Next goals

Measure frame times on a physical Pi 4, verify Wii Remote buttons, motion and sensor-bar pointing in play, and keep recovering Tennis decisions as editable C++ for the six-player mod. See the [Raspberry Pi roadmap](docs/roadmap.md) for the full sequence of tests.

## 2026-12-17

The Pi test accepts `--players 3` for a measured live match. The report records each human player's motion report rate, input gaps and disconnects. One simulated remote stopped sending for 350 ms during a desktop test. The report identified its 367 ms gap across 22 checks. The other two players' gaps stayed below 28 ms. A pause or a replay starts a new measurement interval.

The [native comparison](docs/startup-probe.md#verify-native-tennis-ball-selection) now includes point transforms, camera planes and mesh contacts. ARM64 emulation matched 8,203 isolated mesh queries and all 89,576 queries in a stock rally. Repeating real queries 1.2 million times took 1.45 s with the new implementation and 3.47 s with the translation under emulation. Those timings cover the mesh query alone.

Both CPU builds matched the translation for 8,192 XYZ rotation fixtures. A stock rally under ARM64 emulation matched 150,768 rotation matrices and 506,415 sine/cosine pairs. A separate loop over 500,000 varied angles took about 0.64 s for the native matrices and 1.22 s for the translated version under emulation.

Replaying 160 graphics batches removed 130,037 repeated XF writes. The OpenGL ES path also converts indexed components to host byte order during upload. A Linux desktop test used a fixed guest clock to compare the same 3v3 sequence. All 1,060 frame checksums agreed before and after the renderer and CPU changes.

The [first-game guide](docs/pi-first-game.md) starts with a controller-free performance check on Raspberry Pi OS Desktop. Then pair three Wii Remotes, check their motion individually and play as Red against three computer players. The mod supports one through six remotes. The TV and terminal identify the current server by player number as positions rotate.

In a 64-bit Raspberry Pi OS Desktop guest (Trixie, kernel `6.18.65+rpt-rpi-v8`, BlueZ 5.82), the pairing helper ran as an ordinary desktop user. A virtual Bluetooth adapter and simulated Wii Remotes exercised discovery, pairing, the Linux HID driver and seat permissions. Three virtual remotes each returned shots against the computer in a four-point game with a 14-shot rally. Six virtual remotes then finished a game with an 11-shot rally and returns by all six players. Both matches ran headless. Separate checks received two simulated IR dots and Nunchuk motion, tested six simultaneous swings and verified that only the replacement server received the serve pulse after reconnecting.

The Pi package includes a stereo check. On the same OS image, the SDL default selected PipeWire. PipeWire and PulseAudio both completed the test on a virtual sink with zero dropped frames and zero empty periods. Physical Bluetooth reliability, IR tracking, TV output and sustained board frame times still need a hardware test.

In another six-remote guest run we withheld Player 1's reports for 2.8 seconds and held A+B when reports resumed. The game paused after 2.05 seconds across 33 input checks, asked for a release and let Player 1 rejoin. The other five kept their seats. The match finished 4–0 with returns from all six players. This tests recovery from a silent stream. A physical radio can also disconnect and renumber the device.

## 2026-12-16

The [private Pi build](docs/raspberry-pi-4.md) includes the original game and the separate six-player Tennis executable. `./play.sh party` takes six controller claims, offers a swing check and lets Player 1 pick the match format and rotation on the TV. `./play.sh demo --rotate --fps` plays a scripted 3v3 game without remotes. The mod creates two more players on the court and gives the middle row its own movement and return decisions. All six returned shots during a rotating game, including a 24-shot rally. A best-of-five and rematch both finished 3–2 in a headless test.

On an Ubuntu desktop with a Ryzen 5 3600 and GeForce RTX 2070 SUPER, the five [sport checks](docs/startup-probe.md#check-play-in-each-sport) and 3v3 each averaged 59.96–60.10 completed presentations per second at 640 × 480 in Vulkan. The rotating 3v3 run averaged 59.99 FPS over 94.03 seconds of active play, with 5,641 game updates across 5,641 presentation intervals, 18.8 ms at the 95th percentile and 21.7 ms maximum. The tests used Xvfb and SDL dummy audio. The 3v3 run reported no empty audio periods or dropped audio frames. These are desktop measurements of short scripted scenarios. The checks for Baseball, Bowling, Golf and Boxing stop after a hit, a scored roll, a drive and a successful punch respectively.

The [native Tennis comparisons](docs/startup-probe.md#verify-native-tennis-ball-selection) now cover the target queue, intercepts, movement, aim, launch, spin and the start of ball flight. The disc-free checks matched 1,024 player updates, 2,028 directions, 3,456 launches, 3,956 flight starts and 576 spin calculations against the local translation. A stock rally also compared these functions and the matrix helpers as the game ran. The rest of the game still depends on the translated executable.

In two 640 × 480 desktop 3v3 runs, packing the active transforms reduced mean uniform data per presentation from 0.532 to 0.210 MiB. Driver compiler tests under emulation linked all 160 programs for Pi 4 and Pi 5. Both versions completed the scripted rotating game with a 24-shot rally.

The native square root matched all 38,882 fixtures on x86-64 and ARM64 and over 149,000 calls on each during a scripted stock rally. An isolated desktop loop over a million varying positive inputs took about 12 ms with the native helper and 210 ms with the translation.

The six-player game routes a short pulse to the hitter's paired remote. In a Pi OS guest with virtual devices, the controller check delivered six start and stop pairs in claimed order. After replacing the server and swinging all six remotes, only the replacement received the serve pulse.

ARM64 tests under emulation reached the court, played 3v3 through results and exercised the Linux Wii Remote input path with virtual devices. Both 4 KiB and 16 KiB kernel page sizes passed startup. The [graphics notes](runtime/renderer/README.md) describe the OpenGL ES path for Pi 4 and the limits of the driver tests. Board frame rate, sustained heat, six simultaneous physical connections, pointing at a real IR bar and TV sound remain unverified.

## 2026-12-12

Normal doubles play now uses editable C++ for the player's target ball and its position. Three headless x86-64 rallies matched the translated game's CPU state on all 152,671 ball queries and three position queries. Both front and back players made verified returns. The Aurora build presented a return, the ARM64 build matched both queries through a rally under Cortex-A72 emulation, and the ordinary Single Game check reached results. Six synthetic target arrangements passed with both settings of the PowerPC summary-overflow flag. A control build that flipped one scratch-register bit failed both the fixture and the live check. [Run the comparison](docs/startup-probe.md#verify-native-tennis-ball-selection)

The native Tennis probe has a `--check-tennis-rally` checkpoint for a human serve, an opponent's return and a motion-driven human shot back across the net. In twelve fresh x86-64 headless Single Games, the front player made nine verified returns and the back player made three. A control build that sent neutral acceleration after the serve reached the opponent's return and failed the checkpoint. The Aurora build presented the back player's return at 640 × 480. The ARM64 headless build verified the front player's return under Cortex-A72 user-mode emulation. [Run the rally check](docs/startup-probe.md#check-a-scripted-tennis-match-serve-point-and-game)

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
host-directory save persistence via `--nand-dir PATH`. A two-boot save check verified Wii Sports writing retail `RPSports.dat`
(`131072` bytes) and `banner.bin` (`29344` bytes) on boot 1 and loading the
saved file straight past the title `A+B` prompt into the sports menu on
boot 2.

## Earlier startup checkpoints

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

Next step: link `main` (`0x80183EE4`) and bring up disc access, graphics (VI/GX), and audio subsystems toward reaching the title screen.
