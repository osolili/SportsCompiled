# Your first 3v3 match on Raspberry Pi OS

Use the Pi 4 or Pi 5, a TV or monitor and a keyboard. Three Wii Remotes let you play on Red against three computer players. One person can check all three remotes. The 3v3 game uses motion and buttons, so you can leave the IR bar at your friend's house for this test. The original game's pointer needs a powered IR bar.

## 1. Start with just the Pi

Use [Raspberry Pi OS (64-bit) with Desktop](https://www.raspberrypi.com/software/operating-systems/). The current Trixie desktop image has the Bluetooth tools and graphics libraries. Open Terminal **on the Pi desktop**. Check your existing system first.

```sh
dpkg --print-architecture
cat /proc/device-tree/model
echo
```

Look for `arm64`. This build needs a 64-bit OS. A 32-bit installation can report an ARM64 kernel and still show `armhf` here. If necessary, use a spare card for the 64-bit image. Keep your existing card intact.

Copy `sportscompiled-pi4.tar.gz` and `sportscompiled-pi4.tar.gz.sha256` into Downloads on the Pi. The archive includes your disc data. Keep both files private. If you unpacked the bundle already, open Terminal inside `sportscompiled-pi4` and skip the extraction step.

```sh
cd ~/Downloads
sha256sum -c sportscompiled-pi4.tar.gz.sha256
```

Continue when it prints `OK`.

```sh
tar -xzf sportscompiled-pi4.tar.gz
cd sportscompiled-pi4
./play.sh pi-test
```

The game plays a full match on its own. Keep the controller batteries for later. Listen for sound and watch the ball for stutters. Let the results screen close. The first run may take longer while the driver compiles shaders.

**If the desktop reports 30 or 50 Hz**, try **1920 × 1080 at 60 Hz** and run the test again. A 30 Hz TV mode can only show 30 distinct frames each second. On the current desktop, open Preferences → Control Centre → Screens, select the TV and change its resolution and frequency. See [Raspberry Pi display settings](https://www.raspberrypi.com/documentation/computers/configuration.html#configure-your-display).

- **60 FPS sample** means that this match met the timing and audio targets. Try the remotes. Use `./play.sh pi-test --minutes 30` later to test a warm board.
- **Below target** means the report will tell you which measurements missed. Try `./play.sh pi-test --half-rate` to check whether the Pi can draw 30 FPS while still processing motion and gameplay at 60 Hz.
- **Unverified setup** means to check the board, GPU or audio output. Look for V3D in the graphics line. Select the TV as the sound output in the desktop panel. A software renderer such as llvmpipe will be slow.
- **Incomplete** means the game could not finish the test. Try `./play.sh check-graphics` from Terminal on the Pi desktop. Check that the archive extracted completely with `sha256sum --quiet -c SHA256SUMS`.

The final line gives you the path to **summary.json**. That's the small file to share with the developer, along with whether you heard sound and saw any stutter. The report includes the board model, driver, screen size, frame timing, sound counters and available temperature and power readings. Include any Pi firmware warnings when you share the results. The test cannot measure what actually came out of your TV. Keep the game files and saves private.

**No sound?** Select your TV as the sound output in the desktop panel, set a comfortable volume and run `./play.sh check-audio`. Listen for a low tone on the left and a higher one on the right. If you hear both, rerun `./play.sh pi-test`. If the sound driver fails to start, try `SDL_AUDIODRIVER=pulseaudio ./play.sh check-audio`. Use the same prefix on your game command if that works.

## 2. Pair three Wii Remotes

Turn on Bluetooth from the desktop panel. Use fresh batteries. Leave the Wii console off and open the battery covers so you can reach the **red SYNC button**. Run the setup command once. It installs any missing BlueZ tools and gives your active desktop session access to supported Wii Remotes.

```sh
sudo sh scripts/setup-wiimotes.sh
```

Reconnect previously connected remotes after that first setup. Run every command below as your usual desktop user.

```sh
./play.sh pair 3
```

1. For a **new** remote, tap the red SYNC button on just that remote. Its four lights should blink. Use red SYNC for a lasting pairing. The 1 + 2 shortcut is temporary.
2. Look for `Nintendo RVL-CNT-01` or `Nintendo RVL-CNT-01-TR` in Terminal. When you recognize the remote, type `y` and press Enter. BlueZ handles the PIN. If you get a PIN prompt, cancel, restart the helper and try red SYNC again.
3. Wait until the helper reports the remote ready. Repeat with the second and third remotes, one at a time. The helper only counts connected controllers that Linux has made available to your account.
4. **Next time**, press A to wake each paired remote. Check with `./play.sh pair --status`. Run `./play.sh pair 3` again if any are missing. The helper leaves existing pairings in place.

For missing devices, permission errors, multiple radios or a pairing timeout, see [manual Bluetooth setup](wii-remotes-linux.md). [BlueZ explains the red button and reconnection](https://github.com/bluez/bluez/blob/5.82/plugins/autopair.c#L30-L50).

## 3. Check motion on your own

```sh
./play.sh check-motion 3
```

- Press A and the B trigger together on the first remote when prompted, then release them. Follow the prompts for the other two. Player 1 gets light 1, Player 2 gets light 2, and Player 3 gets light 3.
- Hold them still, or rest them flat. Once prompted to swing, test each one in turn. Leave all three connected for five more seconds. To test the motors too, repeat with `./play.sh check-motion 3 --rumble`.
- You can test a single controller with `./play.sh check-motion 1`. No need for three people to do this.

## 4. Play

```sh
./play.sh party --players 3
```

Take turns pressing **A+B** to claim Red front, middle and back. Release both buttons and hold the remotes still in your normal ready position. Player 1 presses **+** to try swings, **+** again to return to setup, then **A** to start. Press **B** during swing practice to reset your own grip, release it and hold still. Use **1** in setup to rotate positions after each point.

The server presses **A** to toss, then swings. Everyone else swings as the ball reaches them. Return to your starting grip between shots. Use **+** to pause or resume and **HOME** to exit.

If a controller disconnects, wake it with **A** and let go of both A and B. Once the TV asks that player to rejoin, press **A+B** together, release them and hold still. Press **+** when everyone is ready. Everyone else keeps their place.

Playing alone? Try `./play.sh party --players 1 --rotate`. If the slower graphics setting worked better, add `--half-rate` to the play command. With all six friends, use `./play.sh pair 6` followed by `./play.sh party`. That match waits for six human players.

### Optional test with your three remotes

To save a report while you play, run this after pairing and checking motion.

```sh
./play.sh pi-test --players 3
```

Claim the three positions as usual. Finish the match and press **HOME** on the results screen. The terminal prints the path to a new `summary.json`. It includes the speed of the game, how often it received input from each player, the longest gap and any disconnects. Player numbers stay the same when you rotate. If a swing felt late, mention the player number when you share the report. Keep the raw log private because it can include device information.

The report flags gaps over 100 ms in `input_notes`. A long time between checks means the game itself was slow to check for input. A gap across many quick checks means the game kept checking and saw no fresh motion data for a while. Neither observation alone proves a remote is faulty.
