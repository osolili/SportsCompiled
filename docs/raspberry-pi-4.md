# Raspberry Pi 4

The ARM64 build targets the Cortex-A72 in the Raspberry Pi 4 Model B. Use
64-bit Raspberry Pi OS and a kernel with 4 KiB pages. On the Pi, `uname -m`
should print `aarch64` and `getconf PAGESIZE` should print `4096`.

## Play Tennis with a Wii Remote

Use the ARM64 graphical build in a Raspberry Pi OS desktop session with X11 or XWayland, Vulkan and SDL audio. From the unpacked Pi bundle, run the scripted match to check the game independently of pairing. The check plays a Single Game through to results and reports median and 95th-percentile on-court presentation intervals. Use those figures on a physical Pi to assess performance against the NTSC frame period of 16.68 ms.

```sh
SDL_VIDEODRIVER=x11 ./sportscompiled --disc-dir disc --check-tennis-game --render --audio
```

[Pair the remote and check its buttons, motion and sensor-bar pointer](wii-remotes-linux.md), then launch with `--render --audio --wiimote`.

## Run the first roll

Copy the ARM64 executable and the complete extracted `disc/` directory from
your own Wii Sports USA Revision 1 dump to the Pi. From the directory
containing both, run the headless checkpoint.

```sh
./startup-probe --disc-dir ./disc --check-bowling-roll
```

The scripted Wii Remote goes through the title, selects Bowling, and delivers
the first ball. A passing run prints the number of pins knocked down and exits
with status 0. This headless check works over SSH on Raspberry Pi OS Lite.

For graphics, use the Aurora-linked executable in a desktop session with X11
or XWayland, a Vulkan driver, and SDL audio. The initial window is 640 × 480.
These flags run the same check with graphics and audio.

```sh
SDL_VIDEODRIVER=x11 ./startup-probe --disc-dir ./disc --check-bowling-roll --render --audio
```

The check reports a presented post-score frame and the median and 95th
percentile intervals between observed lane frames. Compare the intervals on
the physical Pi with the NTSC frame period of 16.68 ms. A software-rendered
run under QEMU exercises a different GPU and cannot establish Pi frame rate.
For manual play, use `--render --audio --keyboard` in place of the check.
The renderer can use the SDL per-user directory after the executable is copied
to another machine. Set `SPORTS_AURORA_CACHE_DIR` to use a specific writable
directory.

## Build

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
target OS, including X11 and ALSA development files. Keep this CMake build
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
