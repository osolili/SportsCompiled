"""Launcher and on-device timing reports, without a disc or display."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("benchmark", ROOT / "scripts/benchmark.py")
benchmark = importlib.util.module_from_spec(spec)
spec.loader.exec_module(benchmark)

REPORT = """  API: Vulkan
  Device: test adapter (CPU)
  Driver: test driver
[info] [aurora::gpu] Using surface format BGRA8Unorm, present mode Fifo
[aurora] display 640x480
[aurora] display 1280x720, GX framebuffer 640x528
[audio] SDL playback opened (dummy; 32000 Hz stereo input)
[six] red-front, 4 swings, 3 contacts, 2 returns
[six] Longest rally 12 shots in 5 points
[probe] Tennis present intervals (30): p50 33.4 ms, p95 40.3 ms, max 64.7 ms
[probe] 1.00 s of play, 30.00 FPS, 60.00 game frames/s, 14 over 33.3 ms, 1 over 50 ms
[probe] per present: draw 4.10 ms, present 0.23 ms, GX storage 5.61 MiB (peak 11.28 MiB)
[probe] surface wait: mean 3.87 ms, max 11.23 ms
[probe] longest interval at game frame 980, match 1 point 2 frame 380, 44.65 ms before submission, 20.07 ms after, draw 4.55 ms, surface wait 3.37 ms, 428 draws
[probe] per present: 410.5 draws, GX uniforms 0.411 MiB (peak 0.521 MiB)
[probe] 60 game updates across 30 present intervals, largest gap 2 updates
[probe] in-play audio: 480 dropped frames, 2 empty periods
[aurora] peak upload bytes: vertices 1024, uniforms 2048, indices 3072, storage 4096, textures 5120
[aurora] peak resident memory: 123456 KiB
"""


class PlayTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="sports launch ")
        self.addCleanup(temp.cleanup)
        self.build = Path(temp.name)
        self.disc = self.build / "private disc"
        self.disc.mkdir()
        self.env = dict(os.environ, SPORTS_BUILD_DIR=str(self.build), SPORTS_DISC_DIR=str(self.disc))
        for name in ("startup-probe", "six-player-tennis", "court-check"):
            path = self.build / name
            path.write_text('#!/bin/sh\nprintf "%s\\n" "${0##*/}" "$@"\n')
            path.chmod(0o700)
        self.base = ["--disc-dir", str(self.disc)]

    def launch(self, *args, success=True):
        result = subprocess.run([ROOT / "play.sh", *args], cwd=self.build, env=self.env,
                                capture_output=True, text=True)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result.stdout.splitlines()

    def test_stock_and_controller_check(self):
        self.assertEqual(self.launch(), ["startup-probe", *self.base, "--render", "--wiimote", "--audio"])
        self.assertEqual(self.launch("stock", "--mute", "--keyboard", "--nand-dir", "save path"),
                         ["startup-probe", *self.base, "--render", "--keyboard", "--nand-dir", "save path"])
        self.assertEqual(self.launch("stock", "--wiimote", "--wiimote", "/dev/hidraw1").count("--wiimote"), 2)
        self.assertEqual(self.launch("stock", "--sensor-bar", "above"),
                         ["startup-probe", *self.base, "--render", "--sensor-bar", "above", "--wiimote", "--audio"])
        self.assertEqual(self.launch("stock", "--nunchuk"),
                         ["startup-probe", *self.base, "--render", "--nunchuk", "--wiimote", "--audio"])
        self.disc.rmdir()
        self.assertEqual(self.launch("check-audio"), ["startup-probe", "--check-audio-output"])
        self.launch("check-audio", "extra", success=False)
        self.assertEqual(self.launch("check-nunchuk", "auto"), ["startup-probe", "--check-nunchuk", "auto"])
        self.assertEqual(self.launch("check-remote", "auto"), ["startup-probe", "--check-wiimote", "auto"])
        self.launch("stock", success=False)
        self.launch("unknown", success=False)

    def test_six_and_demo_are_separate(self):
        self.assertEqual(self.launch("party"),
                         ["six-player-tennis", *self.base, "--six-player", "--match-menu",
                          "--fullscreen", "--frame-stats", "--fps", "--render", "--audio"])
        args = ["--best-of", "3", "--rotate", "--half-rate", "--fullscreen"]
        self.assertEqual(self.launch("six", *args),
                         ["six-player-tennis", *self.base, "--six-player", "--render", *args, "--audio"])
        self.assertIn("--check-six-player", self.launch("demo"))
        (self.build / "six-player-tennis").unlink()
        self.launch("six", success=False)
        self.assertIn("--check-bowling-roll", self.launch("test-bowling"))
        self.assertIn("--check-baseball-hit", self.launch("test-baseball"))
        self.assertIn("--check-golf-shot", self.launch("test-golf"))
        self.assertIn("--check-boxing-hit", self.launch("test-boxing"))

    def test_three_remotes(self):
        self.assertEqual(self.launch("party", "--players", "3"),
                         ["six-player-tennis", *self.base, "--six-player", "--match-menu",
                          "--fullscreen", "--frame-stats", "--fps", "--render", "--players", "3", "--audio"])
        self.disc.rmdir()
        self.assertEqual(self.launch("check-motion", "3", "--rumble"),
                         ["court-check", "--individual", "3", "--rumble"])
        self.assertEqual(self.launch("check-six"), ["court-check"])
        self.assertIn("pair_wiimotes.py", self.launch("pair", "--help")[0])
        for count in ("0", "7", "three"):
            self.launch("check-motion", count, success=False)
            self.launch("pair", count, success=False)

    def test_graphics_checks_do_not_need_a_disc(self):
        self.disc.rmdir()
        self.launch("check-graphics", success=False)
        check = self.build / "aurora-smoke"
        check.write_text('#!/bin/sh\nprintf "%s\\n" "$SDL_VIDEODRIVER" "$@"\n')
        check.chmod(0o700)
        self.assertEqual(self.launch("check-graphics", "artifacts here"),
                         ["x11", "artifacts here/direct", "x11", "artifacts here/indexed", "--indexed",
                          "x11", "artifacts here/lit", "--lit"])
        self.launch("check-graphics", "too", "many", success=False)
        check.write_text("#!/bin/sh\n[ $# -eq 2 ]\n")
        self.launch("check-graphics", success=False)

    def test_pi_test(self):
        path = self.build / "six-player-tennis"
        path.write_text('#!/bin/sh\nset -eu\nprintf "%s\\n" "$@"\ncat <<\'END\'\n' + REPORT + "END\n")
        output = self.build / "tv"
        self.launch("pi-test", "--mute", success=False)
        self.launch("pi-test", "--output", output)
        data = json.loads((output / "summary.json").read_text())
        self.assertTrue(data["audio"] and data["fullscreen"])
        record, = data["measurements"]
        self.assertEqual(record["assessment"]["result"], "unverified setup")
        flags = (output / record["log"]).read_text().splitlines()
        for flag in ("--check-six-player", "--rotate", "--fullscreen", "--fps", "--audio"):
            self.assertIn(flag, flags)

    def test_pi_test_with_remotes(self):
        path = self.build / "six-player-tennis"
        output = self.build / "live"
        setup = ("[six] Lost Player 3. Match paused.\n"
                 "[six] Setup with 3 remotes, best of 1, rotation on\n")
        inputs = "".join(f"[six] Input in match 1 for Player {i}, 300 reports in 5.000 s, "
                         "longest gap 133.4 ms at frame 150 across 8 polls, slowest poll 17.0 ms, "
                         "1 gaps over 100 ms\n" for i in range(1, 4))
        path.write_text('#!/bin/sh\nset -eu\nprintf "%s\\n" "$@"\ncat <<\'END\'\n' +
                        setup + inputs + REPORT + "END\n")
        console = self.launch("pi-test", "--players", "3", "--best-of", "3", "--output", output)
        self.assertIn("losing contact with Player 3", "\n".join(console))
        self.assertIn("gap in reports across 8 game input checks", "\n".join(console))
        data = json.loads((output / "summary.json").read_text())
        record, = data["measurements"]
        self.assertTrue(record["ok"] and record["rotate"])
        self.assertEqual(record["best_of"], 1)  # Player 1 changed the preset on the TV.
        self.assertEqual(record["disconnected_players"], [3])
        self.assertEqual(len(record["input_notes"]), 4)
        self.assertEqual([r["player"] for r in record["remote_inputs"]], [1, 2, 3])
        self.assertEqual(record["remote_inputs"][0],
                         dict(match=1, player=1, reports=300, seconds=5.0, reports_per_second=60.0,
                              max_gap_ms=133.4, gap_frame=150, gap_polls=8, slowest_poll_in_gap_ms=17.0,
                              gaps_over_100ms=1))
        flags = (output / record["log"]).read_text().splitlines()
        for flag in ("--six-player", "--players", "--match-menu", "--fps", "--fullscreen", "--audio"):
            self.assertIn(flag, flags)
        self.assertNotIn("--check-six-player", flags)
        self.assertNotIn("--frame-stats", flags)
        self.assertEqual(flags[flags.index("--players") + 1], "3")
        self.launch("pi-test", "--players", "4", "--output", self.build / "too-few", success=False)
        self.launch("pi-test", "--players", "3", "--minutes", "5", success=False)
        self.launch("pi-test", "--players", "7", success=False)
        self.launch("benchmark", "--players", "3", success=False)
        path.write_text("#!/bin/sh\ncat <<'END'\n" + setup + REPORT + "END\n")
        self.launch("pi-test", "--players", "3", "--output", self.build / "no-input", success=False)

    def test_slowest_interval(self):
        stats = benchmark.metrics(REPORT, "six")
        self.assertEqual(stats["slowest_interval"],
                         dict(game_frame=980, match=1, point=2, match_frame=380,
                              before_submit_ms=44.65, after_submit_ms=20.07,
                              draw_ms=4.55, surface_wait_ms=3.37, draw_calls=428))
        with self.assertRaisesRegex(ValueError, "Conflicting timings"):
            benchmark.metrics(REPORT.replace("20.07 ms after", "10.07 ms after"), "six")

    def test_input_check_delay(self):
        reports = ("[six] Setup with 1 remotes, best of 1, rotation off\n"
                   "[six] Input in match 1 for Player 1, 300 reports in 5.000 s, "
                   "longest gap 105.1 ms at frame 100 across 1 polls, slowest poll 105.1 ms, "
                   "1 gaps over 100 ms\n")
        record = benchmark.remote_metrics(reports)
        self.assertEqual(list(benchmark.input_notes(record)),
                         ["Match 1 Player 1 had 105.1 ms between game input checks."])
        record["remote_inputs"][0]["gaps_over_100ms"] = 0
        self.assertEqual(list(benchmark.input_notes(record)), [])

    def test_remote_loss_in_incomplete_run(self):
        output = self.build / "incomplete"
        path = self.build / "six-player-tennis"
        path.write_text("#!/bin/sh\necho 'Assigned Player 2 to /dev/hidraw5'\n"
                        "echo '[six] Lost Player 2. Match paused.'\nexit 2\n")
        self.launch("pi-test", "--players", "3", "--output", output, success=False)
        summary = (output / "summary.json").read_text()
        self.assertNotIn("hidraw5", summary)
        record, = json.loads(summary)["measurements"]
        self.assertEqual(record["disconnected_players"], [2])
        self.assertEqual(record["assessment"]["result"], "incomplete")

    def test_desktop_refresh(self):
        self.assertNotIn("desktop_hz", benchmark.metrics(REPORT, "six"))
        rates = "[aurora] desktop refresh 59.940 Hz\n[aurora] desktop refresh 29.970 Hz\n"
        self.assertEqual(benchmark.metrics(rates + REPORT, "six")["desktop_hz"], 29.97)
        self.assertNotIn("desktop_hz", benchmark.metrics("[aurora] desktop refresh 0 Hz\n" + REPORT, "six"))

    def test_pi_firmware_is_optional(self):
        with patch.object(benchmark.subprocess, "run") as query:
            query.return_value.stdout = b"throttled=0xA0004\n"
            self.assertEqual(benchmark.throttled_flags(), 0xa0004)
            query.return_value.stdout = b"Unsupported command\n"
            self.assertIsNone(benchmark.throttled_flags())
            for error in [FileNotFoundError(), PermissionError(), subprocess.TimeoutExpired("vcgencmd", 2),
                          subprocess.CalledProcessError(1, "vcgencmd")]:
                query.side_effect = error
                self.assertIsNone(benchmark.throttled_flags())

    def test_pi_power_history(self):
        first = benchmark.power_report(0x50000, 0x50000)
        self.assertEqual(first["new_since_start"], [])
        self.assertEqual(first["active_at_end"], [])
        power = benchmark.power_report(0x10001, 0xf0004)
        self.assertEqual(power["active_at_start"], ["undervoltage"])
        self.assertEqual(power["active_at_end"], ["throttling"])
        self.assertEqual(power["new_since_start"],
                         ["Arm frequency capped", "throttling", "soft temperature limit"])

    def test_pi_assessment(self):
        pi = {"board": "Raspberry Pi 5 Model B", "machine": "aarch64"}
        trial = dict(benchmark.metrics(REPORT, "six"), ok=True, half_rate=False,
                     software_renderer=False, device="V3D 7.1.10.2 (Unknown)", audio_driver="pulseaudio",
                     fps=59.94, p95_ms=17.3, over_50ms=0, largest_gap_updates=1,
                     intervals=4800, game_updates=4800, returns={i: 2 for i in range(6)},
                     empty_audio_periods=0, dropped_audio_frames=0)

        def verdict(**changes):
            return benchmark.assess_pi({**trial, **changes}, pi)["result"]

        self.assertEqual(verdict(), "60 FPS sample")
        self.assertEqual(verdict(desktop_hz=59.94), "60 FPS sample")
        self.assertEqual(verdict(desktop_hz=50), "below target")
        self.assertEqual(verdict(desktop_hz=29.97), "below target")
        for replacement in (dict(software_renderer=True), dict(device="Unknown"), dict(audio_driver="dummy")):
            self.assertEqual(verdict(**replacement), "unverified setup")
        for field, value in dict(game_hz=45, fps=30, p95_ms=21, over_50ms=1, largest_gap_updates=2,
                                 game_updates=4799, empty_audio_periods=1, dropped_audio_frames=17).items():
            self.assertEqual(verdict(**{field: value}), "below target", field)
        self.assertEqual(verdict(half_rate=True, desktop_hz=29.97, fps=29.97, p95_ms=35.0, game_updates=9600,
                                 largest_gap_updates=2), "30 FPS with full game speed")
        minutes = [dict(fps=59.94, game_hz=59.94, p95_ms=17.3) for _ in range(30)]
        self.assertEqual(verdict(minutes=minutes), "sustained 60 FPS")
        minutes[10]["fps"] = 52
        self.assertEqual(verdict(minutes=minutes), "below target")
        self.assertEqual(verdict(ok=False, log="test.log"), "incomplete")

    def test_benchmark(self):
        path = self.build / "six-player-tennis"
        path.write_text("#!/bin/sh\ncat <<'END'\n" + REPORT + "END\n")
        output = self.build / "metrics"
        self.launch("benchmark", "--compare", "--sports", "six", "--rotate", "--output", output)
        data = json.loads((output / "summary.json").read_text())
        full, half = data["measurements"]
        self.assertFalse(full["half_rate"])
        self.assertTrue(half["half_rate"])
        self.assertEqual(half["display"], "1280x720")
        self.assertEqual(half["framebuffer"], "640x528")
        self.assertEqual(half["game_hz"], 60)
        self.assertEqual(half["fps"], 30)
        self.assertEqual(half["max_ms"], 64.7)
        self.assertEqual(half["present_mode"], "Fifo")
        self.assertEqual(half["surface_wait_ms"], 3.87)
        self.assertEqual(half["max_surface_wait_ms"], 11.23)
        self.assertEqual(half["draw_calls"], 410.5)
        self.assertEqual(half["uniform_mib"], 0.411)
        self.assertEqual(half["peak_uniform_mib"], 0.521)
        self.assertEqual(half["game_updates"], 60)
        self.assertEqual(half["largest_gap_updates"], 2)
        self.assertTrue(half["rotate"])
        self.assertTrue(half["software_renderer"])
        self.assertEqual(half["longest_rally"], 12)
        self.assertEqual(half["points"], 5)
        self.assertEqual(half["audio_driver"], "dummy")
        self.assertEqual(half["dropped_audio_frames"], 480)
        self.assertEqual(half["empty_audio_periods"], 2)
        self.assertEqual(half["peak_rss_kib"], 123456)
        self.assertEqual(half["peak_upload_bytes"], {"vertices": 1024, "uniforms": 2048,
                                                    "indices": 3072, "storage": 4096, "textures": 5120})
        self.assertEqual(half["returns"], {"red-front": 2})
        self.assertEqual((output / full["log"]).read_text(), REPORT)
        self.launch("benchmark", "--output", output, success=False)

    def test_renderer_identification(self):
        path = self.build / "six-player-tennis"
        for api, device, software in [
            ("OpenGLES", "llvmpipe (LLVM 19.1) (Unknown)", True),
            ("OpenGLES", "V3D 4.2 (Unknown)", False),
            ("Vulkan", "V3D 7.1 (IntegratedGPU)", False),
            ("Null", "NULL", None),
            ("Vulkan", "", None),
        ]:
            with self.subTest(api=api, device=device):
                data = REPORT.replace("Vulkan", api).replace("test adapter (CPU)", device)
                path.write_text("#!/bin/sh\ncat <<'END'\n" + data + "END\n")
                output = self.build / (api + device)
                lines = self.launch("benchmark", "--sports", "six", "--output", output, success=software is not None)
                record, = json.loads((output / "summary.json").read_text())["measurements"]
                self.assertIs(record.get("software_renderer"), software)
                self.assertEqual(any("WARNING: Software rendering" in line for line in lines), bool(software))

    def test_sustained_six_player_benchmark(self):
        path = self.build / "six-player-tennis"
        self.launch("benchmark", "--minutes", "1", success=False)
        self.launch("benchmark", "--sports", "six", "--minutes", "0", success=False)
        self.launch("benchmark", "--sports", "six", "--best-of", "4", success=False)
        body = REPORT.replace("1.00 s of play", "132.15 s of play")
        body += """[six] At 60.01 active seconds, last minute 59.94 FPS, 59.94 Hz, p95 18.2 ms, max 26.3 ms, 0 over 33.3 ms, 0 over 50 ms
[six] red-front, 5 swings, 5 contacts, 4 returns
[six] blue-middle, 2 swings, 2 contacts, 2 returns
[six] At 120.01 active seconds, last minute 59.00 FPS, 59.00 Hz, p95 22.2 ms, max 61.0 ms, 1 over 33.3 ms, 1 over 50 ms
[six] Longest rally 7 shots in 6 points
"""
        path.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\ncat <<\'END\'\n' + body + "END\n")
        args = ("benchmark", "--sports", "six", "--best-of", "3", "--rotate", "--minutes")
        lines = self.launch(*args, "2", "--output", "long")
        self.assertTrue(any("slowest full minute 59.00 FPS" in line for line in lines))
        report = json.loads((self.build / "long/summary.json").read_text())
        trial, = report["measurements"]
        log = (self.build / "long" / trial["log"]).read_text()
        self.assertIn("--best-of\n3\n--minutes\n2\n", log)
        self.assertEqual(trial["best_of"], 3)
        self.assertEqual(trial["minimum_play_minutes"], 2)
        self.assertEqual(trial["minutes"][1]["over_50ms"], 1)
        self.assertEqual(trial["minutes"][0]["fps"], 59.94)
        self.assertEqual(trial["matches"], 2)
        self.assertEqual(trial["points"], 11)
        self.assertEqual(trial["longest_rally"], 12)
        self.assertEqual(trial["returns"], {"red-front": 6, "blue-middle": 2})
        self.launch(*args, "3", "--output", "too-short", success=False)

    def test_benchmark_timeout(self):
        path = self.build / "six-player-tennis"
        path.write_text("#!/bin/sh\nexec sleep 20\n")
        self.launch("benchmark", "--sports", "six", "--timeout", "1", "--output", "timeout", success=False)
        trial, = json.loads((self.build / "timeout/summary.json").read_text())["measurements"]
        self.assertIn("timed out", trial["error"])
        self.assertFalse(trial["ok"])

    def test_no_fabricated_stats_when_run_or_log_fails(self):
        (self.build / "six-player-tennis").unlink()
        self.launch("benchmark", "--output", "invalid", "--sports", "six", "tennis", success=False)
        report = json.loads((self.build / "invalid/summary.json").read_text())
        for record in report["measurements"]:
            self.assertFalse(record["ok"])
            self.assertIn("error", record)
            self.assertNotIn("fps", record)


if __name__ == "__main__":
    unittest.main()
