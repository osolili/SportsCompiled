#!/usr/bin/env bash
# Use the same entry point in the checkout and the private ARM64 bundle.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
if [[ -x $root/sportscompiled ]]; then
    build=$root
    disc=$root/disc
else
    build=$root/work/rspe01_01/renderer-build
    if [[ $(uname -m) == aarch64 && -d $build-aarch64 ]]; then build+=-aarch64; fi
    disc=$root/work/rspe01_01/disc
fi
build=${SPORTS_BUILD_DIR:-$build}
disc=${SPORTS_DISC_DIR:-$disc}
stock=$build/startup-probe
if [[ -x $build/sportscompiled ]]; then stock=$build/sportscompiled; fi

usage() {
    cat <<'HELP'
./play.sh stock [--wiimote [SPEC]]... [--nunchuk] [--sensor-bar above|below] [--keyboard] [--nand-dir DIR]
./play.sh party [--players 1-6] [--wiimote SPEC]... [--no-rumble]
./play.sh six [--players 1-6] [--wiimote SPEC]... [--best-of 1|3|5] [--rotate] [--fps] [--match-menu] [--no-rumble]
./play.sh demo [--best-of 1|3|5] [--rotate] [--check-rematch] [--fps] [--minutes N]
./play.sh pair [1-6] [--status] [--adapter hci0]
./play.sh check-remote [SPEC]...
./play.sh check-nunchuk [SPEC]...
./play.sh check-six [--timeout SECONDS] [--rumble]
./play.sh check-motion 1-6 [--timeout SECONDS] [--rumble]
./play.sh check-graphics [OUTPUT_DIRECTORY]
./play.sh check-audio
./play.sh pi-test [--half-rate] [--minutes N | --players 1-6]
./play.sh test-tennis | test-bowling | test-baseball | test-golf | test-boxing
./play.sh benchmark [--help]

Play stock with one real Wii Remote by default. Six waits for six remotes.
Party opens fullscreen with a match menu controlled by Player 1.
Use party --players 3 to play as Red against a computer team.
With fewer than six players, computers fill the open seats at setup.
Try check-motion 3 to test three remotes one at a time without an IR bar.
For Boxing, connect a Nunchuk to each remote and run ./play.sh stock --nunchuk.
SPEC can be auto, a paired /dev/hidraw device, or a direct Bluetooth address.
Demo and the sport checks play themselves. Add --fullscreen for a TV,
--half-rate to render alternate frames, or --mute to disable audio.
Demo with --minutes N repeats complete matches for at least N minutes of play.
Pi-test runs a fullscreen 3v3 match with sound and saves a timing report.
Use pi-test --players 3 to record input delivery as you play. Press HOME at results.
Use --frame-stats during stock or six for periodic timing reports.
Use --rally-csv during six or demo to write player and ball samples to stdout.
Run check-graphics on an X11 or XWayland desktop to test the renderer alone.
Run check-audio to hear a low tone on the left, then a higher tone on the right.
Set SPORTS_GPU=gles or SPORTS_GPU=vulkan to try a specific graphics backend.
HELP
}

mode=${1:-stock}
if (( $# )); then shift; fi
exe=$stock
args=()
case $mode in
    -h|--help|help) usage; exit 0 ;;
    stock) ;;
    party) exe=$build/six-player-tennis; args+=(--six-player --match-menu --fullscreen --frame-stats --fps) ;;
    six) exe=$build/six-player-tennis; args+=(--six-player) ;;
    demo) exe=$build/six-player-tennis; args+=(--check-six-player) ;;
    test-tennis) args+=(--check-tennis-game) ;;
    test-bowling) args+=(--check-bowling-roll) ;;
    test-baseball) args+=(--check-baseball-hit) ;;
    test-golf) args+=(--check-golf-shot) ;;
    test-boxing) args+=(--check-boxing-hit) ;;
    pair) exec python3 "$root/scripts/pair_wiimotes.py" "$@" ;;
    check-remote) exec "$stock" --check-wiimote "$@" ;;
    check-nunchuk) exec "$stock" --check-nunchuk "$@" ;;
    check-audio)
        if (( $# )); then usage >&2; exit 2; fi
        exec "$stock" --check-audio-output ;;
    check-graphics)
        if (( $# > 1 )); then usage >&2; exit 2; fi
        if [[ ! -x $build/aurora-smoke ]]; then
            echo "Build aurora-smoke with SPORTS_BUILD_AURORA_SMOKE=ON first." >&2
            exit 2
        fi
        umask 077
        base=$root/work
        if [[ -x $root/sportscompiled ]]; then base=$root; fi
        output=${1:-$base/graphics-check}
        # XGetImage reads the presented pixels from our own test window.
        export SDL_VIDEODRIVER=x11
        "$build/aurora-smoke" "$output/direct"
        "$build/aurora-smoke" "$output/indexed" --indexed
        exec "$build/aurora-smoke" "$output/lit" --lit ;;
    check-six|check-motion)
        court=$build/court-check
        if [[ ! -x $court && ! -x $root/sportscompiled ]]; then
            court=${SIX_PLAYER_DIR:-$root/../WiiSportsSixPlayerTennis}/build/court-check
        fi
        [[ -x $court ]] || { echo "Build court-check in the six-player checkout first." >&2; exit 2; }
        if [[ $mode == check-motion ]]; then
            if [[ ! ${1:-} =~ ^[1-6]$ ]]; then
                echo 'Use ./play.sh check-motion 1-6 [--rumble]' >&2
                exit 2
            fi
            if [[ -t 1 ]]; then exec > /dev/null; fi
            exec "$court" --individual "$@"
        fi
        exec "$court" "$@" ;;
    pi-test) exec python3 "$root/scripts/benchmark.py" --pi-test "$@" ;;
    benchmark) exec python3 "$root/scripts/benchmark.py" "$@" ;;
    *) usage >&2; exit 2 ;;
esac
if [[ ! -x $exe ]]; then
    printf 'Missing executable %s\nBuild it first or set SPORTS_BUILD_DIR.\n' "$exe" >&2
    exit 2
fi
if [[ ! -d $disc ]]; then
    printf 'Missing extracted disc %s\nSet SPORTS_DISC_DIR to your USA Revision 1 extract.\n' "$disc" >&2
    exit 2
fi
args+=(--render)
audio=1
controller=0
for flag in "$@"; do
    case $flag in
        --mute) audio=0; continue ;;
        --audio) audio=1; continue ;;
        --keyboard|--wiimote|--wiimote=*) controller=1 ;;
    esac
    args+=("$flag")
done
if [[ $mode == stock && $controller == 0 ]]; then args+=(--wiimote); fi
if (( audio )); then args+=(--audio); fi
exec "$exe" --disc-dir "$disc" "${args[@]}"
