# First port milestone: USA Rev 1

The initial target is the original Wii Sports, USA Revision 1 (`RSPE01_01`).
The local WBFS reports disc ID `RSPE01` and revision `1`. Its `sys/main.dol`
matches the SHA-1 in [ogws's build manifest](https://github.com/doldecomp/ogws/blob/e5a4d369011062fe243aa63f6c2e2853854c395d/config/RSPE01_01/build.sha1).
That verifies the executable, not every file in the dump.

## What we can reuse

| Upstream | How we use it |
| --- | --- |
| [WiiCompiled](https://github.com/patchzyy/Wiicompiled) | Try its generic DOL translator as-is; assess which parts of its native Wii runtime are portable. Its Mario Kart Wii addresses are not ours. |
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
`r2=0x804C7A20`. The [draft translator manifest](../projects/wii-sports/rspe01_01.yml)
records those bases and the verified DOL's SHA-256.

## What still needs to be built

1. Install a supported .NET 8 SDK and build the pinned WiiCompiled CLI.
   Run `info` against the draft manifest, then try
   `translate-recursive 0x80006124 --project projects/wii-sports/rspe01_01.yml`.
   Check for unsupported instructions or unresolved calls. Build a local
   function map from verified `ogws` symbols if discovery needs it.
2. Audit runtime hooks for that revision. Start with memory, startup/OS,
   timing, and file access, followed by graphics, audio, saves, and input.
   The first native milestone is reaching the title screen reliably.
3. Validate gameplay with the core runtime. Add LAN phone input via DSU /
   Cemuhook only after the Wii Remote behavior works in the port. DSU packet
   compatibility alone does not reproduce Wii Remote pointing, motion, or
   extension behavior; validate those features on hardware and a phone app.
