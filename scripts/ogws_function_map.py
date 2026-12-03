#!/usr/bin/env python3
"""Convert ogws symbol metadata into WiiCompiled discovery addresses."""

import argparse
from pathlib import Path
import re
import sys


SYMBOL = re.compile(r"(?P<name>\S+)\s*=\s*(?P<section>[^:\s]+):0x"
                    r"(?P<address>[0-9a-fA-F]{8});\s*//\s*(?P<attrs>.*)")
PADDING = re.compile(r"pad_\d+_[0-9a-fA-F]{8}_(?:init|text)")
CODE_SECTIONS = {".init", ".text"}


def function_addresses(lines):
    addresses = set()
    for line_number, raw in enumerate(lines, start=1):
        line = raw.strip()
        if not line or line.startswith("//"):
            continue
        match = SYMBOL.fullmatch(line)
        if not match:
            raise ValueError(f"unrecognized symbol on line {line_number}")
        if match["section"] not in CODE_SECTIONS:
            continue
        if "type:function" not in match["attrs"].split() or PADDING.fullmatch(match["name"]):
            continue
        address = int(match["address"], 16)
        if address % 4:
            raise ValueError(f"unaligned function address on line {line_number}")
        addresses.add(address)
    if not addresses:
        raise ValueError("no function symbols found in code sections")
    return sorted(addresses)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("symbols", type=Path, help="path to the pinned ogws symbols.txt")
    args = parser.parse_args()
    try:
        with args.symbols.open(encoding="utf-8-sig") as source:
            addresses = function_addresses(source)
        for address in addresses:
            print(f"{address:08X}")
    except (OSError, ValueError) as error:
        print(f"Function map generation failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
