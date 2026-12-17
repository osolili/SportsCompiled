# Pair a Wii Remote on Linux

SportsCompiled uses the system Bluetooth stack for physical remotes. On Ubuntu Desktop and Raspberry Pi OS, use BlueZ to pair the remote, then let the port open its Linux HID device. The game reads buttons, acceleration and the remote's IR camera through that one device. A conventional USB-powered sensor bar only supplies two IR light sources. Bluetooth is optional for keyboard and scripted play.

## Before connecting a remote

For the system-paired backend, run the setup helper once on the machine where you will play. It installs the distro's `bluez` and `python3-dbus` packages if needed, enables the system Bluetooth service, and installs the device permission rule for the two supported remote models. The helper is included in the Pi bundle and in the source tree.

```sh
sudo sh scripts/setup-wiimotes.sh
```

To inspect the Bluetooth installation and available adapters, use these commands.

```sh
bluetoothctl --version
modinfo -F filename hid-wiimote
systemctl is-active bluetooth
bluetoothctl list
```

Ubuntu Desktop uses BlueZ by default. Minimal and custom installations can have a different package set. The Ubuntu 26.04 host and the Raspberry Pi OS Lite 64-bit Trixie image used for port testing both contain BlueZ and the Wii Remote kernel module. The Pi image also contains the Bluetooth firmware and UART driver. A working Pi 4 onboard radio or a USB Bluetooth **Classic** adapter should appear in the last command. [Ubuntu Bluetooth stack](https://ubuntu.com/os/docs/latest/explanation/system-management/hardware/hardware-stack/) · [Linux Wii Remote driver](https://xwiimote.github.io/xwiimote/)

If `bluetoothctl` is missing, install `bluez` with `sudo apt install bluez`. If the service is inactive, run `sudo systemctl enable --now bluetooth`. If no controller appears, check `rfkill list bluetooth` and the system Bluetooth service before pairing. Use a kernel with Bluetooth, HID raw device support, and the Nintendo Wii Remote driver for this path. SportsCompiled needs no Bluetooth development headers to build.

## Guided pairing

Turn on Bluetooth in the desktop panel before starting. If Bluetooth stays off, run `rfkill list bluetooth`. If it reports a soft block on the radio you want to use, turn off airplane mode or run `sudo rfkill unblock bluetooth` and enable Bluetooth again. That command clears the software block for **all** Bluetooth radios. A hardware switch must be operated directly.

For three remotes, follow the [first game tutorial](pi-first-game.md). In the desktop terminal, run `./play.sh pair 3` and tap the red **SYNC** button under one battery cover at a time. Confirm only a remote you recognize. For an existing pairing, wake the remote with A instead. The helper uses BlueZ's desktop agent, checks both Nintendo model names, then checks for a Linux input device with the matching Bluetooth address and read/write access. Run `./play.sh pair --status` to list remotes without scanning.

Use `./play.sh check-motion 3` to test every controller in turn. It works without a sensor bar. Type `./play.sh party --players 3` to play against three computer opponents. Change the number to match your group. Six-player matches without a player count require six remotes.

## Manual pairing with bluetoothctl

If the helper cannot find an agent or the desktop Bluetooth tool asks for a PIN, close the helper and run `bluetoothctl`. Enter these commands at its prompt.

```text
power on
agent on
default-agent
scan bredr
```

Tap the red **SYNC** button on one remote. Look for `Nintendo RVL-CNT-01` or `Nintendo RVL-CNT-01-TR`. Substitute the address on that line for `AA:BB:CC:DD:EE:FF` below. Use `info AA:BB:CC:DD:EE:FF` to check pairing first.

- **New remote**. While its lights are blinking, enter `pair AA:BB:CC:DD:EE:FF` and wait for success. BlueZ supplies the [Wii Remote PIN](https://github.com/bluez/bluez/blob/5.82/plugins/autopair.c#L30-L50). If the lights go out, press SYNC again.
- **Already paired**. Skip the pair command. [Running it again can remove the existing pairing](https://manpages.debian.org/trixie/bluez/bluetoothctl.1.en.html#pair). Wake the remote with A.
- If `info` shows the controller isn't trusted, enter `trust AA:BB:CC:DD:EE:FF`. If disconnected, use `connect AA:BB:CC:DD:EE:FF`. Repeat with the other remotes. Finish with `scan off` and `quit`.

## Test pointing in the original game

1. Power the IR bar, position it above or below the screen and run `./play.sh pair --status`.
2. From the local desktop session, run `./play.sh check-remote` in the Pi bundle or a configured checkout. Aim at the bar, press **A+B** together, then tilt the remote. The check exits successfully when the same connected remote has reported the buttons, at least two IR dots and a change in acceleration. It runs without opening a window or loading the disc. It times out after 30 seconds and reports what it observed. To select particular remotes, pass their `/dev/hidrawX` paths. To check two at once, use `./play.sh check-remote auto auto`.
3. Start the game. Use `above` or `below` to match the position of the powered bar. The launcher defaults to one controller. Repeat `--wiimote auto` for each player when using more than one.

```sh
./play.sh stock --sensor-bar above --fullscreen --nand-dir nand
./play.sh stock --wiimote auto --wiimote auto --sensor-bar below
```

### Boxing

Connect a Nunchuk to each remote before launch and use `./play.sh check-nunchuk`. Perform the same remote and IR checks, then press **C+Z** together on each Nunchuk and tilt it. The check requires both accelerometers to change. For one player launch with `./play.sh stock --nunchuk`. Add the two controller options above for two players. A missing extension or a lost controller pauses play. Reconnect the controller and follow the on-screen instructions.

### Six-player Tennis

Pair the six remotes individually. Run `./play.sh check-six > controllers.csv` to check simultaneous input. Close that diagnostic before starting `./play.sh party`. Take turns pressing A+B to claim a place on screen, then let go and hold still for calibration. Player 1 chooses the match length and starts with A. During play, press + to pause or resume. If a controller goes missing, reconnect it and reclaim the empty seat. These matches read buttons and acceleration directly. The stock game still uses the IR camera for menus.

### Using two Bluetooth adapters

Try one radio first. If six remotes prove unreliable and you have a second Linux-compatible Bluetooth adapter, you can split the group. Turn both radios on and run `./play.sh pair --status` to find their names. The command shows how many remotes are ready on each radio and counts distinct remotes across both. For radios named `hci0` and `hci1`, try the following.

```sh
./play.sh pair 3 --adapter hci0
./play.sh pair 3 --adapter hci1
./play.sh pair --status
./play.sh check-motion 6
./play.sh party
```

Keep the first three remotes connected while pairing the other three. Each pairing command targets the specified radio. Wake previously paired remotes on their original radio. The game uses all available Wii Remotes regardless of adapter, and players choose seats with A+B. The radio names can change after unplugging an adapter.

### If motion stops after a status update

A status update can reset the reporting mode. The [Linux driver](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-wiimote-core.c#L1322-L1346) also chooses a mode when that happens. The port asks the affected remote for continuous reports again. It ignores buttons-only packets while waiting for fresh accelerometer data. If the game pauses for a missing remote, check the LEDs, reconnect it and follow the on-screen instructions.

### Check the motors

Run `./play.sh check-six --rumble > controllers.csv` for an extra check. After the motion recording, listen and feel for one short pulse per remote, in claimed player order from 1 through 6. The check reports whether Linux accepted each request. Only someone holding the controller can confirm it vibrated.

In a match, a serve or return pulses just the remote that hit the ball. Feedback uses the [kernel Wii Remote driver](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-wiimote-modules.c#L103-L154) and a [timed force feedback effect](https://docs.kernel.org/input/ff.html) through the paired remote's own input event device. Input still works if the motor is unavailable or you use a direct MAC connection. Pass `--no-rumble` to `party` or `six` to disable feedback. If you set up the controllers with an older rule, install the updated rule and reconnect the remotes.

### If the launcher reports permission denied

The game needs read and write access to the paired remote. Install the supplied udev rule once, then disconnect and reconnect the remote. Run these from the source repository or from the Pi bundle. The rule gives the active local seat access to those two Bluetooth product IDs. Run the game as your desktop user.

```sh
sudo install -m 0644 packaging/linux/70-sportscompiled-wiimote.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules
```

If the check sees buttons and motion but never reports two dots, confirm the bar has power and is in view of the remote's camera. If you only see a waiting message, `bluetoothctl info AA:BB:CC:DD:EE:FF` shows whether the remote is connected. The system-paired path uses `--wiimote auto`. For the separate direct L2CAP transport, use a MAC address with `--wiimote` and leave the remote disconnected from the system HID profile.
