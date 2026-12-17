"""Run the built probe against simulated Bluetooth HID devices in an isolated Linux VM.

Usage: python3 tests/check_wiimote_uhid.py /path/to/startup-probe
Requires /dev/uhid, hid-wiimote, and read/write access to the virtual hidraw node.
"""

import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import time


def create_remote(fd, product, name, address=b"02:00:00:00:00:01"):
    # A minimal vendor-defined HID descriptor declaring the reports used here.
    descriptor = bytearray.fromhex("06 00 ff 09 01 a1 01 15 00 26 ff 00 75 08")
    outputs = {0x10: 1, 0x11: 1, 0x12: 2, 0x13: 1, 0x15: 1, 0x16: 21, 0x17: 6, 0x1A: 1}
    for report, length in outputs.items():
        descriptor.extend([0x85, report, 0x09, 1, 0x95, length, 0x91, 2])
    for report, length in ((0x20, 6), (0x30, 2), (0x31, 5), (0x33, 17), (0x37, 21)):
        descriptor.extend([0x85, report, 0x09, 1, 0x95, length, 0x81, 2])
    descriptor.append(0xC0)
    header = struct.pack("<I128s64s64sHHIIII", 11, name.encode(), b"test", address,
                         len(descriptor), 5, 0x057E, product, 1, 0)
    os.write(fd, header + descriptor)  # UHID_CREATE2, BUS_BLUETOOTH


def read_output(fd):
    event = os.read(fd, 8192)
    kind, = struct.unpack_from("<I", event)
    if kind == 6:  # UHID_OUTPUT
        size, = struct.unpack_from("<H", event, 4 + 4096)
        return event[4:4 + size]
    if kind == 13:  # UHID_SET_REPORT
        request, _, _, size = struct.unpack_from("<IBBH", event, 4)
        os.write(fd, struct.pack("<IIH", 14, request, 0))
        return event[12:12 + size]
    if kind == 9:  # UHID_GET_REPORT, unused feature
        request, = struct.unpack_from("<I", event, 4)
        os.write(fd, struct.pack("<IIHH", 10, request, 5, 0))
    return b""


def check_remote(probe, product, name, nunchuk=False):
    fd = os.open("/dev/uhid", os.O_RDWR | os.O_NONBLOCK)
    try:
        create_remote(fd, product, name)
        # Accept only this device. Exercise auto-discovery in a VM without other remotes.
        mode = "--check-nunchuk" if nunchuk else "--check-wiimote"
        with subprocess.Popen([probe, mode]) as child:
            try:
                required = {bytes.fromhex("16 04 b0 00 33 01 03"), bytes.fromhex("12 04 33")}
                if nunchuk:
                    required = {bytes.fromhex(prefix) for prefix in ("16 04 a4 00 f0 01 55", "16 04 a4 00 fb 01 00",
                                                                     "16 04 b0 00 33 01 01", "12 04 37")}
                samples = 0
                interrupted = False
                deadline = time.monotonic() + 40
                while child.poll() is None and time.monotonic() < deadline:
                    if select.select([fd], [], [], 0.02)[0]:
                        output = read_output(fd)
                        required.discard(output[:7])
                    if not required:
                        if not interrupted:
                            # A status notification can reset continuous
                            # reports. Also test a button-only fallback
                            # arriving without a preceding notification.
                            report = bytes.fromhex("30 00 0c" if nunchuk else "20 00 00 18 00 00 90")
                            os.write(fd, struct.pack("<IH", 12, len(report)) + report)
                            required.add(bytes.fromhex("12 04 37" if nunchuk else "12 04 33"))
                            interrupted = True
                            continue
                        # Tilt after several reports, simulating a visible bar and a held A+B.
                        accel_x = 128 if samples % 10 < 5 else 168
                        if nunchuk:
                            # Move the second hand later. Press C+Z last.
                            ext_x = 128 if samples % 20 < 10 else 168
                            data = bytes([0x37, 0, 12, accel_x, 128, 154, 0xD0, 0x80, 0x56, 0x30, 0x80]
                                         + [255] * 5 + [128, 128, ext_x, 128, 154, 3 if samples < 16 else 0])
                        else:
                            data = bytes([0x33, 0, 12, accel_x, 128, 154, 0xD0, 0x80, 0x54, 0x30, 0x80, 0x64]
                                         + [255] * 6)
                        os.write(fd, struct.pack("<IH", 12, len(data)) + data)  # UHID_INPUT2
                        samples += 1
                if child.poll() != 0 or samples < (17 if nunchuk else 6):
                    raise RuntimeError(f"{name}: exit={child.poll()}, missing={required}, samples={samples}")
                print(f"{name} {mode}: restored reports and passed the input check", flush=True)
            finally:
                if child.poll() is None:
                    child.kill()
    finally:
        os.close(fd)  # Destroy the device and release its hidraw node.


def check_reclaim(probe):
    """Keep P2 on the same physical remote after its /dev node is reused."""
    import contextlib

    devices = {}
    ready, streaming, leds = set(), set(), {}

    def pump():
        for fd in select.select(list(devices), [], [], 0.01)[0]:
            output = read_output(fd)
            if output[:1] == b"\x11":
                ready.add(fd)
                leds[fd] = output[1] & 0xF0
            if output == bytes.fromhex("12 04 33"):
                streaming.add(fd)

    def add(identity):
        address = f"02:00:00:00:02:{identity:02x}"
        fd = os.open("/dev/uhid", os.O_RDWR | os.O_NONBLOCK)
        devices[fd] = address
        create_remote(fd, 0x0306, "Nintendo RVL-CNT-01", address.encode())
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            pump()
            if fd in ready:
                for entry in Path("/sys/class/hidraw").glob("hidraw*"):
                    if address in (entry / "device/uevent").read_text().lower():
                        return fd, Path("/dev") / entry.name
        raise RuntimeError(f"Missing virtual controller {address}")

    def drop(fd):
        del devices[fd]
        for seen in (ready, streaming):
            seen.discard(fd)
        leds.pop(fd, None)
        os.close(fd)

    def send(fd, pressed=False, tilted=False):
        data = bytes([0x33, 0, 12 if pressed else 0, 170 if tilted else 128, 128, 154,
                      0xD0, 0x80, 0x54, 0x30, 0x80, 0x64] + [255] * 6)
        os.write(fd, struct.pack("<IH", 12, len(data)) + data)

    with contextlib.ExitStack() as cleanup:
        cleanup.callback(lambda: [os.close(fd) for fd in devices])
        named, path = add(1)
        auto, _ = add(2)
        # Ask for auto first. The named device must still belong to P2.
        child = cleanup.enter_context(subprocess.Popen([probe, "--check-wiimote", "auto", path]))
        cleanup.callback(lambda: child.kill() if child.poll() is None else None)
        deadline = time.monotonic() + 27
        while streaming != {auto, named} and time.monotonic() < deadline and child.poll() is None:
            pump()
        if leds.get(named) != 0x20 or leds.get(auto) != 0x10:
            raise RuntimeError(f"Named device lost its slot: {leds}")
        for _ in range(15):
            send(auto)
            send(named)
            pump()
        drop(named)
        other, reused = add(3)
        if reused != path:
            raise RuntimeError(f"Test requires device number reuse ({path} vs {reused})")
        named, moved = add(1)
        reports = 0
        while child.poll() is None and time.monotonic() < deadline:
            pump()
            if other in streaming:
                raise RuntimeError("An unrelated controller took the missing slot")
            send(auto, reports > 10, reports > 15)
            if named in streaming:
                send(named, reports > 10, reports > 15)
                reports += 1
        if child.poll() != 0 or leds.get(named) != 0x20 or not reports:
            raise RuntimeError(f"Failed to reclaim {moved}: exit={child.poll()}, LEDs={leds}")
        print(f"Reclaimed P2 on {moved} after {path} changed owner", flush=True)


if __name__ == "__main__":
    probe = Path(sys.argv[1]).resolve(strict=True)
    check_remote(probe, 0x0306, "Nintendo RVL-CNT-01")
    check_remote(probe, 0x0330, "Nintendo RVL-CNT-01-TR")
    check_remote(probe, 0x0306, "Nintendo RVL-CNT-01", nunchuk=True)
    check_remote(probe, 0x0330, "Nintendo RVL-CNT-01-TR", nunchuk=True)
    check_reclaim(probe)
