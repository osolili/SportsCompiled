# Status

## 2026-12-03

`--check-tennis-match` selects **Single Game** with the scripted Wii Remote
and reaches on-court play. `--check-tennis-serve` tosses with A, releases it,
then verifies a motion-classified human swing made racket/ball contact.
`--check-tennis-point` continues from serve contact through the rally until
the retail game awards a point (`0-1`) and returns to court play.
`--check-tennis-game` re-serves between points until the retail game finishes
a Single Game (`3-0`, `0-4`) and enters the results phase (`phase 12`).
All four checks passed headless and with Aurora presentation (`--render --audio`).
With `SDL_AUDIODRIVER=disk`, `--check-tennis-game --render --audio` also
confirmed non-silent stereo PCM streaming through the full Tennis match to
results. Patching Aurora's viewport bias from `340.0f` to `342.0f` resolved the
court's top-left rectangular rendering artifact, and deduplicating per-slot
`GX_AURORA_LOAD_ARRAYBASE` packets in the Aurora bridge prevented the 128 MiB
staging overflow. Physical speaker output during gameplay is not yet tested.

A non-blocking Cemuhook DSU (`v1001`) UDP receiver (`--dsu [HOST[:PORT]]`,
default `127.0.0.1:26760`, slot `0`) now feeds Wii Remote buttons, pointer
(touchpad or Right Stick), and accelerometer bytes into IOS Bluetooth for LAN
phone apps such as `WiiMoteDSU`. Unit and loopback UDP tests verify packet
decoding and probe handshake; physical phone Wi-Fi pairing on LAN and
multi-device play remain unverified on this workstation.

## Next goals

1. Validate Bowling, Baseball, Golf, Training, and Rematch end-to-end on the
   new `--all-functions` (`14,161`-function) probe build and fix any newly
   reached MMIO/HLE/GX gaps.
2. Enable PipeWire/PulseAudio support in the Aurora SDL3 build so desktop
   speaker audio works out of the box (interactive `--render --audio` now
   falls back cleanly to muted play if ALSA/audio device open fails).
3. Verify `--dsu` against a physical phone running `WiiMoteDSU` and add
   gyroscope-to-IR pointing plus axis calibration options.
4. Persist virtual NAND / Wii Sports save files to disk rather than skipping
   save creation every launch.
5. Support multiple Wii Remotes (`2P-4P`) and Nunchuk extension reporting in
   IOS Bluetooth HLE (needed for Boxing and multiplayer).

The static probe's `--check-tennis-scene` drives a synthetic Wii Remote
through one-player selection and reaches the retail Tennis scene.
`--check-tennis-swing` verifies that retail KPAD reads rest, a synthetic
accelerometer impulse, and a return to rest. With Aurora, the check also
presented the court's “Choose positions and press A” screen. Space or
right-click sends the on-court sweep in desktop mode.

The [native startup probe](docs/startup-probe.md) can mount a local USA Revision 1 data partition, load real disc data through `/dev/di`, and complete the first iteration of translated `mainLoop` (`0x801838F8`). The no-disc check still verifies startup through `OSInit`, `__init_user`, and `main`'s framework initialization before stopping at the disc handoff.

With a disc mounted, `--check-title-scene` verifies that the retail title scene's translated enter and draw return for the same object. The game also reads its title music stream. GX records display lists into guest RAM and decodes complete packets on replay.

The [optional Aurora build](runtime/renderer/README.md) shows the real title artwork and A+B prompt through GX display copy and guest VI (`--render`), verified by X11 pixel capture under Xvfb. Wii Sports copies the EFB at the start of the next guest frame; preserving EFB contents across host frames fixes the black XFB. A two-frame synthetic pixel test covers this behavior without a disc.

`--check-title-audio WAV` captures two seconds of 32 kHz stereo title music from guest AX output through AI DMA. Both channels matched the local disc's BRSTM samples after alignment. `--check-audio-dma` remains the short timing check for recurring AX lists and AID interrupts. The mixer is a dry stereo implementation.

The Aurora build now plays live title audio through SDL with `--render --audio`. The bounded playback check passed with the SDL disk driver and the default ALSA route to PipeWire's virtual sink. The disk output matched the independently verified guest DMA capture after resampling. Physical speaker output was not tested.

`--check-remote-buttons` pairs one scripted Wii Remote through IOS Bluetooth and verifies neutral, A+B press, hold and release in retail WPAD/KPAD. `--check-sports-menu` navigates both first-run save prompts with D-pad and A, then verifies that the retail sports menu enters and draws. With `--render`, it also verifies the menu's GX display copy reaches the guest-selected XFB. This uses a virtual NAND and does not verify real save files, physical input or gameplay.

`--render --keyboard` now accepts desktop keyboard and mouse input through the same guest Wii Remote path. X11 input and pixel captures verified the D-pad highlight, pointing, one-player Tennis setup, Single Game start, `Z` toss, `Space` serve swing, and a completed point (`2nd Bounce`) with `--render --audio --keyboard` (`SDL_AUDIODRIVER=dummy`). `--check-player-select` repeats the menu-to-player-selection transition headless or through the normal VI handoff. Live audio is verified at the title with SDL's disk driver and ALSA; speaker output during Tennis is not yet tested.

## 2026-12-02

Repository created as **SportsCompiled**. Upstream candidates and reference revisions are pinned. The first target is Wii Sports USA Revision 1 (`RSPE01_01`).

Verified `sys/main.dol` from a local dump against the `ogws` checksum. The pinned WiiCompiled CLI built without changes on .NET 10. The strict entry-point-only translation emitted 2,224 functions; adding the revision's `ogws` symbols raised that to 14,161. The translator emitted a runtime configuration, a data initializer, and a 72-shard CMake graph without Mario Kart Wii runtime hooks.

The [native startup probe](docs/startup-probe.md) calls the translated `__start` on Linux x86-64. With aliased MEM1/MEM2 backing, [Wii boot state](runtime/hw/wii_boot_state.h), [the Processor Interface](runtime/hw/processor_interface.h), [interrupt controllers](runtime/hw/interrupt_controllers.h), [DSP](runtime/hw/dsp_controller.h), [MI](runtime/hw/mi_controller.h), [EXI/SRAM](runtime/hw/exi_controller.h), [SI](runtime/hw/si_controller.h), and [Starlet / IOS kernel HLE](runtime/hle/ios_kernel.h) implemented and unit-tested, `__start` (`0x80006124`) now completes all of `OSInit` (`IPCCltInit`, `__OSInitSTM`, `SCInit`, `SCCheckStatus`, `__OSInitNet`, `DVDInit`, `DVDInquiryAsync`, `__OSStartPlayRecord`) and `__init_user` (executing all 119 global C++ constructors), reaching the translated game's `main` (`0x80183EE4`). This is a headless checkpoint, not a playable build.

The dump stays outside this repository; game-derived C++ and data stay in ignored `work/`.

Smartphone Wii Remote support (DSU / Cemuhook, including WiiMoteDSU) waits until the core port is in place.

Next step: link `main` (`0x80183EE4`) and bring up disc access, graphics (VI/GX), and audio subsystems toward reaching the title screen.
