# SportsCompiled

A native PC port of Wii Sports, built with static recompilation.

The target is Wii Sports USA Revision 1 (`RSPE01_01`) at 60 FPS on a Raspberry Pi 4 with real Wii Remotes and a powered IR bar. Linux x86-64 is the development platform. Scripted checks play a Tennis Single Game, score a Bowling roll, hit a baseball, take a golf shot and land a punch in Boxing. A separate build adds three-on-three Tennis. The ARM64 builds have run in emulation. Frame rate, Bluetooth and HDMI sound still need testing on a physical board.

Supply your own disc dump. Keep Nintendo code, extracted assets, binaries and the private transfer archive on your own machines.

For a first test, use [Raspberry Pi OS with three Wii Remotes](docs/pi-first-game.md). The [Raspberry Pi 4 and 5 guide](docs/raspberry-pi-4.md) covers the ARM64 bundle, graphics checks, TV setup and frame timing. The [Wii Remote guide](docs/wii-remotes-linux.md) covers Bluetooth pairing, device permissions, IR and Nunchuk checks.

The [December 2027 goal](docs/roadmap.md) covers finishing the port and supporting a separate six-player Tennis mode while keeping doubles playable.

For a 64-bit Ubuntu laptop connected to a TV, follow the [stock Ubuntu setup](docs/startup-probe.md#play-stock-on-an-ubuntu-tv). It covers the local build, HDMI output and Wii Remote checks. See [STATUS.md](STATUS.md) for tested milestones.

## Play from a configured checkout

With the local disc, translation, [renderer](runtime/renderer/README.md) and sibling `WiiSportsSixPlayerTennis` checkout available, build both games. Use `SIX_PLAYER_DIR` for a different checkout location.

```sh
./scripts/build-games.sh
./play.sh check-graphics
./play.sh test-tennis
./play.sh demo --rotate --fps
```

Use `./play.sh stock` for ordinary play or `./play.sh party` for six players with a TV menu. With three remotes, run `./play.sh party --players 3` to play Red against three computer players. Set the count to one to practice solo. Run `./play.sh --help` for the controller diagnostics and other sports. Use `./scripts/build-games.sh --stock` to build with only the SportsCompiled checkout.

From the Pi bundle, `./play.sh pi-test` plays a complete rotating match with sound and saves a report to `benchmarks/`. This step works without a Wii Remote. See the [first-game tutorial](docs/pi-first-game.md) for pairing, testing each swing and starting a match.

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
play.sh                  launcher for a built checkout or Pi bundle
runtime/startup_probe/   native startup, input, sound and graphics
runtime/renderer/        pinned Aurora integration and graphics tests
runtime/tennis/          editable Tennis rules and companion mod interface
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
