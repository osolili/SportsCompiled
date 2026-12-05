# Pinned Aurora graphics smoke (Linux)

This opt-in project builds the Aurora checkout in [`deps.lock`](../../deps.lock).
It needs a current C++ toolchain, CMake 3.28 or later, Ninja, X11 development
files and a Vulkan driver that can present to X11. Mesa's software Vulkan
driver works under Xvfb. No Wii Sports disc, assets, or translated code are
used by the smoke.

From the repository root, with Aurora at
`third_party/wiicompiled/aurora-main` (or set `SPORTS_AURORA_SOURCE_DIR`):

```sh
build="$PWD/work/rspe01_01/renderer-build"
cmake -S runtime/renderer -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --target aurora-smoke --parallel
SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy \
  timeout -k 2s 100s xvfb-run -a -s '-screen 0 800x600x24 -nolisten tcp' \
  "$build/aurora-smoke" "$build/smoke-output"
```

The fixture draws a red triangle in an unpresented host frame, then sends a raw BP
display-copy trigger at the start of the next frame before drawing a green
triangle. Both recordings finish offscreen. A third frame presents the
retained XFB, which must still contain the red triangle. The X11 pixel
check verifies both that host frame start preserves the EFB and that the
window displays the copied XFB, not the later EFB. The capture is written
to `smoke-output/aurora-smoke.png`. No game data is used.

The renderer applies five patches to a build-tree copy of the pinned Aurora
source without changing the checkout. `aurora-preserve-efb.patch` preserves
guest EFB contents across host frames. `aurora-skip-present.patch` submits
GX work offscreen when the game draws another scene before VI presents.
The pending XFB survives that submission, and the next scene gets fresh
staging space. `aurora-storage-budget.patch` raises
the per-frame index budget to 4 MiB for Bowling with audio and the GX
storage budget to 128 MiB as headroom alongside per-slot
`GX_AURORA_LOAD_ARRAYBASE` deduplication in `aurora_bridge.cpp`.
`aurora-viewport-bias.patch` and `aurora-gx-viewport-bias.patch` align
Aurora's viewport bias (`342.0f`) with the retail Wii SDK and Aurora's
scissor bias so partial EFB saves/restores do not shift by 2 pixels.

### Local tool and dependency reuse

The existing standalone Aurora build's populated `_deps` can provide the
same sources/prebuilt Dawn to this separate CMake graph, without fetching or
changing the Aurora checkout. The following uses the local x86-64 tools
and only the X11 development components present in their prefix. Use this
in place of the first `cmake` command above:

```bash
build="$PWD/work/rspe01_01/renderer-build"
deps="$PWD/work/rspe01_01/aurora-build/_deps"
gfx="$PWD/third_party/gfx-tools/root/usr"
gcc="$PWD/third_party/gcc15/root/usr"
clang="$gcc/lib/llvm-21/bin"
gcc_flags="--gcc-install-dir=$gcc/lib/gcc/x86_64-linux-gnu/15"
export PATH="$gfx/bin:$PATH"
export LD_LIBRARY_PATH="$gcc/lib/x86_64-linux-gnu:$gfx/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

dep_flags=()
for dep in abseil-cpp dawn_prebuilt fmt freetype imgui png sdl sqlite3 tracy xxhash zlib; do
  dep_flags+=("-DFETCHCONTENT_SOURCE_DIR_${dep^^}=$deps/$dep-src")
done
x11_flags=()
for ext in XCURSOR XDBE XFIXES XINPUT XRANDR XSCRNSAVER XSHAPE XSYNC XTEST; do
  x11_flags+=("-DSDL_X11_${ext}=OFF")
done
cmake -S runtime/renderer -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER="$clang/clang" -DCMAKE_CXX_COMPILER="$clang/clang++" \
  -DCMAKE_C_FLAGS="$gcc_flags" -DCMAKE_CXX_FLAGS="$gcc_flags" \
  -DCMAKE_PREFIX_PATH="$gfx" -DCMAKE_FIND_LIBRARY_SUFFIXES=.so \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
  -DSDL_WAYLAND=OFF -DSDL_X11=ON -DSDL_X11_SHARED=OFF \
  -DX11_X11_LIB=/usr/lib/x86_64-linux-gnu/libX11.so.6 \
  -DX11_Xext_LIB=/usr/lib/x86_64-linux-gnu/libXext.so.6 \
  "${dep_flags[@]}" "${x11_flags[@]}"
```

If needed, set `VK_DRIVER_FILES` to the Mesa lavapipe ICD manifest (e.g.
`/usr/share/vulkan/icd.d/lvp_icd.json`) when running under Xvfb. On a
desktop you can also run the binary on an unobscured X11 display.

### Linking the native startup probe

After configuring the CMake build above, use the same Clang and C++ standard
library for the startup probe. The build script compiles the translated
objects, passes their manifest to CMake, and links Aurora separately from the
normal headless executable. See the [startup probe guide](../../docs/startup-probe.md)
for the translation and local disc extraction commands.

```sh
bash scripts/build_startup_probe.sh --check --aurora-build "$build"
"$build/startup-probe" --disc-dir work/rspe01_01/disc --render
```

`--render` presents the retail title scene through the guest VI-selected XFB.
Add `--audio` to play guest DMA audio through the default SDL device. For
desktop sound, make sure CMake reports a usable SDL backend such as ALSA
or PipeWire; a build with only the disk and dummy drivers cannot play through
speakers. See the [title playback check](../../docs/startup-probe.md#play-live-title-audio).
Add `--keyboard` to use the [desktop Wii Remote controls](../../docs/startup-probe.md#use-desktop-controls).
`--preview-title` is a diagnostic that uses the game's embedded framebuffer at
the VI handoff. The standalone smoke does not compile, link, or run the game.
Set `SPORTS_BUILD_AURORA_SMOKE=OFF` to configure the startup target without
the X11 capture fixture. The pinned Aurora uses its Dolphin host VI for
framebuffer sizing and aspect ratio; the probe still emulates Wii VI.
