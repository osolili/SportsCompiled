# Raspberry Pi roadmap

The target is three-on-three Tennis on a Raspberry Pi 4 with six Wii Remotes, TV audio and **60 displayed FPS**. The same 64-bit Raspberry Pi OS installation should run all five sports, including ordinary doubles, with a powered IR bar. The six-player rules should stay editable in C++ across fresh translations of the local USA Revision 1 extract.

## Milestones

[Status](../STATUS.md) records completed tests and measurements.

| Milestone | SportsCompiled | WiiSportsSixPlayerTennis |
| --- | --- | --- |
| 1. Pi 4 baseline | Measure all five sports on a Pi 4. Confirm hardware graphics and audio output, then compare drawing every frame and every other frame. | Run a complete six-player demo on the same Pi. Check that the middle players stay visible in both orientations and that each position can return a shot. |
| 2. Performance and input | Optimize the largest measured bottlenecks. Verify pairing, IR menu navigation, motion when the bar is out of view and Boxing with a Nunchuk. | Test six physical remotes on one Bluetooth radio. Check simultaneous swings, then disconnect one remote, reclaim its seat and resume the same point. |
| 3. Sustained play | Play each sport through results, save, reopen and play again. Measure performance after the board has been under load for 30 minutes. | Finish a rotating best-of-five with six people. Check serving, changes of end, handoffs, lobs, results and rematches. Compare frame timing against doubles. |
| 4. Fresh installation | Repeat the tests on a fresh Pi installation using the player's own dump. Document the steps, measurements and limitations. | Start a six-person match from the TV, return shots at all three depths on both teams and launch ordinary doubles again. |

## What counts as playable

- Target the original 59.94 Hz game speed with one new image per update. Count only completed presentations. Keep the optional 30 FPS mode for slower setups and report its results separately. Check both the 640 × 480 window and fullscreen TV output with sound. Report elapsed play time, displayed frames per second, median and 95th-percentile intervals, long stalls and audio gaps. Compare identical scenes and settings, with cold starts separate from repeat runs.
- Pair each Wii Remote, point at the IR bar, select a game and play points. Check that motion still registers when a swing takes the IR dots out of view. Record whether players can consistently time hits.
- Record the Pi model, OS, driver, display and controller setup. Emulation checks ARM64 compatibility. Only measurements on the physical board establish Pi frame rate and radio reliability.
- Keep the [stock checks](startup-probe.md) runnable without the mod. Keep disc files, translated source, game binaries, saves and captures local.
