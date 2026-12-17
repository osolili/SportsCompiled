"""Check the launcher's two tones in a private SDL disk recording."""

from array import array
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def tone(samples, expected_hz, rate):
    loud = [index for index, value in enumerate(samples) if abs(value) > 500]
    if not loud:
        raise AssertionError(f"Missing {expected_hz} Hz tone")
    begin, end = loud[0], loud[-1]
    seconds = (end - begin) / rate
    if not 0.35 < seconds < 0.43:
        raise AssertionError(f"Unexpected tone duration {seconds:.3f} s")
    cycles = sum(samples[i] < 0 <= samples[i + 1] for i in range(begin, end))
    hz = cycles / seconds
    if abs(hz - expected_hz) > 0.03 * expected_hz:
        raise AssertionError(f"Expected {expected_hz} Hz, measured {hz:.1f} Hz")
    return begin, end


def check(command):
    rate = 44100  # Exercise the game's conversion from 32 kHz.
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "stereo.raw"
        settings = dict(os.environ, SDL_AUDIODRIVER="disk", SDL_AUDIO_DISK_OUTPUT_FILE=str(path),
                        SDL_AUDIO_FREQUENCY=str(rate), SDL_AUDIO_FORMAT="S16LE", SDL_AUDIO_CHANNELS="2")
        subprocess.run(command, env=settings, timeout=30, check=True)
        pcm = array("h", path.read_bytes())
    if sys.byteorder != "little":
        pcm.byteswap()
    if len(pcm) % 2:
        raise AssertionError("Partial stereo frame")
    _, left_end = tone(pcm[0::2], 440, rate)
    right_begin, _ = tone(pcm[1::2], 660, rate)
    if right_begin - left_end < rate // 5:
        raise AssertionError("Tones overlapped or played in the wrong order")
    print("PASS 32 kHz game stream converted to 44.1 kHz with separate left and right tones")


if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    check(sys.argv[1:] or [root / "play.sh", "check-audio"])
