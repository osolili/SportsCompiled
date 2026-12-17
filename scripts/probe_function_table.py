"""Build the probe's dispatch list and optional unity shards in the private build tree."""

import argparse
import json
import re
from pathlib import Path


FUNCTION = re.compile(r"func_([0-9A-F]{8})")
ENTRY = re.compile(r"PROBE_FUNCTION\(([0-9A-F]{8}), func_\1\)(?:\s*//.*)?")
ALL_FPRS = 0xFFFFC000


def selected_functions(source):
    addresses = set()
    for line in source.splitlines():
        if not line.strip() or line.startswith("//"):
            continue
        match = ENTRY.fullmatch(line)
        if not match or match[1] in addresses:
            raise ValueError(f"invalid probe entry: {line}")
        addresses.add(match[1])
    if not addresses:
        raise ValueError("no probe functions selected")
    return addresses


def register_masks(metadata):
    masks = {}
    for function in metadata["functions"]:
        address = f"{function['entryPoint']:08X}"
        build = function["build"]
        if build["symbol"] != f"func_{address}" or address in masks:
            raise ValueError(f"invalid function metadata at {address}")
        mask = build.get("nonvolatileFprWriteMask", ALL_FPRS)
        if type(mask) is not int or mask < 0 or mask & ~ALL_FPRS:
            raise ValueError(f"invalid floating-point register mask at {address}")
        masks[address] = mask
    return masks


def update(path, content, newest_input=0):
    if not path.exists() or path.read_text() != content or path.stat().st_mtime_ns < newest_input:
        path.write_text(content)


def generate(mapped, output, selection):
    directory = (mapped / "functions").resolve()
    masks = register_masks(json.loads((mapped / "translation.json").read_text()))
    if selection:
        addresses = selected_functions(selection.read_text())
    else:
        addresses = {match[1] for file in directory.glob("func_*.cpp")
                     if (match := FUNCTION.fullmatch(file.stem))}
    if not addresses:
        raise ValueError("no translated functions found")
    addresses = sorted(addresses)
    table = []
    for address in addresses:
        if not (directory / f"func_{address}.cpp").is_file():
            raise ValueError(f"missing translated function at {address}")
        mask = masks.get(address, ALL_FPRS)
        table.append(f"PROBE_FUNCTION({address}, func_{address}, 0x{mask:08X}u)\n")

    output.mkdir(exist_ok=True, parents=True)
    update(output / ("subset_guest_functions.inc" if selection else "all_guest_functions.inc"),
           "".join(table))
    if selection:
        return

    shards = output / "unity_shards"
    shards.mkdir(exist_ok=True)
    for index in range(72):
        files = [directory / f"func_{addr}.cpp" for addr in addresses[index::72]]
        body = "".join(f'#include "{file}"\n' for file in files)
        newest = max((file.stat().st_mtime_ns for file in files), default=0)
        update(shards / f"unity_{index:02d}.cpp", body, newest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mapped", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--subset", type=Path)
    args = parser.parse_args()
    generate(args.mapped, args.output, args.subset)
