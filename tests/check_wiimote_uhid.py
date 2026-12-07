"""Run the built probe against two simulated Bluetooth HID devices in an isolated Linux VM.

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


def create_remote(fd, product, name):
    # A minimal vendor-defined HID descriptor declaring the reports used here.
    descriptor = bytearray.fromhex("06 00 ff 09 01 a1 01 15 00 26 ff 00 75 08")
    outputs = {0x11: 1, 0x12: 2, 0x13: 1, 0x15: 1, 0x16: 21, 0x17: 6, 0x1A: 1}
    for report, length in outputs.items():
        descriptor.extend([0x85, report, 0x09, 1, 0x95, length, 0x91, 2])
    descriptor.extend(bytes.fromhex("85 33 09 01 95 11 81 02 c0"))
    header = struct.pack("<I128s64s64sHHIIII", 11, name.encode(), b"test", b"02:00:00:00:00:01",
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


def check_remote(probe, product, name):
    fd = os.open("/dev/uhid", os.O_RDWR | os.O_NONBLOCK)
    try:
        create_remote(fd, product, name)
        # Accept only this device. Exercise auto-discovery in a VM without other remotes.
        with subprocess.Popen([probe, "--check-wiimote"]) as child:
            try:
                extended_ir = streaming = False
                samples = 0
                deadline = time.monotonic() + 40
                while child.poll() is None and time.monotonic() < deadline:
                    if select.select([fd], [], [], 0.02)[0]:
                        output = read_output(fd)
                        if output.startswith(bytes.fromhex("16 04 b0 00 33 01 03")):
                            extended_ir = True
                        if output == bytes.fromhex("12 04 33"):
                            streaming = True
                    if extended_ir and streaming:
                        # Tilt after several reports, simulating a visible bar and a held A+B.
                        accel_x = 128 if samples % 10 < 5 else 168
                        data = bytes([0x33, 0, 12, accel_x, 128, 154, 0xD0, 0x80, 0x54, 0x30, 0x80, 0x64]
                                     + [255] * 6)
                        os.write(fd, struct.pack("<IH", 12, len(data)) + data)  # UHID_INPUT2
                        samples += 1
                if child.poll() != 0 or not samples:
                    raise RuntimeError(f"{name}: exit={child.poll()}, IR mode={extended_ir}, samples={samples}")
                print(f"{name}: received setup commands and passed the input check", flush=True)
            finally:
                if child.poll() is None:
                    child.kill()
    finally:
        os.close(fd)  # Destroy the device and release its hidraw node.


if __name__ == "__main__":
    probe = Path(sys.argv[1]).resolve(strict=True)
    check_remote(probe, 0x0306, "Nintendo RVL-CNT-01")
    check_remote(probe, 0x0330, "Nintendo RVL-CNT-01-TR")
