# Raspberry Pi 4 and 5

The goal is to take the Pi to a friend's house, connect six real Wii Remotes and play three-on-three Tennis on the TV at 60 FPS. The same ARM64 archive targets both boards. It keeps the Pi 4's Cortex-A72 as the CPU baseline and supports the Pi 5's 16 KiB kernel pages. **Physical board testing is still open.** No emulated run establishes a Pi frame rate or verifies six simultaneous Bluetooth links.

## Start with one to three remotes

Follow [your first match on Raspberry Pi OS](pi-first-game.md) for the 64-bit desktop, a controller-free test, pairing and a three-person match against the computer. The first test is `./play.sh pi-test`. It plays a rotating match fullscreen with sound and saves the report described below. Use `./play.sh pi-test --half-rate` to check the lower graphics setting and `./play.sh pi-test --minutes 30` to repeat matches on a warm board.

A 60 FPS sample requires Linux to identify a Pi, an ARM64 system, V3D graphics, a live audio driver and a completed 3v3 match. The test looks for 59–61 presentations and game updates per second, one update per presentation, a 95th percentile at or below 20 ms, no intervals over 50 ms and no audio queue gaps. The sustained label requires at least 30 full minutes with each minute meeting the speed and pacing thresholds. These are project targets. Check the picture, sound and swing timing on the TV as well.

## Start from the private bundle

On the TV, choose [1920 × 1080 at 60 Hz](https://www.raspberrypi.com/documentation/computers/configuration.html#configure-your-display) for the first test. An SDL desktop mode below 59 Hz rules out the full-rate target. The reported mode can come from a compositor. Check the TV's information panel as well.

When the Pi provides [`vcgencmd get_throttled`](https://www.raspberrypi.com/documentation/computers/os.html#get_throttled), the benchmark reads it before and after play. In `pi_power`, `active_at_start` and `active_at_end` record current warnings. `new_since_start` shows only new history flags. A flag that was already set before launch cannot tell us whether the issue happened again. The two queries run outside the timed part of the test. A missing tool or unavailable firmware interface leaves the field out.

Copy `sportscompiled-pi4.tar.gz` and `sportscompiled-pi4.tar.gz.sha256` from `work/pi4/` to your Pi. The bundle includes game data from your disc. Keep it private. In a 64-bit Raspberry Pi OS desktop session, use a terminal in the directory containing both files.

```sh
uname -m
getconf PAGESIZE
sha256sum -c sportscompiled-pi4.tar.gz.sha256
tar -xzf sportscompiled-pi4.tar.gz
cd sportscompiled-pi4
sha256sum --quiet -c SHA256SUMS
./play.sh check-graphics
./play.sh check-audio
./play.sh demo --rotate --fps
```

Expect `aarch64` and either `4096` or `16384`. The graphics check uses X11 or XWayland. It checks the colors of direct, indexed and lit draws without loading the disc. The sound check plays two quiet tones through the game's output stream. Expect the lower tone on the left and the higher one on the right. The demo runs a scripted 3v3 match with the normal scoring and motion code. Use `./play.sh test-tennis` for the original Single Game.

## Play Tennis with a Wii Remote

Power the IR bar, [pair the remotes](wii-remotes-linux.md) and use the following commands one at a time. Install the device rule once. Run the games as your desktop user.

```sh
sudo sh scripts/setup-wiimotes.sh
./play.sh check-remote
./play.sh stock --sensor-bar below --fullscreen --nand-dir nand
```

Use `--sensor-bar above` if the powered bar is above the screen. For two players add `--wiimote auto --wiimote auto`. The original game supports up to four channels. Boxing also needs a Nunchuk per player. Plug it in before running `./play.sh check-nunchuk` and use `./play.sh stock --nunchuk`.

## Six people on the TV

After pairing all six, use `./play.sh check-six > controllers.csv` to check the input streams. With a desktop session active, run the game from the same directory.

```sh
./play.sh party
```

1. Each person claims the highlighted place with A+B. Release the buttons and hold all six remotes still. Match the LEDs to the player numbers on screen.
2. Player 1 chooses a single game or best of three or five with left and right. Press 1 for rotation, 2 for the FPS counter and A to start. Rotation moves front to middle, middle to back and back to front after every point. To practice first, press + and try a straight return, slice or topspin. B recalibrates your own grip. Player 1 presses + again to leave warm-up.
3. The highlighted server presses A to toss, then swings. Everyone swings to hit the ball. Bring the remote back to the calibrated pose between swings. Six-player Tennis uses acceleration and buttons. Only the original game needs pointing at the bar for menus.
4. Press + to pause or resume. If a remote drops out, reconnect, reclaim the vacant seat with A+B, release and hold still. Resume with +. At results press A to play again, or HOME to exit.

For an optional warm-up, have Player 1 press + at match setup. Each numbered row shows the last swing and whether the remote is ready again. Press B on any remote to reset its starting grip. Release B, hold that remote still, then try another swing. Player 1 presses + again to go back.

To skip the setup screen, use `./play.sh six --best-of 3 --rotate --fullscreen --fps`. The same installation can launch ordinary doubles again with `./play.sh stock`.

## Measure performance

After checking motion, run `./play.sh pi-test --players 3` to measure a real match against the computer. Use `--players 6` with the whole group. Choose the settings on the TV, finish a match and press HOME at results. The report records your actual setup and a `remote_inputs` entry per human player per completed match. You can play rematches with A. The unattended `--minutes` option applies only to scripted play.

Each input entry counts new motion reports during active play. The longest gap records the match frame, how many times the game checked the remote and the slowest interval between those checks. A long gap across many quick polls means the game kept checking for motion data. A long gap in a single poll can also mean the game itself stalled. Pauses and menus break the measurement. Use `disconnected_players` to see who lost a connection. These are host reads, so they cannot measure radio latency or the delay before the TV shows a swing. Keep raw logs private.

Look at `slowest_interval` if the ball stuttered. For 3v3, its `match`, `point` and `match_frame` identify where the slowdown occurred. Compare that frame with `gap_frame` in the same match. The two parts of the display interval are the time from the previous completed swap to submission of the new frame and the time from submission until its swap completed. Drawing can overlap the previous frame. Surface wait is part of rendering. Do not add those two measurements to the interval. The display and TV can introduce further delay.

```sh
./play.sh benchmark --sports six --rotate --fullscreen
./play.sh benchmark --sports tennis bowling baseball golf boxing six --compare
```

The first command measures a rotating 3v3 game on the current display. The second compares full and alternate-frame rendering in the 640 × 480 window. Use `--runs 3` for repeat runs. Results are in `benchmarks/` in the bundle or `work/benchmarks/` in the checkout. Each run retains a log and contributes to `summary.json`.

- Check the adapter name. A software renderer such as llvmpipe is a diagnostic fallback. For a Pi hardware result look for the V3D GPU, an active sound device and the expected display resolution. Record the display refresh rate and audio output separately.
- The full-rate goal is one completed presentation per game update at 59.94 Hz. Look for a largest gap of one update, a median near 16.68 ms and no audio gaps. Also check the 95th percentile and worst stalls. The on-screen counter averages a second of active play. The logs use timestamps from the graphics worker after presenting, which cannot measure TV input lag.
- Run once cold and again warm. The report includes the kernel, board, graphics driver, display and GX framebuffer sizes, memory usage, surface wait and audio counters. Use `--frame-stats` for periodic reports during live play.
- If full rate is too slow, try `--half-rate` to draw every other frame while continuing to run physics, input and audio on each update. The measurements report these two rates independently.

To check sustained performance, run a half hour of active 3v3 play in one process.

```sh
./play.sh benchmark --sports six --rotate --fullscreen --minutes 30
```

The demo rematches automatically and finishes the last match. Allow extra time for setup, replays and results. Add `--best-of 3` or `--best-of 5` for longer matches. Check the `minutes` array in `summary.json` for each full minute of active play. Compare FPS, game speed and stalls near the start and end. If Linux exposes a thermal sensor, the report includes its name, measurements about every ten seconds of elapsed time and the highest reading.

The Pi 4 and 5 default to OpenGL ES and the original GX framebuffer size. The TV still gets a fullscreen image. Set `SPORTS_GPU=auto`, `gles` or `vulkan` to select a backend. Set `SPORTS_EFB=native` or `auto` to compare fixed and display-scaled rendering. See the [renderer notes](../runtime/renderer/README.md) for compatibility details. The cache location can be overridden with `SPORTS_AURORA_CACHE_DIR`.

## Run the first roll

On Raspberry Pi OS Lite or over SSH, the static runners can check the disc and CPU path without a desktop. They skip graphics and sound.

```sh
./sportscompiled-headless --check-tennis-targets
./sportscompiled-headless --disc-dir disc --check-bowling-roll
./six-player-headless --disc-dir disc --check-six-player --rotate
```

In a desktop session run `./play.sh test-bowling` to see the same first roll and pin count. The other scripted actions are `test-baseball`, `test-golf` and `test-boxing`.

## Build

If both checkouts, the translation, the extracted disc and the ARM64 Aurora build are already configured, run `./scripts/build-games.sh --pi4`. The script builds both graphical and static games, the six-controller diagnostic, and the graphics tests when enabled. It writes a fresh private archive and checksum under `work/pi4/`. Existing saves in the transfer directory stay there and are excluded from the archive.

On x86-64 the script expects the CMake build in `work/pi4/renderer` and uses a local `work/pi4/cxx-trixie` wrapper when present. Set `SPORTS_BUILD_DIR` and `CXX` for another configured build and toolchain. The wrapper must target AArch64 Linux, use the target sysroot and supply the compiler and linker search paths. Packaging requires GNU binutils for AArch64, gzip and patchelf. Use `SIX_PLAYER_DIR` to locate a companion checkout outside the default sibling directory. On a Pi the default build directory is `work/rspe01_01/renderer-build-aarch64`.

First [generate the translation](port-plan.md#reproduce-the-local-translation)
and [extract the disc](startup-probe.md#mount-a-local-disc) on the development
PC. The same generated C++ and embedded data build for both architectures.
The following cross-build uses Clang, AArch64 cross-binutils, the GNU AArch64
C++ cross-toolchain and QEMU user emulation on a Debian-family x86-64 host.

```sh
CXX=clang++ bash scripts/build_startup_probe.sh \
  --target aarch64-linux-gnu --all-functions --static --check
probe=work/rspe01_01/native-probe-aarch64/startup-probe
qemu-aarch64 -cpu cortex-a72 "$probe" --disc-dir work/rspe01_01/disc --check-bowling-roll
```

`--static` makes the headless executable independent of the Pi's C++ runtime.
`--check` verifies startup through the local disc handoff. Set `QEMU_AARCH64`
to an alternate emulator path if needed. A nonstandard SDK can use a `CXX`
wrapper to supply its sysroot and cross-linker paths. To compile on the Pi
itself, omit `--target` and limit parallelism with `JOBS=2`. If the checkout
path changes, rerun the translator’s `generate-data-init` step there. Its
assembly uses absolute paths to the local section blobs. The ARM objects and
executable go in
`work/rspe01_01/native-probe-aarch64/`.

For graphics, [configure the Aurora build](../runtime/renderer/README.md)
for ARM64, use its **linux-aarch64** Dawn archive, and use the same target
C++ toolchain for the probe. A cross-build needs ARM64 libraries from the
target OS, including X11 and the audio development packages `libpipewire-0.3-dev`,
`libpulse-dev` and `libasound2-dev`. Check the SDL configuration summary for
`pipewire(dynamic)`, `pulseaudio(dynamic)` and `alsa(dynamic)`. Keep this CMake build
directory separate from the x86-64 renderer. On a Pi with the build tools
and dependencies installed, build and run the graphical check as follows.

```sh
build=work/rspe01_01/renderer-build-aarch64
CC=clang CXX=clang++ cmake -S runtime/renderer -B "$build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DSDL_X11=ON -DSDL_ALSA=ON
CXX=clang++ JOBS=2 CMAKE_BUILD_PARALLEL_LEVEL=2 bash scripts/build_startup_probe.sh \
  --all-functions --aurora-build "$build"
"$build/startup-probe" --disc-dir work/rspe01_01/disc --check-bowling-roll --render --audio
```

The translated executables and extracted disc contain game data. Keep them in
the private checkout or on your own Pi.

## Emulation checks

A separate QEMU `virt` boot ran the 16 KiB `6.18.65+rpt-rpi-2712` kernel with an ARM64 initramfs. It verified all six RAM mappings and their boundaries, ran the translation comparisons, reached the disc handoff without a disc and completed the first loop with the extract. This covers the kernel page size. The machine model has no Pi 5 peripherals.

The controller integration test works in an isolated Linux guest with `hid-wiimote`, `uhid`, access to `/dev/uhid`, and access to the resulting hidraw nodes. From the project checkout, run the following with the ARM64 executable. The test creates each Nintendo product ID in turn, waits for the program to enable extended IR and continuous reports, then sends sample button, IR and accelerometer data through the kernel. Bluetooth radio pairing and the optics of the physical bar are exercised separately on hardware.

```sh
python3 tests/check_wiimote_uhid.py /path/to/startup-probe
```

For the board-level test, QEMU 10.2.1 booted the 64-bit Raspberry Pi OS Lite
kernel and root filesystem on its `raspi4b` model. The test used a private
copy of the image's ext4 root partition as a virtual SD card. That copy
contained the static executable, extracted disc and a shell script at
`/sports/test.sh` that ran the headless command, printed its exit code to
serial and powered down. No loop device or SD card writer is needed.

With the decompressed `kernel8.img` saved as `Image`, the matching device tree,
and the modified ext4 file padded to a power-of-two size, the board can boot
directly into that test using the following command.

```sh
qemu-system-aarch64 -M raspi4b -kernel Image -dtb bcm2711-rpi-4-b.dtb \
  -drive file=root.ext4,if=sd,format=raw,snapshot=on \
  -append 'console=ttyAMA1,115200 root=/dev/mmcblk1 rootfstype=ext4 rootwait rw init=/sports/test.sh' \
  -display none -serial stdio -monitor none -no-reboot -nic none
```

The packaged static executable scored seven pins on the emulated board and
exited with status 0. See the [QEMU board reference](https://www.qemu.org/docs/master/system/arm/raspi.html)
for the emulated Pi peripherals.

Graphics checks used the ARM64 Aurora executable under QEMU's Cortex-A72
user-mode emulation with an Xvfb display. A disc-free check used Mesa lavapipe to
verify the expected X11 pixels after two offscreen submissions and a Wii
display copy. For the full game, Mesa Venus forwarded Vulkan commands to the
development PC's GPU. With graphics and audio enabled, the scripted roll
scored seven pins and presented the post-score lane at 640 × 480. SDL's disk
driver captured non-silent 44.1 kHz stereo PCM. The 729 observed intervals
between lane presents had a median of 325.3 ms and a 95th percentile of
966.0 ms in this setup. Measuring the Pi's V3D driver, frame times and HDMI
output requires a physical Pi.
