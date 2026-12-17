SportsCompiled and Six-Player Tennis
Raspberry Pi 4 and 5, 64-bit Raspberry Pi OS, 4 or 16 KiB pages

This private build contains material from your USA Revision 1 disc.
Keep it on your own machines. Run these commands from the unpacked folder.

First game with three remotes

   Read pi-first-game.md for the full tutorial. Run these commands one
   at a time from a terminal on the Pi desktop.

   ./play.sh pi-test
   sudo sh scripts/setup-wiimotes.sh
   ./play.sh pair 3
   ./play.sh check-motion 3
   ./play.sh party --players 3

   The first command plays a match and saves summary.json. You can do
   this before setting up Bluetooth. Only the one-time setup needs sudo.
   Tap red SYNC under one battery cover at a time to pair new remotes.
   Wake previously paired ones with A. Try each swing in turn. No bar is
   needed for 3v3. With three remotes, the computer plays Blue.
   For one remote, use 1 in place of 3. Add --rotate to try all positions.

More options

1. Verify files and try a game without controllers.

   sha256sum --quiet -c SHA256SUMS
   ./play.sh check-graphics
   ./play.sh check-audio
   ./play.sh demo --rotate --fps
   ./play.sh test-tennis

   Select the TV audio output in the desktop panel. The audio check plays
   a lower tone on the left, then a higher tone on the right.
   Use a desktop session with X11 or XWayland. Both boards default to
   OpenGL ES and render at the original resolution even in fullscreen.
   Check that the log identifies a hardware GPU. A software renderer such
   as llvmpipe can help diagnose problems but will be very slow.
   For a check over SSH, use the static binaries instead.

   ./sportscompiled-headless --disc-dir disc --check-bowling-roll
   ./six-player-headless --disc-dir disc --check-six-player --rotate

2. Pair real remotes. Read wii-remotes-linux.md for setup and permissions.

   sudo sh scripts/setup-wiimotes.sh
   ./play.sh check-remote
   ./play.sh stock --sensor-bar below --fullscreen --nand-dir nand

   The first command is a one-time setup. Run the games as your desktop
   user. Select above if the powered IR bar is above your display.
   Use repeated --wiimote auto options for multiple stock controllers.
   For Boxing, plug in a Nunchuk for each player before launch, try
   ./play.sh check-nunchuk, then use ./play.sh stock --nunchuk.

3. For a group of six, pair all six and check the input streams.

   ./play.sh check-six > controllers.csv
   ./play.sh party

   Add --rumble to check-six to test the motors in player order after
   the motion recording. The player who hits the ball gets a short pulse
   during a match when supported. Use ./play.sh party --no-rumble to
   switch it off. For older installations, run the setup helper again
   and reconnect the remotes to allow access to the motor controls.

   Take turns pressing A+B to claim the highlighted seat. Release and
   hold still. Player 1 chooses the match length with left and right.
   Toggle rotation with 1 and the FPS display with 2. Start with A.
   To try your swings first, Player 1 can press + at match setup.
   In the swing check, B resets your own grip. Release it and hold
   still. Player 1 presses + again to return to setup.
   Try a straight return, then a curved swing. The practice display
   shows Slice or Topspin when it detects spin.
   The server presses A and swings. Return to the starting pose after
   each swing. In this mode the remotes can point away from the bar.
   Press + to pause or resume, HOME to quit, A at results for a rematch.
   After a disconnect, claim the vacant seat with A+B and recalibrate.
   See six-player-tennis.md for the positions and LED patterns.

4. Measure performance with audio on the TV or in a 640 x 480 window.

   ./play.sh benchmark --sports six --rotate --fullscreen
   ./play.sh benchmark --sports six --rotate --fullscreen --minutes 30
   ./play.sh benchmark --sports tennis bowling baseball golf boxing six --compare

   See benchmarks/ for JSON and logs. Check displayed FPS separately
   from game speed. Aim for one presentation per update at about 60 Hz
   and zero audio gaps. Try --half-rate to draw every other frame.
   The 30 minute test rematches until the target court time is met,
   then finishes the current match. Compare the first and last full
   minutes in summary.json. Temperature is sampled when available.
   Use --frame-stats for periodic timing reports. Party includes them.
   This build has been exercised in emulation. Measure on the actual Pi
   before drawing conclusions about frame rate, radio range or TV audio.
