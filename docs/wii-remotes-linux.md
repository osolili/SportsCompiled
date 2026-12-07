# Pair a Wii Remote on Linux

SportsCompiled uses the system Bluetooth stack for physical remotes. On Ubuntu Desktop and Raspberry Pi OS, use BlueZ to pair the remote, then let the port open its Linux HID device. The game reads buttons, acceleration and the remote's IR camera through that one device. A conventional USB-powered sensor bar only supplies two IR light sources. Bluetooth is optional for keyboard, phone and scripted play.

## Before connecting a remote

For the system-paired backend, run the setup helper once on the machine where you will play. It installs the distro's `bluez` package if `bluetoothctl` is missing, enables the system Bluetooth service, and installs the device permission rule for the two supported remote models. The helper is included in the Pi bundle and in the source tree.

```sh
sudo sh scripts/setup-wiimotes.sh
```

To inspect the Bluetooth installation and available adapters:

```sh
bluetoothctl --version
modinfo -F filename hid-wiimote
systemctl is-active bluetooth
bluetoothctl list
```

Ubuntu Desktop uses BlueZ by default. Minimal and custom installations can have a different package set. The Ubuntu 26.04 host and the Raspberry Pi OS Lite 64-bit Trixie image used for port testing both contain BlueZ and the Wii Remote kernel module. The Pi image also contains the Bluetooth firmware and UART driver. A working Pi 4 onboard radio or a USB Bluetooth **Classic** adapter should appear in the last command. [Ubuntu Bluetooth stack](https://ubuntu.com/os/docs/latest/explanation/system-management/hardware/hardware-stack/) · [Linux Wii Remote driver](https://xwiimote.github.io/xwiimote/)

If `bluetoothctl` is missing, install `bluez` with `sudo apt install bluez`. If the service is inactive, run `sudo systemctl enable --now bluetooth`. If no controller appears, check `rfkill list bluetooth` and the system Bluetooth service before pairing. Use a kernel with Bluetooth, HID raw device support, and the Nintendo Wii Remote driver for this path. SportsCompiled needs no Bluetooth development headers to build.

## Pair and check the controls

1. Power the bar and place it above or below the display. Open `bluetoothctl`, then enter `power on`, `agent on`, `default-agent`, and `scan on`.
2. Press the remote's red **SYNC** button. Look for the address next to `Nintendo RVL-CNT-01` or `Nintendo RVL-CNT-01-TR`. Enter `pair AA:BB:CC:DD:EE:FF` using that address. BlueZ handles the Wii Remote pairing code. Then enter `trust AA:BB:CC:DD:EE:FF` and, if the device is disconnected, `connect AA:BB:CC:DD:EE:FF`. Finish with `scan off` and `quit`. [BlueZ Wii Remote pairing support](https://github.com/bluez/bluez/blob/master/plugins/autopair.c)
3. From the local desktop session, run `./sportscompiled --check-wiimote` in the Pi bundle. In a source build use the same flag on `startup-probe`. Aim at the bar, press **A+B** together, then tilt the remote. The check exits successfully when the same connected remote has reported the buttons, at least two IR dots and a change in acceleration. It runs without loading the game or opening a window. It times out after 30 seconds and reports what it observed. Pass a specific `/dev/hidrawX` to select one remote.
4. Start the game from the bundle. For two paired remotes, give the launcher two `--wiimote` arguments.

```sh
SDL_VIDEODRIVER=x11 ./sportscompiled --disc-dir disc --render --audio --wiimote --nand-dir nand
```

### If the launcher reports permission denied

The game needs read and write access to the paired remote. Install the supplied udev rule once, then disconnect and reconnect the remote. Run these from the source repository or from the Pi bundle. The rule gives the active local seat access to those two Bluetooth product IDs. Run the game as your desktop user.

```sh
sudo install -m 0644 packaging/linux/70-sportscompiled-wiimote.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules
```

If the check sees buttons and motion but never reports two dots, confirm the bar has power and is in view of the remote's camera. If you only see a waiting message, `bluetoothctl info AA:BB:CC:DD:EE:FF` shows whether the remote is connected. The system-paired path uses `--wiimote auto`. For the separate direct L2CAP transport, use a MAC address with `--wiimote` and leave the remote disconnected from the system HID profile.
