# SportsCompiled

A native PC port of Wii Sports, built with static recompilation.

No Nintendo code, assets, or disc image belong in this repository. You supply your own dump, on your own machine. Setup has not been written yet. See [STATUS.md](STATUS.md).

## Name

SportsCompiled sits next to [Wiicompiled](https://github.com/patchzyy/Wiicompiled) (Mario Kart Wii) and [ResortCompiled](https://github.com/redluigi323/ResortCompiled) (Wii Sports Resort). The local working folder can keep another name. This repository is SportsCompiled.

## What is committed

This repository holds our scripts, patches, docs, and project config. It does not hold copies of upstream projects. A setup script, once it exists, will clone those projects at pinned commits into `third_party/`, which git ignores. The pins will live in [deps.lock](deps.lock). Our changes to those tools will live in `patches/`.

The disc image stays in a folder outside this repository. `work/` is for extraction and generated translation output, and it is gitignored.

## Layout

```
AGENT.md                 operating notes, including the original brief
README.md                this file
STATUS.md                where the work stands
deps.lock                pinned upstream commits (none pinned yet)
patches/                 our diffs against upstream tools
scripts/                 setup, extract, and build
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
- [encounter/aurora](https://github.com/encounter/aurora), the GameCube and Wii graphics layer WiiCompiled uses
- [encounter/decomp-toolkit](https://github.com/encounter/decomp-toolkit), the analyzer those projects use

## License

No license is chosen yet. WiiCompiled is GPL-3. Code taken from it stays under that license.
