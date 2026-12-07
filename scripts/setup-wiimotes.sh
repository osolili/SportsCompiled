#!/bin/sh
# Enable the optional system-paired Wii Remote backend on Ubuntu or Raspberry Pi OS.
set -eu

if [ "$(id -u)" != 0 ]; then
    echo "Run sudo sh scripts/setup-wiimotes.sh to install the Bluetooth tools and device rule." >&2
    exit 1
fi
project_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if ! command -v bluetoothctl >/dev/null 2>&1; then
    apt-get install -y bluez
fi
install -D -m 0644 "$project_dir/packaging/linux/70-sportscompiled-wiimote.rules" \
    /etc/udev/rules.d/70-sportscompiled-wiimote.rules
udevadm control --reload-rules
systemctl enable --now bluetooth.service
echo "Press the remote's red SYNC button and pair it with Bluetooth settings or bluetoothctl."
echo "Reconnect any previously connected remote so the new device permissions apply."
