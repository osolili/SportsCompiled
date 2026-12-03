# SportsCompiled

A native PC port of Wii Sports, built with static recompilation.

No Nintendo code, assets, or disc image belong in this repository. You supply your own dump, on your own machine. The first target is Wii Sports USA Revision 1; there is no playable build yet. See [STATUS.md](STATUS.md) and the [port plan](docs/port-plan.md).

## Name

SportsCompiled sits next to [Wiicompiled](https://github.com/patchzyy/Wiicompiled) (Mario Kart Wii) and [ResortCompiled](https://github.com/redluigi323/ResortCompiled) (Wii Sports Resort). The local working folder can keep another name. This repository is SportsCompiled.

## What is committed

This repository holds our scripts, patches, docs, and project config. It does not hold copies of upstream projects. Candidate versions and references are recorded in [deps.lock](deps.lock). Checkouts belong in ignored `third_party/`; changes to those tools belong in `patches/`.

The disc image stays in a folder outside this repository. `work/` is ignored and holds extracts and generated translation output. See [publishing safely](docs/publication.md) before committing or pushing.

## Layout

```
AGENT.md                 operating notes, including the original brief
README.md                this file
STATUS.md                where the work stands
deps.lock                pinned build candidates and research references
.githooks/               opt-in local publication checks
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
- [patchzyy/aurora-wiicompiled](https://github.com/patchzyy/aurora-wiicompiled), the graphics backend fork pinned by WiiCompiled
- [encounter/decomp-toolkit](https://github.com/encounter/decomp-toolkit), the analyzer those projects use

## License

No license is chosen yet. WiiCompiled is GPL-3. Code taken from it stays under that license.
