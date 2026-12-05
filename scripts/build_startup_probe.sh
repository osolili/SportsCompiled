#!/usr/bin/env bash
set -euo pipefail
umask 077
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

check=false
all_functions=false
aurora_build=
static_link=false
target_flags=()
while (( $# )); do
    case $1 in
        --check) check=true; shift ;;
        --all-functions) all_functions=true; shift ;;
        --static) static_link=true; shift ;;
        --target)
            target_flags=("--target=${2:?--target requires a Clang target triple}")
            shift 2 ;;
        --aurora-build)
            aurora_build=${2:?--aurora-build requires a configured runtime/renderer CMake directory}
            shift 2 ;;
        *) printf 'Usage: %s [--check] [--all-functions] [--target TRIPLE] [--static] [--aurora-build PATH]\n' "$0" >&2; exit 2 ;;
    esac
done

if [[ $(uname -s) != Linux ]]; then
    printf '%s\n' 'Build the startup probe on Linux.' >&2
    exit 2
fi

cxx=${CXX:-clang++}
target=$("$cxx" "${target_flags[@]}" -dumpmachine)
output=work/rspe01_01/native-probe
case "$target" in
    aarch64*-linux-gnu*) cpu_flag=-mcpu=cortex-a72; output+=-aarch64 ;;
    x86_64*-linux-gnu*) cpu_flag=-march=x86-64-v3 ;;
    *) printf 'Unsupported compiler target: %s\n' "$target" >&2; exit 2 ;;
esac
if $static_link && [[ -n $aurora_build ]]; then
    printf '%s\n' '--static is for the headless executable.' >&2
    exit 2
fi
upstream=third_party/wiicompiled
runtime="$upstream/runtime"
probe=runtime/startup_probe
generated=work/rspe01_01/mapped

expected=$(python3 -c 'import configparser; c = configparser.ConfigParser(); c.read("deps.lock"); print(c["wiicompiled"]["commit"])')
actual=$(git -C "$upstream" rev-parse --verify HEAD 2>/dev/null || true)
if [[ $actual != "$expected" ]]; then
    printf '%s\n' 'Check out the WiiCompiled commit in deps.lock first.' >&2
    exit 2
fi

if [[ ! -s "$generated/data_sections_init_blobs.S" ]]; then
    printf '%s\n' 'Generate the translated sources and data initializer first (docs/port-plan.md).' >&2
    exit 2
fi

flags=("${target_flags[@]}" -std=c++20 -O1 "$cpu_flag" -fno-fast-math -ffp-contract=off
       -ffunction-sections -fdata-sections -Iruntime "-I$runtime/include"
       "-I$runtime/third_party/libco")
if [[ -n ${GCC_INSTALL_DIR:-} ]]; then
    flags+=("--gcc-install-dir=$GCC_INSTALL_DIR")
fi

sources=("$probe/probe.cpp" "$probe/dsu_client.cpp" "$probe/wiimote_linux.cpp" "runtime/hw/processor_interface.cpp"
         "runtime/hw/interrupt_controllers.cpp" "runtime/hw/audio_interface.cpp"
         "runtime/hw/ax_mixer.cpp" "runtime/hw/dsp_controller.cpp" "runtime/hw/mi_controller.cpp"
         "runtime/hw/exi_controller.cpp" "runtime/hw/si_controller.cpp" "runtime/hw/video_interface.cpp"
         "runtime/hw/gx_interface.cpp" "runtime/hw/wii_boot_state.cpp"
         "runtime/hle/bt_hci_device.cpp" "runtime/hle/exi_hle.cpp" "runtime/hle/extracted_disc.cpp"
         "runtime/hle/ios_kernel.cpp" "runtime/hle/ios_hle.cpp"
         "runtime/hle/os_alarm_hle.cpp" "runtime/hle/os_thread_hle.cpp"
         "runtime/hle/vi_hle.cpp"
         "$runtime/src/host_context.cpp" "$runtime/third_party/libco/libco.c"
         "$runtime/src/ppc_helpers.cpp" "$runtime/src/fpu_helpers.cpp"
         "$runtime/src/ppc_quantized.cpp"
         "$generated/data_sections_init.cpp" "$generated/data_sections_init_blobs.S")

mkdir -p "$output/tmp" "$output/obj/runtime" "$output/obj/generated" "$output/obj/shards"
export TMPDIR="$PWD/$output/tmp"
if $all_functions; then
    all_inc="$PWD/$output/all_guest_functions.inc"
    unity_dir="$PWD/$output/unity_shards"
    mkdir -p "$unity_dir"
    python3 - "$PWD/$generated/functions" "$all_inc" "$unity_dir" <<'PY'
import re, sys
from pathlib import Path
fn_dir, out_inc, unity_dir = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
entries = []
for p in fn_dir.iterdir():
    m = re.fullmatch(r"func_([0-9A-Fa-f]{8})\.cpp", p.name)
    if m:
        addr = m.group(1).upper()
        entries.append((int(addr, 16), addr))
entries.sort()
content = "".join(f"PROBE_FUNCTION({addr}, func_{addr})\n" for _, addr in entries)
if not out_inc.exists() or out_inc.read_text() != content:
    out_inc.write_text(content)

shards = 72
for idx in range(shards):
    chunk = entries[idx::shards]
    shard_path = unity_dir / f"unity_{idx:02d}.cpp"
    body = "".join(f'#include "{fn_dir}/func_{addr}.cpp"\n' for _, addr in chunk)
    if not shard_path.exists() or shard_path.read_text() != body:
        shard_path.write_text(body)
PY
    for shard in "$output/unity_shards"/unity_*.cpp; do
        sources+=("$shard")
    done
else
    pattern='^PROBE_FUNCTION\([A-F0-9]{8}, (func_[A-F0-9]{8})\)'
    while IFS= read -r line; do
        if [[ $line =~ $pattern ]]; then
            sources+=("$generated/functions/${BASH_REMATCH[1]}.cpp")
        elif [[ -n $line && $line != //* ]]; then
            printf 'Invalid probe function: %s\n' "$line" >&2
            exit 2
        fi
    done < "$probe/guest_functions.inc"
fi

export SPORTS_BUILD_CACHE_DIR=""
if [[ -n $aurora_build ]]; then
    if [[ ! -f $aurora_build/CMakeCache.txt ]]; then
        printf '%s\n' 'Configure runtime/renderer with CMake before passing --aurora-build.' >&2
        exit 2
    fi
    mkdir -p "$output/aurora-cache"
    SPORTS_BUILD_CACHE_DIR="$PWD/$output/aurora-cache"
fi

flags_stamp="$output/obj/flags.stamp"
printf '%s\n' "$cxx" "${flags[@]}" > "$flags_stamp.tmp"
if [[ ! -f $flags_stamp ]] || ! cmp -s "$flags_stamp.tmp" "$flags_stamp"; then
    rm -rf "$output/obj/generated"/*.o "$output/obj/shards"/*.o
    mv "$flags_stamp.tmp" "$flags_stamp"
else
    rm -f "$flags_stamp.tmp"
fi

objects=()
compile_jobs=()
for src in "${sources[@]}"; do
    base=${src##*/}
    if [[ $src == "$generated/functions/"* ]]; then
        obj="$output/obj/generated/${base}.o"
        objects+=("$obj")
        if [[ ! -f $obj || $src -nt $obj ]]; then
            compile_jobs+=("$src" "$obj")
        fi
    elif [[ $src == "$output/unity_shards/"* ]]; then
        obj="$output/obj/shards/${base}.o"
        objects+=("$obj")
        if [[ ! -f $obj || $src -nt $obj ]]; then
            compile_jobs+=("$src" "$obj")
        fi
    else
        safe=${src//\//_}
        obj="$output/obj/runtime/${safe}.o"
        if [[ $src == runtime/startup_probe/probe.cpp ]]; then
            probe_suffix=""
            $all_functions && probe_suffix+=".all"
            [[ -n $SPORTS_BUILD_CACHE_DIR ]] && probe_suffix+=".aurora"
            obj=${obj%.o}${probe_suffix}.o
        fi
        objects+=("$obj")
        compile_jobs+=("$src" "$obj")
    fi
done

if (( ${#compile_jobs[@]} > 0 )); then
    jobs=${JOBS:-$(nproc)}
    [[ $jobs =~ ^[1-9][0-9]*$ ]] || { echo "JOBS must be a positive integer." >&2; exit 2; }
    export SPORTS_ALL_FUNCTIONS_INC=""
    $all_functions && export SPORTS_ALL_FUNCTIONS_INC="$all_inc"
    export SPORTS_SHARD_INCLUDE="$PWD/$generated/build_shards/base_common"
    printf '%s\0' "${compile_jobs[@]}" | xargs -0 -n 2 -P "$jobs" bash -c '
        cxx=$1; shift
        src=${@: -2:1}
        obj=${@: -1:1}
        flags=("${@:1:$#-2}")
        if [[ $src == *.c ]]; then
            c_flags=()
            for f in "${flags[@]}"; do
                [[ $f == -std=* ]] || c_flags+=("$f")
            done
            "$cxx" -x c -std=c11 "${c_flags[@]}" -c "$src" -o "$obj"
        elif [[ $src == *.S ]]; then
            asm_flags=()
            for f in "${flags[@]}"; do
                [[ $f != --target=* ]] || asm_flags+=("$f")
            done
            "$cxx" "${asm_flags[@]}" -c "$src" -o "$obj"
        else
            if [[ $src == */build_shards/base_common/* ]]; then
                flags+=("-I$SPORTS_SHARD_INCLUDE")
            fi
            if [[ $src == runtime/startup_probe/probe.cpp ]]; then
                [[ -n ${SPORTS_ALL_FUNCTIONS_INC:-} ]] && flags+=("-DSPORTS_GUEST_FUNCTIONS_INC=\"$SPORTS_ALL_FUNCTIONS_INC\"")
                [[ -n $SPORTS_BUILD_CACHE_DIR ]] && flags+=(-DSPORTS_ENABLE_AURORA "-DSPORTS_AURORA_CACHE_DIR=\"$SPORTS_BUILD_CACHE_DIR\"")
            fi
            "$cxx" "${flags[@]}" -c "$src" -o "$obj"
        fi
    ' _ "$cxx" "${flags[@]}"
fi

link_flags=("${target_flags[@]}" -Wl,--gc-sections,-z,noexecstack)
if [[ -n ${GCC_INSTALL_DIR:-} ]]; then
    link_flags+=("--gcc-install-dir=$GCC_INSTALL_DIR")
fi
if $static_link; then
    link_flags+=(-static)
fi
if [[ -n $aurora_build ]]; then
    object_list="$PWD/$output/obj/aurora-objects.txt"
    for obj in "${objects[@]}"; do
        printf '%s/%s\n' "$PWD" "$obj"
    done > "$object_list"
    cmake -S runtime/renderer -B "$aurora_build" \
        "-DSPORTS_STARTUP_PROBE_OBJECT_LIST=$object_list" \
        "-DSPORTS_STARTUP_PROBE_SOURCES=$PWD/$probe/aurora_bridge.cpp;$PWD/$probe/host_audio.cpp"
    cmake --build "$aurora_build" --target startup-probe
    executable="$aurora_build/startup-probe"
else
    executable="$output/startup-probe"
    "$cxx" "${link_flags[@]}" "${objects[@]}" -o "$executable"
fi
printf 'Built %s\n' "$executable"

if $check; then
    trace="$output/check.log"
    status=0
    runner=()
    check_timeout=15s
    if [[ $target == aarch64* && $(uname -m) != aarch64 ]]; then
        runner=("${QEMU_AARCH64:-qemu-aarch64}" -cpu cortex-a72)
        check_timeout=60s
    fi
    timeout "$check_timeout" "${runner[@]}" "$executable" > "$trace" 2>&1 || status=$?
    if [[ $status != 20 ]] ||
        ! grep -Fxq '[probe] entering translated Wii Sports startup at 0x80006124' "$trace" ||
        ! grep -Fxq '[probe] entering translated mainLoop at 0x801838f8' "$trace" ||
        ! grep -Fxq '[probe] mainLoop requires a local disc; pass --disc-dir PATH' "$trace"; then
        printf 'Startup did not reach the expected checkpoint (exit %s); see %s.\n' "$status" "$trace" >&2
        exit 1
    fi
    printf '%s\n' 'Startup checkpoint verified: mainLoop (0x801838f8) reached the disc handoff.'
fi
