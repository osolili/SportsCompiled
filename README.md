# SportsCompiled

A native PC port of Wii Sports, built with static recompilation.

The first target is Wii Sports USA Revision 1 (`RSPE01_01`) on Linux x86-64. The native probe completes a scripted one-player Tennis Single Game, scores a scripted Bowling roll, and reaches the Baseball and Golf scenes. You supply your own disc dump. Nintendo code, extracted assets, and disc images stay on your machine.

The [Raspberry Pi 4 guide](docs/raspberry-pi-4.md) covers the ARM64 build, Tennis and Bowling checks, and frame timing on 64-bit Raspberry Pi OS. The [Wii Remote guide](docs/wii-remotes-linux.md) covers Bluetooth pairing, device permissions and testing the IR bar before launching the game.

To try the port without a controller, follow the [local build instructions](docs/port-plan.md#reproduce-the-local-translation), then use the [keyboard and mouse controls](docs/startup-probe.md#use-real-wii-remotes-desktop-and-phone-dsu-controls) or run a [scripted Bowling roll](docs/startup-probe.md#check-a-bowling-roll). See [STATUS.md](STATUS.md) for tested milestones.

## What is committed

This repository holds our scripts, patches, docs, and project config. It does not hold copies of upstream projects. Candidate versions and references are recorded in [deps.lock](deps.lock). Checkouts belong in ignored `third_party/`; changes to those tools belong in `patches/`.

The disc image stays in a folder outside this repository. `work/` is ignored and holds extracts and generated translation output.

## Layout

```
AGENT.md                 technical project notes
README.md                this file
STATUS.md                where the work stands
deps.lock                pinned build candidates and research references
patches/                 our diffs against upstream tools
scripts/                 setup, extract, and build
runtime/startup_probe/   headless native startup checkpoint
projects/wii-sports/     translator config that contains no game bytes
docs/                    research notes
third_party/             gitignored upstream checkouts
work/                    gitignored extract and generated output
```

## Upstreams

These are references. Their source trees are not part of this repository.

- [patchzyy/Wiicompiled](https://github.com/patchzyy/Wiicompiled), the Wii static-recompilation toolchain and runtime
- [redluigi323/ResortCompiled](https://github.com/redluigi323/ResortCompiled), the Wii Sports Resort port, as the pattern for how a game repo uses WiiCompiled
- [doldecomp/ogws](https://github.com/doldecomp/ogws), the matching decompilation of Wii Sports
- [patchzyy/aurora-wiicompiled](https://github.com/patchzyy/aurora-wiicompiled), the graphics backend fork pinned by WiiCompiled
- [encounter/decomp-toolkit](https://github.com/encounter/decomp-toolkit), the analyzer those projects use

## License

SportsCompiled's original source and documentation are licensed under
[GNU GPL version 3 only](LICENSE) (`GPL-3.0-only`). Upstream code retains
its own license and notices, including WiiCompiled (GPLv3) and Aurora (MIT).

This license does not cover Nintendo's game code, assets, or disc data.
Keep your disc dump, extracts, and game-derived build output local.
