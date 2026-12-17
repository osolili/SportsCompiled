#!/usr/bin/env python3
"""Guide one-at-a-time pairing of Nintendo Wii Remotes on a Linux desktop."""

import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import sys
import time

ADAPTER = "org.bluez.Adapter1"
DEVICE = "org.bluez.Device1"
PROPERTIES = "org.freedesktop.DBus.Properties"
NAMES = {"Nintendo RVL-CNT-01", "Nintendo RVL-CNT-01-TR"}
HID_IDS = {"0005:0000057E:00000306", "0005:0000057E:00000330"}


def hid_devices(root=Path("/sys/class/hidraw"), dev=Path("/dev")):
    """Match Linux's controller identity, even after a hidraw renumber."""
    devices = {}
    for node in root.glob("hidraw*"):
        try:
            lines = (node / "device/uevent").read_text(errors="replace").splitlines()
        except OSError:
            continue  # Unplugged while listing the controllers.
        props = dict(line.split("=", 1) for line in lines if "=" in line)
        address = props.get("HID_UNIQ", "").upper()
        if address and props.get("HID_ID", "").upper() in HID_IDS:
            devices[address] = dev / node.name
    return devices


def select_adapter(adapters, requested):
    if requested:
        adapters = {path: info for path, info in adapters.items() if path.split("/")[-1] == requested}
    if not adapters:
        raise RuntimeError("No Bluetooth adapter found. Check bluetoothctl list and rfkill list bluetooth.")
    powered = [path for path, info in adapters.items() if info.get("Powered")]
    if not powered:
        raise RuntimeError("Turn on Bluetooth in the desktop panel, then try again. "
                           "If it stays off, check rfkill list bluetooth. See wii-remotes-linux.md.")
    if len(powered) > 1:
        names = ", ".join(path.split("/")[-1] for path in powered)
        raise RuntimeError(f"Multiple radios are on ({names}). Select one with --adapter {powered[0].split('/')[-1]}.")
    return powered[0]


def object_manager(dbus, bus):
    return dbus.Interface(bus.get_object("org.bluez", "/"), "org.freedesktop.DBus.ObjectManager")


def remotes(devices, adapter):
    return {path: info for path, info in devices.items()
            if info.get("Adapter") == adapter and info.get("Name") in NAMES}


class BlueZ:
    def __init__(self, dbus, adapter):
        self.dbus = dbus
        self.bus = dbus.SystemBus()
        self.manager = object_manager(dbus, self.bus)
        self.path = select_adapter(self.list_objects(ADAPTER), adapter)
        self.adapter = self.interface(self.path, ADAPTER)

    def interface(self, path, name):
        return self.dbus.Interface(self.bus.get_object("org.bluez", path), name)

    def list_objects(self, kind):
        objects = self.manager.GetManagedObjects()
        if kind == DEVICE:
            adapter = objects.get(self.path, {}).get(ADAPTER)
            if not adapter or not adapter.get("Powered"):
                raise RuntimeError("The selected Bluetooth radio went away or switched off. "
                                   "Reconnect it or turn it on, then run the pairing helper again.")
        return {path: data[kind] for path, data in objects.items() if kind in data}

    def devices(self):
        return remotes(self.list_objects(DEVICE), self.path)

    @contextmanager
    def scan(self):
        # Own just this discovery session. Other desktop clients can keep
        # scanning. Neither discoverability nor pairing policy needs changing.
        self.adapter.SetDiscoveryFilter(self.dbus.Dictionary({"Transport": "bredr"}, signature="sv"))
        self.adapter.StartDiscovery()
        try:
            yield
        finally:
            # The adapter may have vanished while scanning. Keep the reason
            # we stopped instead of replacing it with a cleanup failure.
            interrupted = sys.exc_info()[0] is not None
            try:
                self.adapter.StopDiscovery()
            except self.dbus.DBusException:
                if not interrupted:
                    raise

    def connect(self, path, address):
        # Re-check both identity and pairing after the user prompt. A remote
        # may have gone away or reconnected while waiting at the keyboard.
        info = self.devices().get(path)
        if not info or info["Address"] != address:
            raise RuntimeError("The selected remote disappeared. Press SYNC and try again.")
        device = self.interface(path, DEVICE)
        if not info.get("Paired") and not info.get("Bonded"):
            # Use the desktop agent and BlueZ's own Wii Remote PIN handling.
            device.Pair(timeout=30)
        if not info.get("Trusted"):
            self.interface(path, PROPERTIES).Set(DEVICE, "Trusted", self.dbus.Boolean(True))
        try:
            device.Connect(timeout=20)
        except self.dbus.DBusException as error:
            if error.get_dbus_name() not in {"org.bluez.Error.AlreadyConnected", "org.bluez.Error.InProgress"}:
                raise


def ready_devices(devices, nodes):
    return {d["Address"]: nodes[d["Address"]] for d in devices.values()
            if d.get("Connected") and d["Address"] in nodes and
            os.access(nodes[d["Address"]], os.R_OK | os.W_OK)}


def show_radio(path, devices, nodes):
    ready = ready_devices(devices, nodes)
    print(f"Bluetooth radio {path.split('/')[-1]}")
    for d in devices.values():
        addr = d["Address"]
        if addr in ready:
            state = f"ready on {ready[addr]}"
        elif d.get("Connected"):
            state = f"no access to {nodes[addr]}" if addr in nodes else "waiting for the Linux HID device"
        else:
            state = "paired, asleep or disconnected" if d.get("Paired") or d.get("Bonded") else "unpaired"
        print(f"  {d['Name']}  {addr}  {state}")
    print(f"{len(ready)} ready for the game.")
    return ready


def status(radio):
    return len(show_radio(radio.path, radio.devices(), hid_devices()))


def all_status(dbus):
    """Read all radios from one snapshot. Pairing still targets just one radio."""
    objects = object_manager(dbus, dbus.SystemBus()).GetManagedObjects()
    adapters = {path: info[ADAPTER] for path, info in objects.items() if ADAPTER in info}
    devices = {path: info[DEVICE] for path, info in objects.items() if DEVICE in info}
    active = [path for path, adapter in adapters.items() if adapter.get("Powered")]
    if not active:
        select_adapter(adapters, None)  # Same actionable error as the pairing command.
    nodes = hid_devices()
    ready = set()
    for path in sorted(active):
        ready.update(show_radio(path, remotes(devices, path), nodes))
    if len(active) > 1:
        print(f"{len(ready)} distinct remotes ready across {len(active)} radios.")
        print(f"To pair with one radio, use ./play.sh pair 3 --adapter {active[0].split('/')[-1]}")
    return len(ready)


def wait_for_hid(radio, address):
    deadline = time.monotonic() + 12
    while True:
        nodes = hid_devices()
        if address in ready_devices(radio.devices(), nodes):
            print(f"Ready on {nodes[address]}.")
            return
        if time.monotonic() >= deadline:
            if address in nodes:
                raise RuntimeError(f"Cannot read and write {nodes[address]}. Run sudo sh scripts/setup-wiimotes.sh "
                                   "once, then reconnect from the local desktop.")
            raise RuntimeError("No Wii Remote HID device appeared. Press A to wake the remote. "
                               "Check ./play.sh pair --status and modinfo hid-wiimote.")
        time.sleep(.2)


def pair(radio, count):
    ready = status(radio)
    if ready < count:
        print("Wake previously paired controllers with A. For a new remote, press the red SYNC button")
        print("under its battery cover. Do this one at a time. Press Ctrl+C to stop.")
        with radio.scan():
            skipped = set()
            deadline = time.monotonic() + 60
            while True:
                devices = radio.devices()
                nodes = hid_devices()
                current = len(ready_devices(devices, nodes))
                if current != ready:
                    ready = current
                    print(f"{ready} of {count} ready.")
                    deadline = time.monotonic() + 60
                if ready >= count:
                    break
                if time.monotonic() >= deadline:
                    raise RuntimeError("Timed out. Check the batteries and ./play.sh pair --status. "
                                       "Press red SYNC on one remote when you try again.")
                for path, info in devices.items():
                    address = info["Address"]
                    if address in skipped:
                        continue
                    if info.get("Connected"):
                        if address not in nodes or not os.access(nodes[address], os.R_OK | os.W_OK):
                            wait_for_hid(radio, address)
                            break
                        continue
                    # Only offer remotes seen during discovery. Saved but
                    # sleeping controllers must not block a new one's setup.
                    if "RSSI" not in info:
                        continue
                    print(f"Found {info['Name']}  {address}")
                    action = "Reconnect" if info.get("Paired") or info.get("Bonded") else "Pair"
                    if input(f"{action} and trust this remote? [y/N] ").strip().lower() not in ("y", "yes"):
                        skipped.add(address)
                        continue
                    radio.connect(path, address)
                    wait_for_hid(radio, address)
                    if ready + 1 < count:
                        print("Wake the next remote with A or press red SYNC on a new one.")
                    break
                time.sleep(.25)
    print(f"Try ./play.sh check-motion {count} and then ./play.sh party --players {count}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("count", nargs="?", type=int, choices=range(1, 7), default=1)
    parser.add_argument("--adapter", help="Bluetooth radio, for example hci0")
    parser.add_argument("--status", action="store_true", help="List known Wii Remotes without starting a scan")
    args = parser.parse_args()
    try:
        import dbus
    except ImportError:
        sys.exit("Install python3-dbus with sudo sh scripts/setup-wiimotes.sh and use the desktop's Python.")
    try:
        if args.status and not args.adapter:
            all_status(dbus)
            return
        radio = BlueZ(dbus, args.adapter)
        if args.status:
            status(radio)
        else:
            pair(radio, args.count)
    except (KeyboardInterrupt, EOFError):
        sys.exit("\nStopped pairing.")
    except RuntimeError as error:
        sys.exit(str(error))
    except dbus.DBusException as error:
        sys.exit(f"Bluetooth reported {error}. Check the desktop Bluetooth service and the pairing guide.")


if __name__ == "__main__":
    main()
