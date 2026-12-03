#!/usr/bin/env bash
set -euo pipefail
umask 077
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

if (( $# > 1 )) || [[ ${1:-} != "" && $1 != --check ]]; then
    printf 'Usage: %s [--check]\n' "$0" >&2
    exit 2
fi

if [[ $(uname -s) != Linux || $(uname -m) != x86_64 ]]; then
    printf '%s\n' 'The startup probe currently targets Linux x86-64.' >&2
    exit 2
fi

cxx=${CXX:-clang++}
upstream=third_party/wiicompiled
runtime="$upstream/runtime"
probe=runtime/startup_probe
generated=work/rspe01_01/mapped
output=work/rspe01_01/native-probe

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

flags=(-std=c++20 -O1 -march=x86-64-v3 -fno-fast-math -ffp-contract=off
       -ffunction-sections -fdata-sections -Iruntime "-I$runtime/include"
       "-I$runtime/third_party/libco")
if [[ -n ${GCC_INSTALL_DIR:-} ]]; then
    flags+=("--gcc-install-dir=$GCC_INSTALL_DIR")
fi

sources=("$probe/probe.cpp" "runtime/hw/processor_interface.cpp"
         "runtime/hw/interrupt_controllers.cpp" "runtime/hw/audio_interface.cpp"
         "runtime/hw/dsp_controller.cpp" "runtime/hw/mi_controller.cpp"
         "runtime/hw/exi_controller.cpp" "runtime/hw/si_controller.cpp" "runtime/hw/video_interface.cpp"
         "runtime/hw/gx_interface.cpp" "runtime/hw/wii_boot_state.cpp"
         "runtime/hle/bt_hci_device.cpp" "runtime/hle/exi_hle.cpp"
         "runtime/hle/ios_kernel.cpp" "runtime/hle/ios_hle.cpp"
         "runtime/hle/os_alarm_hle.cpp" "runtime/hle/os_thread_hle.cpp"
         "runtime/hle/vi_hle.cpp"
         "$runtime/src/host_context.cpp" "$runtime/third_party/libco/libco.c"
         "$runtime/src/ppc_helpers.cpp" "$runtime/src/fpu_helpers.cpp"
         "$runtime/src/ppc_quantized.cpp"
         "$generated/data_sections_init.cpp" "$generated/data_sections_init_blobs.S")
pattern='^PROBE_FUNCTION\([A-F0-9]{8}, (func_[A-F0-9]{8})\)'
while IFS= read -r line; do
    if [[ $line =~ $pattern ]]; then
        sources+=("$generated/functions/${BASH_REMATCH[1]}.cpp")
    elif [[ -n $line && $line != //* ]]; then
        printf 'Invalid probe function: %s\n' "$line" >&2
        exit 2
    fi
done < "$probe/guest_functions.inc"

mkdir -p "$output/tmp" "$output/obj/runtime" "$output/obj/generated"
export TMPDIR="$PWD/$output/tmp"

flags_stamp="$output/obj/flags.stamp"
printf '%s\n' "$cxx" "${flags[@]}" > "$flags_stamp.tmp"
if [[ ! -f $flags_stamp ]] || ! cmp -s "$flags_stamp.tmp" "$flags_stamp"; then
    rm -rf "$output/obj/generated"/*.o
    mv "$flags_stamp.tmp" "$flags_stamp"
else
    rm -f "$flags_stamp.tmp"
fi

objects=()
compile_jobs=()
for src in "${sources[@]}"; do
    base=$(basename -- "$src")
    if [[ $src == "$generated/functions/"* ]]; then
        obj="$output/obj/generated/${base}.o"
        objects+=("$obj")
        if [[ ! -f $obj || $src -nt $obj ]]; then
            compile_jobs+=("$src" "$obj")
        fi
    else
        safe=${src//\//_}
        obj="$output/obj/runtime/${safe}.o"
        objects+=("$obj")
        compile_jobs+=("$src" "$obj")
    fi
done

if (( ${#compile_jobs[@]} > 0 )); then
    jobs=$(nproc 2>/dev/null || echo 4)
    printf '%s\0' "${compile_jobs[@]}" | xargs -0 -n 2 -P "$jobs" bash -c '
        cxx=$1; shift
        src=${@: -2:1}
        obj=${@: -1:1}
        flags=("${@:1:$#-2}")
        if [[ $src == *.S ]]; then
            "$cxx" -c "$src" -o "$obj"
        elif [[ $src == *.c ]]; then
            c_flags=()
            for f in "${flags[@]}"; do
                [[ $f == -std=* ]] || c_flags+=("$f")
            done
            "$cxx" -x c -std=c11 "${c_flags[@]}" -c "$src" -o "$obj"
        else
            "$cxx" "${flags[@]}" -c "$src" -o "$obj"
        fi
    ' _ "$cxx" "${flags[@]}"
fi

link_flags=(-Wl,--gc-sections,-z,noexecstack)
if [[ -n ${GCC_INSTALL_DIR:-} ]]; then
    link_flags+=("--gcc-install-dir=$GCC_INSTALL_DIR")
fi
"$cxx" "${link_flags[@]}" "${objects[@]}" -o "$output/startup-probe"
printf 'Built %s/startup-probe\n' "$output"

if [[ ${1:-} == --check ]]; then
    trace="$output/check.log"
    status=0
    timeout 15s "$output/startup-probe" > "$trace" 2>&1 || status=$?
    if [[ $status != 20 ]] ||
        ! grep -Fxq '[probe] entering translated Wii Sports startup at 0x80006124' "$trace" ||
        ! grep -Fxq '[probe] translated target not linked into probe at 0x801838f8 (guest function 0x80183ee4)' "$trace"; then
        printf 'Startup did not reach the expected checkpoint (exit %s); see %s.\n' "$status" "$trace" >&2
        exit 1
    fi
    printf '%s\n' 'Startup checkpoint verified: main (0x80183ee4) completed framework init and reached mainLoop (0x801838f8).'
fi
