#!/usr/bin/env python3
"""Measure scripted matches or a local Wii Remote match on the host running SportsCompiled."""

import argparse
import datetime
import json
import os
from pathlib import Path
import platform
import re
import struct
import subprocess
import time


ROOT = Path(__file__).resolve().parents[1]
MODES = {"tennis": "test-tennis", "bowling": "test-bowling", "baseball": "test-baseball",
         "golf": "test-golf", "boxing": "test-boxing", "six": "demo"}


def system_info():
    info = {"machine": platform.machine(), "kernel": platform.release(), "page_bytes": os.sysconf("SC_PAGESIZE")}
    for field, path, pattern in [
        ("os", "/etc/os-release", r'^PRETTY_NAME="?(.*?)"?$'),
        ("board", "/proc/device-tree/model", r"^([^\0]+)"),
        ("cpu", "/proc/cpuinfo", r"^model name\s+: (.+)$"),
        ("memory_kib", "/proc/meminfo", r"^MemTotal:\s+(\d+) kB"),
    ]:
        try:
            content = Path(path).read_text(errors="replace")
        except OSError:
            continue
        match = re.search(pattern, content, re.M)
        if match:
            info[field] = int(match[1]) if field == "memory_kib" else match[1]
    return info


def thermal_reading():
    # Raspberry Pi OS reports the SoC temperature in millidegrees. Other
    # machines may use this zone for a different sensor, so keep its name.
    zone = Path("/sys/class/thermal/thermal_zone0")
    try:
        return {"sensor": (zone / "type").read_text().strip(),
                "celsius": int((zone / "temp").read_text()) / 1000}
    except (OSError, ValueError):
        return None


def throttled_flags():
    """Optional Pi firmware diagnostic. A failed query tells us nothing about power."""
    try:
        result = subprocess.run(["vcgencmd", "get_throttled"], stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, timeout=2, check=True)
    except (OSError, subprocess.SubprocessError):
        return None
    match = re.fullmatch(rb"throttled=(0x[0-9a-fA-F]{1,8})", result.stdout.strip())
    return int(match[1], 16) if match else None


def power_report(start, end):
    # The low bits describe current conditions. Bits 16-19 are sticky.
    # Seeing the same sticky bit twice cannot date or rule out a recurrence.
    flags = ("undervoltage", "Arm frequency capped", "throttling", "soft temperature limit")

    def names(mask):
        return [name for bit, name in enumerate(flags) if mask & (1 << bit)]

    return {"start_flags": hex(start), "end_flags": hex(end),
            "active_at_start": names(start), "active_at_end": names(end),
            "new_since_start": names((end & ~start) >> 16)}


def run_game(cmd, output, timeout, start, readings):
    """Sample the same temperature sensor during long matches, if available."""
    with subprocess.Popen(cmd, stdout=output, stderr=subprocess.STDOUT) as process:
        try:
            while True:
                remaining = None if timeout is None else timeout - (time.monotonic() - start)
                if remaining is not None and remaining <= 0:
                    raise subprocess.TimeoutExpired(cmd, timeout)
                try:
                    return process.wait(timeout=min(10, remaining or 10) if readings else remaining)
                except subprocess.TimeoutExpired:
                    if not readings or (timeout is not None and time.monotonic() - start >= timeout):
                        raise subprocess.TimeoutExpired(cmd, timeout) from None
                    sample = thermal_reading()
                    if sample and sample["sensor"] == readings[0]["sensor"]:
                        readings.append(dict(sample, elapsed_seconds=round(time.monotonic() - start, 2)))
        finally:
            if process.poll() is None:
                process.kill()


def remote_metrics(log):
    """Use stable player numbers even when the players rotate. Omit device identifiers."""
    lost = re.findall(r"^\[six\] Lost Player (\d+)\. Match paused\.", log, re.M)
    setup = re.search(r"^\[six\] Setup with (\d+) remotes, best of (\d+), rotation (on|off)$", log, re.M)
    if not setup:
        return {"disconnected_players": list(map(int, lost))} if lost else {}
    inputs = []
    pattern = (r"^\[six\] Input in match (\d+) for Player (\d+), (\d+) reports in ([\d.]+) s, "
               r"longest gap ([\d.]+) ms at frame (\d+) across (\d+) polls, slowest poll ([\d.]+) ms, "
               r"(\d+) gaps over 100 ms$")
    for match, player, reports, seconds, gap, frame, polls, slowest, count in re.findall(pattern, log, re.M):
        duration = float(seconds)
        inputs.append(dict(match=int(match), player=int(player), reports=int(reports), seconds=duration,
                           reports_per_second=round(int(reports) / duration, 1) if duration else 0,
                           max_gap_ms=float(gap), gap_frame=int(frame), gap_polls=int(polls),
                           slowest_poll_in_gap_ms=float(slowest), gaps_over_100ms=int(count)))
    return dict(players=int(setup[1]), best_of=int(setup[2]), rotate=setup[3] == "on",
                remote_inputs=inputs, disconnected_players=list(map(int, lost)))


def input_notes(record):
    """Describe what the game observed. The log cannot identify radio faults."""
    for player in sorted(set(record.get("disconnected_players", []))):
        yield f"The match paused after losing contact with Player {player}."
    for item in record.get("remote_inputs", []):
        if not item["gaps_over_100ms"]:
            continue
        label = f"Match {item['match']} Player {item['player']}"
        gap, polls = item["max_gap_ms"], item["gap_polls"]
        if polls == 1:
            yield f"{label} had {gap} ms between game input checks."
        else:
            yield (f"{label} had a {gap} ms gap in reports across {polls} game input checks. "
                   f"The longest time between checks was {item['slowest_poll_in_gap_ms']} ms.")


def metrics(log, sport, audio=True):
    """Require an entire timing report, even if a process exited successfully."""
    label = "Tennis" if sport == "six" else sport.capitalize()
    stats = {}
    patterns = [
        (rf"{label} present intervals \((\d+)\): p50 ([\d.]+) ms, p95 ([\d.]+) ms, max ([\d.]+) ms",
         "intervals median_ms p95_ms max_ms"),
        (r"([\d.]+) s of play, ([\d.]+) FPS, ([\d.]+) game frames/s, (\d+) over 33.3 ms, (\d+) over 50 ms",
         "play_seconds fps game_hz over_33ms over_50ms"),
        (r"per present: draw ([\d.]+) ms, present ([\d.]+) ms, GX storage ([\d.]+) MiB \(peak ([\d.]+) MiB\)",
         "draw_ms present_ms storage_mib peak_storage_mib"),
    ]
    if audio:
        patterns.append((r"in-play audio: (\d+) dropped frames, (\d+) empty periods",
                         "dropped_audio_frames empty_audio_periods"))
    if "surface wait:" in log:
        patterns.append((r"surface wait: mean ([\d.]+) ms, max ([\d.]+) ms",
                         "surface_wait_ms max_surface_wait_ms"))
    if "GX uniforms" in log:
        patterns.append((r"per present: ([\d.]+) draws, GX uniforms ([\d.]+) MiB \(peak ([\d.]+) MiB\)",
                         "draw_calls uniform_mib peak_uniform_mib"))
    if "game updates across" in log:
        patterns.append((r"(\d+) game updates across (\d+) present intervals, largest gap (\d+) updates",
                         "game_updates measured_intervals largest_gap_updates"))
    for pattern, fields in patterns:
        values = re.findall(pattern, log)
        if len(values) != 1:
            raise ValueError(f"Expected one report for {fields}")
        for name, value in zip(fields.split(), values[0]):
            stats[name] = float(value) if "." in value else int(value)
    if not stats["intervals"] or not stats["game_hz"] or not stats["fps"]:
        raise ValueError("No timed gameplay")
    if stats.pop("measured_intervals", stats["intervals"]) != stats["intervals"]:
        raise ValueError("Conflicting interval totals")
    slowest = re.search(
        r"^\[probe\] longest interval at game frame (\d+), match (\d+) point (\d+) frame (\d+), "
        r"([\d.]+) ms before submission, ([\d.]+) ms after, draw ([\d.]+) ms, "
        r"surface wait ([\d.]+) ms, (\d+) draws$", log, re.M)
    if slowest:
        fields = ("game_frame", "match", "point", "match_frame", "before_submit_ms",
                  "after_submit_ms", "draw_ms", "surface_wait_ms", "draw_calls")
        peak = {k: float(v) if "." in v else int(v) for k, v in zip(fields, slowest.groups())}
        # The interval is rounded to tenths and its two parts to hundredths.
        if abs(peak["before_submit_ms"] + peak["after_submit_ms"] - stats["max_ms"]) > .061:
            raise ValueError("Conflicting timings for the longest interval")
        stats["slowest_interval"] = peak
    uploads = re.search(r"peak upload bytes: vertices (\d+), uniforms (\d+), indices (\d+), "
                        r"storage (\d+), textures (\d+)", log)
    if uploads:
        stats["peak_upload_bytes"] = dict(zip(
            ("vertices", "uniforms", "indices", "storage", "textures"), map(int, uploads.groups())))
    resident = re.search(r"peak resident memory: (\d+) KiB", log)
    if resident:
        stats["peak_rss_kib"] = int(resident[1])
    for name, pattern in [
        ("api", r"^  API: (.+)$"), ("device", r"^  Device: (.+)$"), ("driver", r"^  Driver: (.+)$"),
        ("display", r"^\[aurora\] display (\d+x\d+)"),
        ("framebuffer", r"^\[aurora\] display \d+x\d+, GX framebuffer (\d+x\d+)"),
        ("present_mode", r"Using surface format \w+, present mode (\w+)"),
        ("audio_driver", r"^\[audio\] SDL playback opened \(([^;]+);"),
        ("pins", r"Bowling scored the first roll: (\d+) pins down"),
        ("swings", r"Baseball hit into the field \(swings (\d+),"),
        ("opponent_health_pct", r"Boxing detected Wii Remote and Nunchuk motion, opponent at ([\d.]+)%"),
        ("score", r"completed Single Game \(games ([\d-]+),"),
    ]:
        matches = re.findall(pattern, log, re.M)
        if matches:
            stats[name] = matches[-1]
    refresh = re.findall(r"^\[aurora\] desktop refresh (\d+(?:\.\d+)?) Hz$", log, re.M)
    if refresh and float(refresh[-1]) > 0:
        stats["desktop_hz"] = float(refresh[-1])
    if sport == "six":
        returns = {}
        for seat, count in re.findall(r"^\[six\] ([a-z-]+), \d+ swings, \d+ contacts, (\d+) returns", log, re.M):
            returns[seat] = returns.get(seat, 0) + int(count)
        if returns:
            stats["returns"] = returns
        games = re.findall(r"^\[six\] Longest rally (\d+) shots in (\d+) points", log, re.M)
        if games:
            stats["matches"] = len(games)
            stats["points"] = sum(int(points) for _, points in games)
            stats["longest_rally"] = max(int(shots) for shots, _ in games)
        minutes = re.findall(
            r"^\[six\] At ([\d.]+) active seconds, last minute ([\d.]+) FPS, ([\d.]+) Hz, "
            r"p95 ([\d.]+) ms, max ([\d.]+) ms, (\d+) over 33.3 ms, (\d+) over 50 ms", log, re.M)
        if minutes:
            stats["minutes"] = [
                dict(play_seconds=float(sec), fps=float(fps), game_hz=float(hz), p95_ms=float(p95),
                     max_ms=float(worst), over_33ms=int(slow), over_50ms=int(stalls))
                for sec, fps, hz, p95, worst, slow, stalls in minutes
            ]
    if stats.get("api") not in ("Vulkan", "OpenGLES") or not stats.get("device") or not stats.get("display"):
        raise ValueError("Missing graphics adapter, backend or display")
    stats["software_renderer"] = bool(re.search(
        r"\(CPU\)|llvmpipe|softpipe|lavapipe|swiftshader|software rasterizer",
        stats["device"] + " " + stats.get("driver", ""), re.I))
    return stats


def assess_pi(record, system):
    """Rate the sample conservatively. Presentation timestamps can't test the TV or the radio."""
    if not record["ok"]:
        return {"result": "incomplete", "reasons": [f"See {record['log']} for the failure."]}
    issues = []
    if "Raspberry Pi" not in system.get("board", "") or system["machine"] != "aarch64":
        issues.append("This system did not identify itself as an ARM64 Raspberry Pi.")
    if record["software_renderer"] or not re.search(r"\bV3D[V]?\b", record["device"], re.I):
        issues.append("Check hardware graphics. The test needs a V3D GPU.")
    if record.get("audio_driver", "").lower() in {"", "dummy", "disk"}:
        issues.append("No live audio output was identified.")
    if issues:
        return {"result": "unverified setup", "reasons": issues}
    if not record.get("matches") or len(record.get("returns", {})) != 6:
        issues.append("A completed 3v3 match is missing from the log.")
    half = record["half_rate"]
    step = 2 if half else 1
    if "desktop_hz" in record and record["desktop_hz"] * step < 59:
        issues.append(f"The desktop reports {record['desktop_hz']:g} Hz. Try 1920 × 1080 at 60 Hz on the TV.")
    if not 59 <= record["game_hz"] <= 61:
        issues.append("Game speed is outside 59 to 61 updates per second.")
    if not 59 <= record["fps"] * step <= 61:
        issues.append(f"Presentation rate is outside the {60 // step} FPS target range.")
    if (record.get("largest_gap_updates") != step or
            record.get("game_updates") != record["intervals"] * step):
        issues.append(f"Expected {step} game update(s) per presentation.")
    if record["p95_ms"] > 20 * step or record["over_50ms"]:
        issues.append("Frame pacing needs work. Check the 95th percentile and stalls above 50 ms.")
    if record["empty_audio_periods"] or record["dropped_audio_frames"]:
        issues.append("The sound queue reported gaps or lost samples.")
    minutes = record.get("minutes", [])
    if any(not 59 <= m["fps"] * step <= 61 or not 59 <= m["game_hz"] <= 61 or
           m["p95_ms"] > 20 * step for m in minutes):
        issues.append("At least one full minute missed the target.")
    if issues:
        return {"result": "below target", "reasons": issues}
    if half:
        return {"result": "30 FPS with full game speed", "reasons": []}
    label = "sustained 60 FPS" if len(minutes) >= 30 else "60 FPS sample"
    return {"result": label, "reasons": []}


def benchmark(directory, sport, run, half, args, *, pi=False):
    name = f"{sport}-{'half' if half else 'full'}-{run}"
    cmd = [str(ROOT / "play.sh"), "six" if args.players else MODES[sport]]
    if sport == "six":
        if args.players:
            cmd.extend(["--players", str(args.players), "--match-menu"])
        if args.pi_test:
            cmd.append("--fps")
        if args.rotate:
            cmd.append("--rotate")
        if args.best_of:
            cmd.extend(["--best-of", str(args.best_of)])
        if args.minutes:
            cmd.extend(["--minutes", str(args.minutes)])
    if half:
        cmd.append("--half-rate")
    if args.fullscreen:
        cmd.append("--fullscreen")
    if args.mute:
        cmd.append("--mute")
    print(f"Running {name} ...", flush=True)
    path = directory / f"{name}.log"
    record = {"sport": sport, "run": run, "half_rate": half, "log": path.name, "ok": False}
    if sport == "six":
        record["rotate"] = args.rotate
        record["best_of"] = args.best_of or 1
        if args.players:
            record["requested_players"] = args.players
        if args.minutes:
            record["minimum_play_minutes"] = args.minutes
    # These subprocesses belong outside the timed section.
    flags = throttled_flags() if pi else None
    before = thermal_reading()
    readings = [dict(before, elapsed_seconds=0)] if before else []
    start = time.monotonic()
    try:
        with path.open("w") as output:
            try:
                code = run_game(cmd, output, args.timeout, start, readings)
            finally:
                log = path.read_text(errors="replace")
                if args.players:
                    # A timeout, early quit or disconnect may leave no timing summary.
                    record.update(remote_metrics(log))
                    record["input_notes"] = list(input_notes(record))
                    for note in record["input_notes"]:
                        print(f"  {note}")
        record["exit_code"] = code
        if code:
            raise ValueError(f"Exited with status {code}")
        record.update(metrics(log, sport, not args.mute))
        if args.players:
            if not record.get("matches"):
                raise ValueError("Finish a game and press HOME at the results screen")
            expected = [(m + 1, p + 1) for m in range(record["matches"]) for p in range(args.players)]
            received = [(item["match"], item["player"]) for item in record.get("remote_inputs", [])]
            if record.get("players") != args.players or received != expected:
                raise ValueError("Missing or inconsistent input measurements")
            for item in record["remote_inputs"]:
                print(f"  Match {item['match']} Player {item['player']}, {item['reports_per_second']} reports/s, "
                      f"longest gap {item['max_gap_ms']} ms")
        if sport == "six" and args.minutes:
            if record["play_seconds"] < 60 * args.minutes or not record.get("matches") or not record.get("minutes"):
                raise ValueError("Missing complete matches or insufficient active play")
            rates = [minute["fps"] for minute in record["minutes"]]
            print(f"  {record['matches']} matches, {record['play_seconds']:.2f} s of play,"
                  f" slowest full minute {min(rates):.2f} FPS")
        record["ok"] = True
        print(f"  {record['api']} on {record['device']}, {record['display']}"
              + (f", {record['present_mode']}" if "present_mode" in record else ""))
        if "desktop_hz" in record:
            print(f"  Desktop reports {record['desktop_hz']:g} Hz")
        print(f"  {record['fps']:.2f} FPS, {record['game_hz']:.2f} game frames/s, p95 {record['p95_ms']} ms")
        if "slowest_interval" in record:
            peak = record["slowest_interval"]
            where = (f"match {peak['match']}, point {peak['point']}, frame {peak['match_frame']}"
                     if peak["match"] else f"game frame {peak['game_frame']}")
            print(f"  Longest interval {record['max_ms']} ms at {where}, "
                  f"{peak['before_submit_ms']:.2f} ms before submission and {peak['after_submit_ms']:.2f} ms after")
        if "game_updates" in record:
            print(f"  {record['game_updates']} game updates across {record['intervals']} present intervals, "
                  f"largest gap {record['largest_gap_updates']} updates")
        if "surface_wait_ms" in record:
            print(f"  Surface wait {record['surface_wait_ms']:.2f} ms mean, {record['max_surface_wait_ms']:.2f} ms max")
        if not args.mute:
            print(f"  {record['dropped_audio_frames']} audio frames dropped, "
                  f"{record['empty_audio_periods']} empty periods")
        if record["software_renderer"]:
            print("  WARNING: Software rendering. Check the graphics driver.")
    except (OSError, subprocess.TimeoutExpired, ValueError) as exc:
        record["error"] = str(exc)
        print(f"  {exc}. See {path}")
    record["elapsed_seconds"] = round(time.monotonic() - start, 3)
    after = thermal_reading()
    if flags is not None:
        last = throttled_flags()
        if last is not None:
            power = record["pi_power"] = power_report(flags, last)
            for field, when in [("active_at_start", "at start"), ("new_since_start", "new during test"),
                                ("active_at_end", "at end")]:
                if power[field]:
                    print(f"  Pi firmware warning ({when}) — {', '.join(power[field])}")
    if readings:
        if after and before["sensor"] == after["sensor"]:
            readings.append(dict(after, elapsed_seconds=record["elapsed_seconds"]))
        record["thermal"] = {"sensor": before["sensor"], "start_c": before["celsius"],
                             "peak_c": max(item["celsius"] for item in readings),
                             "samples": [{"elapsed_seconds": item["elapsed_seconds"], "celsius": item["celsius"]}
                                         for item in readings]}
        if after and before["sensor"] == after["sensor"]:
            record["thermal"]["end_c"] = after["celsius"]
        print(f"  Peak sampled {before['sensor']} temperature {record['thermal']['peak_c']:.1f} °C")
    return record


def positive(value):
    if int(value) < 1:
        raise argparse.ArgumentTypeError("Use a positive number")
    return int(value)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sports", nargs="+", choices=MODES, default=["tennis", "bowling"])
    parser.add_argument("--runs", type=positive, default=1, help="runs of each scenario")
    rate = parser.add_mutually_exclusive_group()
    rate.add_argument("--half-rate", action="store_true", help="draw every second frame")
    rate.add_argument("--compare", action="store_true", help="measure both full and half rate")
    parser.add_argument("--fullscreen", action="store_true")
    parser.add_argument("--rotate", action="store_true", help="rotate players after each point in 3v3")
    parser.add_argument("--best-of", type=int, choices=(1, 3, 5), help="match length for 3v3")
    parser.add_argument("--minutes", type=positive, help="keep rematching for at least this much active 3v3 play")
    parser.add_argument("--mute", action="store_true", help="test without audio")
    parser.add_argument("--timeout", type=positive, help="optional time limit in seconds per scenario")
    parser.add_argument("--output", type=Path, help="new directory for raw logs and summary.json")
    parser.add_argument("--pi-test", action="store_true", help="check fullscreen 3v3 performance with sound")
    parser.add_argument("--players", type=int, choices=range(1, 7),
                        help="play the Pi test with this many Wii Remotes and measure input delivery")
    args = parser.parse_args()
    if args.players and (not args.pi_test or args.minutes):
        parser.error("Use ./play.sh pi-test --players 1-6 for a live match. --minutes runs scripted matches.")
    if args.pi_test:
        if args.mute:
            parser.error("The TV test includes sound. Use ./play.sh benchmark for silent checks.")
        args.sports = ["six"]
        args.fullscreen = True
        if not args.players:
            args.rotate = True
            if not args.timeout and not args.minutes:
                args.timeout = 900
        if (ROOT / "sportscompiled").is_file():
            if platform.machine() != "aarch64" or struct.calcsize("P") != 8:
                parser.error("This bundle needs 64-bit Raspberry Pi OS with Desktop. Check dpkg --print-architecture.")
            if not os.environ.get("DISPLAY"):
                parser.error("Open Terminal on the Pi desktop with X11 or XWayland to test the TV.")
    if (args.rotate or args.best_of or args.minutes) and "six" not in args.sports:
        parser.error("--rotate, --best-of and --minutes need six in --sports")
    os.umask(0o077)
    started = datetime.datetime.now(datetime.timezone.utc)
    base = ROOT if (ROOT / "sportscompiled").is_file() else ROOT / "work"
    directory = args.output or base / "benchmarks" / started.strftime("%Y%m%d-%H%M%S-%f")
    try:
        directory.mkdir(parents=True)
    except OSError as exc:
        parser.error(str(exc))
    print(f"Saving results in {directory}", flush=True)
    settings = {key: os.environ[key] for key in ("SPORTS_GPU", "SPORTS_EFB", "SPORTS_VSYNC") if key in os.environ}
    report = {"started_utc": started.isoformat(), "system": system_info(), "settings": settings,
              "audio": not args.mute, "fullscreen": args.fullscreen, "measurements": []}
    if args.players:
        print(f"Claim {args.players} Wii Remote(s) with A+B. Finish the match and press HOME at results to save.")
    elif args.pi_test:
        print("No remotes needed. Let the game finish, listen for sound and watch for stutters.")
    for run in range(1, args.runs + 1):
        for sport in dict.fromkeys(args.sports):
            for half in ([False, True] if args.compare else [args.half_rate]):
                trial = benchmark(directory, sport, run, half, args,
                                  pi="Raspberry Pi" in report["system"].get("board", ""))
                report["measurements"].append(trial)
                if args.pi_test:
                    trial["assessment"] = verdict = assess_pi(trial, report["system"])
                    print(f"  Result for this run — {verdict['result']}")
                    for reason in verdict["reasons"]:
                        print(f"  {reason}")
                    if (verdict["result"] == "below target" and not (half or args.compare)
                            and trial.get("desktop_hz", 60) >= 59):
                        print("  Try ./play.sh pi-test --half-rate to check 30 FPS with 60 Hz input.")
                    if verdict["result"] == "60 FPS sample":
                        print("  For a longer check, run ./play.sh pi-test --minutes 30.")
                (directory / "summary.json").write_text(json.dumps(report, indent=2) + "\n")
    if args.pi_test:
        print(f"Report saved to {directory / 'summary.json'}")
    return int(any(not trial["ok"] for trial in report["measurements"]))


if __name__ == "__main__":
    raise SystemExit(main())
