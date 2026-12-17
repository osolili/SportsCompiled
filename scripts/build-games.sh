#!/usr/bin/env bash
# Rebuild a configured checkout, optionally including the companion game.
set -euo pipefail
umask 077
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
pi=false
companion=true
case ${1:-} in
    '') ;;
    --stock) companion=false ;;
    --pi4) pi=true ;;
    -h|--help) echo "Usage: scripts/build-games.sh [--stock | --pi4]"; exit 0 ;;
    *) echo "Usage: scripts/build-games.sh [--pi4]" >&2; exit 2 ;;
esac
if (( $# > 1 )); then echo "Expected at most one option." >&2; exit 2; fi
if "$companion"; then
    six=$(realpath -- "${SIX_PLAYER_DIR:-../WiiSportsSixPlayerTennis}")
    if [[ ! -x $six/build-game.sh ]]; then
        echo "Set SIX_PLAYER_DIR to the companion six-player checkout." >&2
        exit 2
    fi
    export SIX_PLAYER_DIR="$six" SPORTSCOMPILED_DIR="$PWD"
fi
arch=$(uname -m)
sdk="$PWD/work/pi4"
tools="$PWD/third_party/gfx-tools/root/usr"
gcc="$PWD/third_party/gcc15/root/usr/lib"
renderer=work/rspe01_01/renderer-build
if [[ $arch == aarch64 ]]; then
    : "${JOBS:=2}"
    renderer+=-aarch64
else
    : "${JOBS:=6}"
    if [[ -x $tools/bin/cmake ]]; then
        export PATH="$tools/bin:$PATH" LD_LIBRARY_PATH="$gcc/x86_64-linux-gnu:$tools/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    fi
    if "$pi"; then
        renderer=work/pi4/renderer
        if [[ -x $sdk/cxx-trixie && -z ${CXX:-} ]]; then
            export CXX="$sdk/cxx-trixie"
        fi
        if [[ -x $sdk/cxx-trixie && ${CXX:-} -ef $sdk/cxx-trixie ]]; then
            # The explicit wrapper needs the same SDL audio libraries as
            # the auto-detected wrapper when CMake refreshes a build tree.
            unset GCC_INSTALL_DIR
            export PKG_CONFIG_SYSROOT_DIR="$sdk/sysroot"
            export PKG_CONFIG_LIBDIR="$sdk/sysroot/usr/lib/aarch64-linux-gnu/pkgconfig:$sdk/sysroot/usr/share/pkgconfig"
            export PATH="$sdk/tools/usr/bin:$PATH" LD_LIBRARY_PATH="$sdk/tools/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
        fi
    elif [[ -z ${CXX:-} && -x $gcc/llvm-21/bin/clang++ ]]; then
        export CXX="$gcc/llvm-21/bin/clang++" GCC_INSTALL_DIR="$gcc/gcc/x86_64-linux-gnu/15"
    fi
fi
export JOBS CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-$JOBS}
export CXX=${CXX:-clang++}
target=$("$CXX" -dumpmachine)
if "$pi" && [[ $target != aarch64*-linux-gnu* ]]; then
    echo "For --pi4 set CXX to an ARM64 Linux compiler wrapper. See docs/raspberry-pi-4.md." >&2
    exit 2
fi
export SPORTS_BUILD_DIR=${SPORTS_BUILD_DIR:-$renderer}
if [[ ! -f $SPORTS_BUILD_DIR/CMakeCache.txt ]]; then
    echo "Configure $SPORTS_BUILD_DIR first. See runtime/renderer/README.md and docs/raspberry-pi-4.md." >&2
    exit 2
fi
if "$pi"; then
    export COURT_BUILD_DIR="$sdk"
    "$six/build.sh" --static
    bash scripts/build_startup_probe.sh --all-functions --static --check
    "$six/build-game.sh" --static --check
elif "$companion"; then
    "$six/build.sh" --test
fi
bash scripts/build_startup_probe.sh --all-functions --aurora-build "$SPORTS_BUILD_DIR"
if grep -q '^SPORTS_BUILD_AURORA_SMOKE:BOOL=ON$' "$SPORTS_BUILD_DIR/CMakeCache.txt"; then
    cmake --build "$SPORTS_BUILD_DIR" --target aurora-smoke
fi
if "$companion"; then
    "$six/build-game.sh" --aurora-build "$SPORTS_BUILD_DIR"
fi
if "$pi"; then
    bash scripts/package-pi4.sh
fi
