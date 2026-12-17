# First port milestone: USA Rev 1

The initial target is the original Wii Sports, USA Revision 1 (`RSPE01_01`).
The local WBFS reports disc ID `RSPE01` and revision `1`. Its `sys/main.dol`
matches the SHA-1 in [ogws's build manifest](https://github.com/doldecomp/ogws/blob/e5a4d369011062fe243aa63f6c2e2853854c395d/config/RSPE01_01/build.sha1).
That verifies the executable, not every file in the dump.

## What we can reuse

| Upstream | How we use it |
| --- | --- |
| [WiiCompiled](https://github.com/patchzyy/Wiicompiled) | Built and ran its unmodified generic DOL translator; next, assess which parts of its native Wii runtime are portable. Its Mario Kart Wii addresses are not ours. |
| [ResortCompiled](https://github.com/redluigi323/ResortCompiled) | Reference for retargeting runtime hooks and organizing a port. It targets a different game; do not assume its hooks work unchanged. |
| [ogws](https://github.com/doldecomp/ogws) | Use symbol metadata for the exact Wii Sports revision to seed discovery and identify SDK functions. The matching decomp is a reference, not the native build. |
| [Aurora](https://github.com/patchzyy/aurora-wiicompiled) | Evaluate the graphics backend at the submodule revision pinned by WiiCompiled. |
| [decomp-toolkit](https://github.com/encounter/decomp-toolkit) | Verified extraction of `sys/main.dol`; use for local inspection as needed. |

[The lockfile](../deps.lock) records the reviewed revisions. WiiCompiled and
ResortCompiled declare GPL-3.0; check the license and notices before adopting
or distributing code. Keep the tool checkouts separate and fetch only what a
specific build step needs. Don't use leaked SDKs or firmware.

## Reproduce the local input check

Use your own dump and a copy of `dtk` matching the version and platform digest
in the lockfile. Run this from the repository root, with `DISC` pointing to
your local disc image and `DTK` pointing to the verified tool. The destination
is ignored by Git. Don't publish the executable or generated code.

```sh
umask 077
mkdir -p work/rspe01_01
"$DTK" disc info "$DISC"
"$DTK" vfs cp --no-decompress "$DISC:sys/main.dol" work/rspe01_01/
printf '%s  %s\n' 8bb422971b88b5551a37de98db69557df7b46637 \
  work/rspe01_01/main.dol | sha1sum --check
```

The DOL header gives the entry point (`0x80006124`). Its first branch calls
`__init_registers` (`0x80006290`), which sets `r13=0x804C5380` and
`r2=0x804C7A20`. The [translator manifest](../projects/wii-sports/rspe01_01.yml)
records those bases and the verified DOL's SHA-256.

## Reproduce the local translation

Check out the `wiicompiled` and `ogws` commits in [the lockfile](../deps.lock)
into `third_party/wiicompiled` and `third_party/ogws`. You don't need to run
their setup scripts or initialize WiiCompiled's graphics submodule for this
step. Install the SHA-512-verified .NET 10 SDK from the lockfile under
`third_party/dotnet-10.0.404` on Linux x86-64, or set `DOTNET` to the absolute
path to an equivalent .NET 10-only installation. The CLI still targets
`net8.0`; .NET 10 builds it without source changes and `--roll-forward Major`
runs it on the supported .NET 10 runtime. The .NET 8 runtime is out of support.

Run these commands from the repository root after verifying the DOL:

```sh
umask 077
export DOTNET_CLI_HOME="$PWD/third_party/dotnet-home"
export NUGET_PACKAGES="$PWD/third_party/nuget"
export DOTNET_CLI_TELEMETRY_OPTOUT=1
DOTNET="${DOTNET:-$PWD/third_party/dotnet-10.0.404/dotnet}"
CLI=third_party/wiicompiled/translator/src/Translator.Cli
PROJECT=projects/wii-sports/rspe01_01.yml
WORK=work/rspe01_01

"$DOTNET" build "$CLI/Translator.Cli.csproj" -c Release \
  --source https://api.nuget.org/v3/index.json
CLI="$CLI/bin/Release/net8.0/Translator.Cli.dll"
python3 scripts/ogws_function_map.py third_party/ogws/config/RSPE01_01/symbols.txt \
  > "$WORK/function-map.txt"
"$DOTNET" --roll-forward Major "$CLI" info --project "$PROJECT"
"$DOTNET" --roll-forward Major "$CLI" translate-recursive 0x80006124 \
  --project "$PROJECT" --threads 4 --bounded-ir \
  --output-metadata "$WORK/mapped/translation.json"
"$DOTNET" --roll-forward Major "$CLI" generate-data-init --project "$PROJECT"
```

For a translation-only CMake graph, use an empty native-source directory
so the translator does not pick up Mario Kart Wii's guest-address hooks:

```sh
mkdir -p "$WORK/native-stubs/src"
"$DOTNET" --roll-forward Major "$CLI" emit-build-shards --project "$PROJECT" \
  --base-metadata "$WORK/mapped/translation.json" \
  --base-functions-dir "$WORK/mapped/functions" \
  --native-source-dir "$WORK/native-stubs/src" \
  --out "$WORK/mapped/build_shards"
```

The strict entry-point-only pass emitted **2,224** functions. Using 14,121
`.init`/`.text` function addresses from `ogws`, excluding a padding symbol,
the strict mapped pass emitted **14,161** functions. The translator reported
2,229 reached in the initial walk and 11,932 seeded speculatively. The
translation-only build graph grouped them into **72** shards. The [native startup probe](startup-probe.md) builds a subset by default. Its
`--all-functions` build links all 72 shards for the multi-sport checks. The counts don't prove complete call
coverage or a working game. Generated C++ and the data initializer stay local.

Run `python3 -m unittest discover -s tests` for the converter tests, which
use no game data. If running WiiCompiled's upstream suite,
use a checkout whose absolute path does not contain `third_party`: one
Mario Kart Wii test excludes every source file below a directory of that name.

## Native title and player-selection checkpoint

The [native startup probe](startup-probe.md) displays the retail title
through GX display copy and the guest VI handoff. It captures the actual
title track from guest AX/AI DMA, plays it through the default SDL device
when requested, and reaches the retail sports menu using scripted buttons
through WPAD/KPAD. Desktop D-pad and mouse controls use the same path.
They were used to reach retail Tennis player selection, which also has
a scripted headless and rendered checkpoint. Scripted one-player setup
now reaches the Tennis scene, where a separate check verifies a synthetic
accelerometer impulse in retail KPAD output. The playback check verifies
the SDL stream at the title, not during gameplay.

The [scripted match, serve, point, and full-game checks](startup-probe.md#check-a-scripted-tennis-match-serve-point-and-game)
start a Single Game, verify a motion-driven human serve through the
retail racket/ball collision path, verify a completed point, and finish
the Single Game into the retail results screen (`phase 12`), with
SDL disk-driver audio verified through the rendered match.
X11 desktop input (`--render --audio --keyboard` with the dummy audio
driver) has also been verified through one-player setup, a serve, and
a completed point.

## Raspberry Pi 4

The [ARM64 port](raspberry-pi-4.md) targets 64-bit Raspberry Pi OS with a
physical Wii Remote, Bluetooth and a powered IR bar. Use `./play.sh benchmark`
to compare all five sports and six-player Tennis at 640 × 480 with sound.
Measure fullscreen play separately. The target is a new image for every
game update at 59.94 Hz. Validate this on a real TV with six physical
remotes, including a disconnect, a rematch and a return to ordinary doubles.

Keep the [stock Tennis checks](startup-probe.md#verify-native-tennis-ball-selection)
as a baseline. The port compares the editable C++ movement, ball selection,
prediction and shot velocity with the translation. The companion build adds
two player objects and six input slots through the separate mod interface.
See the [roadmap](roadmap.md) for hardware and gameplay milestones.
