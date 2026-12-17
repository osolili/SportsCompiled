#!/usr/bin/env bash
# Create a private ARM64 archive from finished builds. Stage from scratch
# so local saves, measurement logs and the toolchain cannot enter the tar.
set -euo pipefail
if (( $# )); then
    echo "Usage: scripts/package-pi4.sh"
    echo "Package existing ARM64 builds with your own extract. Run scripts/build-games.sh --pi4 to rebuild."
    if (( $# == 1 )) && [[ $1 == -h || $1 == --help ]]; then exit 0; fi
    exit 2
fi
umask 077
export LC_ALL=C
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
out="$PWD/work/pi4"
graphics=${SPORTS_BUILD_DIR:-$out/renderer}
headless=work/rspe01_01/native-probe-aarch64
disc=${SPORTS_DISC_DIR:-work/rspe01_01/disc}
six=${SIX_PLAYER_DIR:-../WiiSportsSixPlayerTennis}
if [[ -d $out/tools/usr/bin ]]; then
    export PATH="$out/tools/usr/bin:$PATH"
    export LD_LIBRARY_PATH="$out/tools/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
strip_tool=${STRIP:-aarch64-linux-gnu-strip}
if [[ $(uname -m) == aarch64 ]]; then strip_tool=${STRIP:-strip}; fi
mkdir -p "$out/transfer"
stage=$(mktemp -d "$out/.pi4.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
name=sportscompiled-pi4
bundle="$stage/$name"
mkdir -p "$bundle"/{disc/sys,packaging/linux,scripts}
binary() {
    local input=$1 target=$bundle/$2
    if [[ ! -x $input ]] || ! readelf -h "$input" | grep -E 'Machine: +AArch64' >/dev/null; then
        echo "Missing ARM64 program $input. Run scripts/build-games.sh --pi4." >&2
        exit 1
    fi
    "$strip_tool" --strip-all -o "$target" "$input"
    if readelf -d "$target" | grep -E 'RPATH|RUNPATH' >/dev/null; then
        patchelf --remove-rpath "$target"
    fi
    chmod 700 "$target"
}
binary "$graphics/startup-probe" sportscompiled
binary "$graphics/six-player-tennis" six-player-tennis
if grep -q '^SPORTS_BUILD_AURORA_SMOKE:BOOL=ON$' "$graphics/CMakeCache.txt"; then
    binary "$graphics/aurora-smoke" aurora-smoke
fi
binary "$headless/startup-probe" sportscompiled-headless
binary "$headless/six-player-tennis" six-player-headless
binary "$out/court-check" court-check
ln "$bundle/sportscompiled-headless" "$bundle/bowling-headless"
install -m700 play.sh "$bundle/"
install -m700 scripts/setup-wiimotes.sh scripts/benchmark.py scripts/pair_wiimotes.py "$bundle/scripts/"
install -m600 packaging/linux/70-sportscompiled-wiimote.rules "$bundle/packaging/linux/"
install -m600 docs/pi-first-game.md docs/wii-remotes-linux.md "$bundle/"
install -m600 "$six/README.md" "$bundle/six-player-tennis.md"
install -m600 packaging/linux/pi4-readme.txt "$bundle/README.txt"
install -m600 "$disc/sys/boot.bin" "$disc/sys/fst.bin" "$bundle/disc/sys/"
if [[ -n $(find "$disc/files" ! -type f ! -type d -print -quit) ]]; then
    echo "Expected only regular files and directories in the extracted filesystem." >&2
    exit 1
fi
cp -R --reflink=auto -- "$disc/files" "$bundle/disc/files"
chmod -R u+rwX,go-rwx "$bundle/disc"
(
    cd "$bundle"
    find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
)
archive=$name.tar.gz
tar -C "$stage" --owner=0 --group=0 --numeric-owner -cf - "$name" | gzip -1 > "$stage/$archive"
(cd "$stage" && sha256sum "$archive" > "$archive.sha256" && sha256sum -c "$archive.sha256")
# Preserve a pre-existing transfer folder, including any saves put there.
# Build the archive from the clean stage, then update only the installed files.
mkdir -p "$out/transfer/$name"
cp -a --remove-destination -- "$bundle/." "$out/transfer/$name/"
mv -f -- "$stage/$archive" "$stage/$archive.sha256" "$out/"
echo "Private build with game data. Keep $out/$archive on your own machines."
