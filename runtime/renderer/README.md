# Aurora graphics on Linux

This opt-in project builds the Aurora checkout in [`deps.lock`](../../deps.lock).
It needs a current C++ toolchain, CMake 3.28 or later, Ninja, X11 development
files and a driver that can present Vulkan or OpenGL ES 3.1 to X11.
Mesa software drivers also work under Xvfb. The pixel tests run
independently of any disc, assets or translated code.

From the repository root, with Aurora at
`third_party/wiicompiled/aurora-main` (or set `SPORTS_AURORA_SOURCE_DIR`):

```sh
build="$PWD/work/rspe01_01/renderer-build"
cmake -S runtime/renderer -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$build" --target aurora-smoke --parallel
SDL_VIDEODRIVER=x11 SDL_AUDIODRIVER=dummy \
  timeout -k 2s 100s xvfb-run -a -s '-screen 0 800x600x24 -nolisten tcp' \
  ./play.sh check-graphics "$build/smoke-output"
```

The test draws a blue left half and red right half of a triangle in two
draws. The next frame copies the display buffer, then draws green. Both
frames finish offscreen. The third presents the retained copy. The X11
check looks for blue and red in the presented pixels. It detects lost
framebuffer contents, the wrong display copy and stale per-draw offsets.
The two draws translate different position matrix slots (7 and 5). Slot
zero would put both off screen. The direct, indexed and lit variants must
produce the same image. Indexed positions have a 15-byte stride and cross
word and texture row boundaries. The lit variant uses signed 16-bit positions,
packed colors, a 16-bit index spanning two words and nonconsecutive light
slots. Its second draw changes which lights contribute. See
`smoke-output/{direct,indexed,lit}/aurora-smoke.png`.

## Raspberry Pi graphics

On a Pi 4 or Pi 5 the launcher uses OpenGL ES by default. The pinned Dawn Vulkan
backend [requires device features](https://github.com/encounter/dawn/blob/1155e0ed531126f33a1279afa029349651ca1c93/src/dawn/native/vulkan/PhysicalDeviceVk.cpp#L231-L265)
that the V3DV driver in [Mesa 25.0.7](https://archive.mesa3d.org/mesa-25.0.7.tar.xz)
does not expose. See `src/broadcom/vulkan/v3dv_device.c` for the dynamic
descriptor array indexing flags on both GPUs and the additional restriction
on full 32-bit draw indices on Pi 4. The ES path uses
`libEGL.so.1`. See [Mesa's V3D notes](https://docs.mesa3d.org/drivers/v3d.html).
Check for hardware acceleration in the log. CPU drivers can pass a pixel
test while running too slowly to play.

Set `SPORTS_GPU=auto|gles|vulkan` to compare adapters. Other machines use
`auto` by default. Aurora stores Vulkan and OpenGL ES pipeline descriptions
in separate cache files because the two backends use different vertex layouts.
`SPORTS_EFB=native` fixes the guest framebuffer scale
at one, the Pi 4 and 5 default. `SPORTS_EFB=auto` follows the display scale.
The default presentation mode waits for vertical sync. `--uncapped` and
`SPORTS_VSYNC=0` are useful when measuring throughput. Use
`SPORTS_VSYNC=1` to force synchronization.

## Changes applied at build time

CMake patches a build-tree copy of the pinned checkout.

- OpenGL ES can have no vertex-stage storage buffers. The word texture
  patches use 2048-wide R32Uint textures for vertex bytes and indexed
  arrays. Aligned words take a single fetch. Unaligned loads assemble
  them from adjacent words. For 16-bit vertex components the generator
  groups consecutive values so that a three-component position needs
  two word reads when aligned to a halfword. The draw patches bind a second
  dynamic uniform offset for per-draw data.
- For OpenGL ES, records of up to 16 bytes use native `Uint8x4`
  vertex inputs for matrix numbers and array indices. Pad the end of
  each record to a word boundary while staging. A two-byte index can
  cross an attribute boundary. Direct data still uses the word texture,
  so the encoder copies the same published range to both resources.
  Lines and points expand from two endpoints or a center vertex and
  use the original unpadded texture path. The Vulkan path stays unchanged.
- When staging indexed vertex arrays for OpenGL ES, convert aligned
  16-bit components and 32-bit floats to host byte order once. Keep
  colors, odd strides and already converted arrays on their existing
  paths. A change in component width invalidates the cached range.
- `MatrixLayout` keeps the shader and uniform writer in sync. For draws
  with a single position matrix, upload the current position and normal
  plus the fixed texture transforms used by the shader. Preserve separate
  fixed texture references even when they point at a position slot. With
  per-vertex matrix indices, retain all 20 shared slots and 10 normals.
  Upload only the referenced post-transforms in both cases.
- The light mask participates in the pipeline key. The uniform writer
  packs only the lights referenced by the active color channels, alpha
  channels and emboss transforms. The shader uses the same slot table
  and preserves GX light order. Changes to a light's data still update
  the uniforms without needing a new shader.
- The bridge coalesces indexed array spans before submitting a FIFO
  batch. The staging patches allocate three 73 MiB slots with 4 MiB
  for indices and 16 MiB for storage in each. Bowling with sound can
  exceed 2 MiB of indices.
- The bridge filters repeated direct XF register writes. Matrix and
  light memory, viewport and projection packets still pass through.
  BP and CP writes invalidate shared registers. The filter sees the
  same command order as the renderer, including display lists.
- The EFB and presentation patches keep guest contents across host
  frames, submit offscreen draws and retain the pending XFB. The
  presentation worker timestamps completed swaps for the timing log.
- The viewport patches align the bias with the retail SDK at 342.0.
  The TEV patch tracks color and alpha separately when a stage reads
  one component while overwriting the other.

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
Add `--keyboard` to use the [desktop Wii Remote controls](../../docs/startup-probe.md#use-real-wii-remotes-and-desktop-controls).
`--preview-title` is a diagnostic that uses the game's embedded framebuffer at
the VI handoff. The standalone smoke does not compile, link, or run the game.
Set `SPORTS_BUILD_AURORA_SMOKE=OFF` to configure the startup target without
the X11 capture fixture. The pinned Aurora uses its Dolphin host VI for
framebuffer sizing and aspect ratio; the probe still emulates Wii VI.
