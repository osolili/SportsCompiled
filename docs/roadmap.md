# December 2027 goal

Bring a Raspberry Pi to a friend's house, plug it into the TV, connect six Wii Remotes and play three-on-three Tennis at **60 displayed FPS** with sound. Run ordinary doubles and all five sports on the same 64-bit Raspberry Pi OS installation with a powered IR bar. Start with a Pi 4. Keep the rules for the extra players editable in C++ across fresh translations of the local USA Revision 1 extract.

These are planning targets. [Status](../STATUS.md) records what has actually passed.

| Target | SportsCompiled | WiiSportsSixPlayerTennis |
| --- | --- | --- |
| March 2027 | Get a Pi 4 baseline for all five sports. Confirm hardware graphics and audio output, then compare drawing every frame and every other frame. | Run a complete six-player demo on the same Pi. Check that the middle players stay visible in both orientations and that each position can return a shot. |
| June 2027 | Reduce the largest measured costs. Verify real pairing, IR menus, motion with the camera off the bar and Boxing with a Nunchuk. | Test six real remotes on the same radio. Verify simultaneous swings, a lost connection, reclaiming the missing seat and resuming the same point. |
| September 2027 | Play each sport through results, save, reopen and play again. Measure performance after the board has been under load for 30 minutes. | Finish a rotating best-of-five with six people. Check serving, changes of end, handoffs, lobs, results and rematches. Compare frame timing against doubles. |
| December 2027 | Repeat on a fresh Pi installation from the player's own dump. Record reproducible steps, measurements and limitations. | Have six people start a match from the TV, return shots at all three depths on both teams and launch ordinary doubles again. |

## What counts as playable

- Target the original 59.94 Hz game speed with one new image per update. Count only completed presentations. Keep the optional 30 FPS mode for slower setups and report its results separately. Check both the 640 × 480 window and fullscreen TV output with sound. Report elapsed play time, displayed frames per second, median and 95th-percentile intervals, long stalls and audio gaps. Compare identical scenes and settings, with cold starts separate from repeat runs.
- Pair each Wii Remote, point at the IR bar, select a game and play points. Check that motion still registers when a swing takes the IR dots out of view. Record whether players can consistently time hits.
- Record the Pi model, OS, driver, display and controller setup. Emulation checks ARM64 compatibility. Only measurements on the physical board establish Pi frame rate and radio reliability.
- Keep the [stock checks](startup-probe.md) runnable without the mod. Keep disc files, translated source, game binaries, saves and captures local.
