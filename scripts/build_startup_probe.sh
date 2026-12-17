#!/usr/bin/env bash
set -euo pipefail
umask 077
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

check=false
all_functions=false
aurora_build=
tennis_mod=
tennis_overlay=
binary=startup-probe
static_link=false
target_flags=()
while (( $# )); do
    case $1 in
        --check) check=true; shift ;;
        --all-functions) all_functions=true; shift ;;
        --static) static_link=true; shift ;;
        --tennis-mod)
            tennis_mod=$(realpath -- "${2:?--tennis-mod requires a C++ source file}")
            [[ -f $tennis_mod && $tennis_mod == *.cpp ]] || { echo "Expected a Tennis mod .cpp file." >&2; exit 2; }
            binary=six-player-tennis
            all_functions=true
            shift 2 ;;
        --tennis-overlay)
            tennis_overlay=$(realpath -- "${2:?--tennis-overlay requires a C++ source file}")
            [[ -f $tennis_overlay && $tennis_overlay == *.cpp ]] || { echo "Expected a Tennis overlay .cpp file." >&2; exit 2; }
            shift 2 ;;
        --target)
            target_flags=("--target=${2:?--target requires a Clang target triple}")
            shift 2 ;;
        --aurora-build)
            aurora_build=${2:?--aurora-build requires a configured runtime/renderer CMake directory}
            shift 2 ;;
        *) printf 'Usage: %s [--check] [--all-functions] [--target TRIPLE] [--static] [--aurora-build PATH] [--tennis-mod FILE.cpp [--tennis-overlay FILE.cpp]]\n' "$0" >&2; exit 2 ;;
    esac
done

if [[ -n $tennis_overlay && -z $tennis_mod ]]; then
    echo "--tennis-overlay requires --tennis-mod." >&2
    exit 2
fi
if [[ $(uname -s) != Linux ]]; then
    printf '%s\n' 'Build the startup probe on Linux.' >&2
    exit 2
fi

cxx=${CXX:-clang++}
target=$("$cxx" "${target_flags[@]}" -dumpmachine)
output=work/rspe01_01/native-probe
case "$target" in
    aarch64*-linux-gnu*) cpu_flag=-mcpu=cortex-a72; optimize=-O2; output+=-aarch64 ;;
    x86_64*-linux-gnu*) cpu_flag=-march=x86-64; optimize=-O1 ;;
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

runtime_include="$PWD/$runtime/include"
if [[ $target == x86_64*-linux-gnu* ]]; then
    compat_patch="$PWD/patches/wiicompiled-x86-64.patch"
    compat_root="$PWD/$output/wiicompiled-$expected-$(git hash-object "$compat_patch")"
    if [[ ! -d $compat_root ]]; then
        mkdir -p "$output"
        compat_tmp=$(mktemp -d "$PWD/$output/wiicompiled.XXXXXX")
        trap 'rm -rf -- "$compat_tmp"' EXIT
        git -C "$upstream" archive "$expected" runtime/include | tar -xf - -C "$compat_tmp"
        GIT_CEILING_DIRECTORIES="$PWD/$output" \
            git -C "$compat_tmp" apply --no-index "$compat_patch"
        mv -T "$compat_tmp" "$compat_root"
        trap - EXIT
    fi
    runtime_include="$compat_root/runtime/include"
fi

flags=("${target_flags[@]}" -std=c++20 "$optimize" "$cpu_flag" -fno-fast-math -ffp-contract=off
       -ffunction-sections -fdata-sections -Iruntime "-I$runtime_include"
       "-I$runtime/third_party/libco")
# The runner checks every mapping's alignment before it executes guest
# code. All accepted kernels use the same flat access policy. Let Clang
# fold it at each translated load and store, just as it does on x86-64.
if [[ $target == aarch64*-linux-gnu* ]]; then
    flags+=(-DMKW_GUEST_FLAT_FIXED_PAGE_SIZE=1)
fi
if [[ -n ${GCC_INSTALL_DIR:-} ]]; then
    flags+=("--gcc-install-dir=$GCC_INSTALL_DIR")
fi

sources=("$probe/probe.cpp" "$probe/wiimote_linux.cpp" "runtime/hw/processor_interface.cpp"
         "$probe/tennis_target_check.cpp" "runtime/tennis/player_ball.cpp" "runtime/tennis/intercept.cpp"
         "runtime/tennis/shot.cpp" "runtime/tennis/movement.cpp" "runtime/hle/affine.cpp" "runtime/hle/rotation.cpp"
         "runtime/hle/square_root.cpp" "runtime/hle/gx_transform.cpp" "runtime/hle/frustum.cpp" "runtime/hle/mesh.cpp"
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
if [[ -n $tennis_mod ]]; then
    sources+=("$tennis_mod")
fi

mkdir -p "$output/tmp" "$output/obj/runtime" "$output/obj/generated" "$output/obj/shards"
export TMPDIR="$PWD/$output/tmp"
if $all_functions; then
    python3 scripts/probe_function_table.py "$generated" "$output"
    table="$output/all_guest_functions.inc"
    for shard in "$output/unity_shards"/unity_*.cpp; do
        sources+=("$shard")
    done
else
    python3 scripts/probe_function_table.py "$generated" "$output" --subset "$probe/guest_functions.inc"
    table="$output/subset_guest_functions.inc"
    while IFS=' ,' read -r _ function _; do
        sources+=("$generated/functions/$function.cpp")
    done < "$table"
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
        [[ $src != "$tennis_mod" ]] || safe=tennis_mod.cpp
        obj="$output/obj/runtime/${safe}.o"
        if [[ $src == runtime/startup_probe/probe.cpp ]]; then
            probe_suffix=""
            $all_functions && probe_suffix+=".all"
            [[ -n $tennis_mod ]] && probe_suffix+=".mod"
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
    export SPORTS_FUNCTION_TABLE="$PWD/$table"
    export SPORTS_TENNIS_MOD_SOURCE="$tennis_mod"
    export SPORTS_TENNIS_OVERLAY="$tennis_overlay"
    export SPORTS_SHARD_INCLUDE="$PWD/$generated/build_shards/base_common"
    printf '%s\0' "${compile_jobs[@]}" | xargs -0 -n 2 -P "$jobs" bash -c '
        cxx=$1; shift
        src=${@: -2:1}
        obj=${@: -1:1}
        flags=("${@:1:$#-2}")
        # Optimize the host hot paths even with lighter desktop builds
        # of the generated code. Retain strict guest floating-point behavior.
        if [[ $src == runtime/* || $src == "$SPORTS_TENNIS_MOD_SOURCE" ]]; then
            flags+=(-O2)
        fi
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
                [[ -n $SPORTS_TENNIS_MOD_SOURCE ]] && flags+=(-DSPORTS_TENNIS_MOD)
                [[ -n $SPORTS_BUILD_CACHE_DIR && -n $SPORTS_TENNIS_OVERLAY ]] && flags+=(-DSPORTS_TENNIS_OVERLAY)
                flags+=("-DSPORTS_GUEST_FUNCTIONS_INC=\"$SPORTS_FUNCTION_TABLE\"")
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
    [[ -z $tennis_mod ]] || object_list="$PWD/$output/obj/aurora-mod-objects.txt"
    for obj in "${objects[@]}"; do
        printf '%s/%s\n' "$PWD" "$obj"
    done > "$object_list"
    renderer_sources="$PWD/$probe/aurora_bridge.cpp;$PWD/$probe/host_audio.cpp;$PWD/$probe/remote_overlay.cpp"
    [[ -z $tennis_overlay ]] || renderer_sources+=";$tennis_overlay"
    cmake -S runtime/renderer -B "$aurora_build" \
        "-DSPORTS_STARTUP_PROBE_OUTPUT_NAME=$binary" \
        "-DSPORTS_WIICOMPILED_INCLUDE_DIR=$runtime_include" \
        "-DSPORTS_STARTUP_PROBE_OBJECT_LIST=$object_list" \
        "-DSPORTS_STARTUP_PROBE_SOURCES=$renderer_sources"
    cmake --build "$aurora_build" --target startup-probe
    executable="$aurora_build/$binary"
else
    executable="$output/$binary"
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
