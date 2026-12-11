#!/bin/bash
# Builds the C++ reference renderer from carve-daw's unmodified Wavetable
# kernel (src/kernels/wavetable/WavetableDsp.cpp, WavetableEngine.cpp,
# WavetableParams.cpp) and JUCE's sources from carve-daw's dependency cache:
#
#   ref_nofma            -ffp-contract=off: no fused multiply-add, like Rust
#   ref_default          carve-daw's own flags (clang on arm64 fuses a*b+c)
#   ref_fallback_nofma   -ffp-contract=off and JUCE_USE_VDSP_FRAMEWORK=0:
#                        tables built with JUCE's own FFT, as carve-daw does
#                        on Linux / Windows (compare with `--features portable-fft`)
#
# The kernel's flags are the ones carve-daw's build uses for WavetableDsp.cpp
# (from its compile_commands.json), minus warnings and the output arguments.
# Nothing in carve-daw is written to.
#
#   CARVE_DAW=<carve-daw checkout, configured>  default: the carve-daw checkout carve-core sits in
#   BUILD_DIR=<where objects go>                default: $TMPDIR/carve-core-wavetable-ref
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
CARVE_DAW="${CARVE_DAW:-$(cd "$here/../../.." && pwd)}"
BUILD_DIR="${BUILD_DIR:-${TMPDIR:-/tmp}/carve-core-wavetable-ref}"
mkdir -p "$BUILD_DIR"

db="$CARVE_DAW/build/compile_commands.json"
[ -f "$db" ] || { echo "no $db: configure carve-daw first" >&2; exit 1; }

# The compiler and flags for WavetableDsp.cpp, minus warnings, -o and -c.
flags_file="$BUILD_DIR/flags.txt"
python3 - "$db" > "$flags_file" <<'EOF'
import json, shlex, sys
for e in json.load(open(sys.argv[1])):
    if e["file"].endswith("src/kernels/wavetable/WavetableDsp.cpp"):
        args = shlex.split(e.get("command") or " ".join(map(shlex.quote, e["arguments"])))
        break
else:
    sys.exit("WavetableDsp.cpp not in compile_commands.json")
out, skip = [], 0
for i, a in enumerate(args):
    if skip:
        skip -= 1
        continue
    if a == "-Xclang" and i + 1 < len(args) and args[i + 1] in ("-include-pch", "-include"):
        skip = 3
        continue
    if a in ("-o", "-c"):
        skip = 1
        continue
    if a.startswith("-W") or a.endswith(".cpp"):
        continue
    out.append(a)
print(" ".join(shlex.quote(a) for a in out))
EOF
eval "ALL=($(cat "$flags_file"))"
CXX="${ALL[0]}"
FLAGS=("${ALL[@]:1}")

# The JUCE modules directory is the -isystem argument.
juce=""
for ((i = 0; i < ${#FLAGS[@]}; i++)); do
    # Other -isystem dirs come too (carve-core/include): take JUCE's.
    [ "${FLAGS[$i]}" = "-isystem" ] && [ -d "${FLAGS[$((i + 1))]}/juce_core" ] && juce="${FLAGS[$((i + 1))]}"
done
[ -d "$juce/juce_core" ] || { echo "JUCE modules not found (got '$juce')" >&2; exit 1; }

# carve-daw builds the JUCE modules themselves with -I, not -isystem (under
# -isystem juce_audio_basics.mm does not compile on current SDKs).
MODFLAGS=()
for a in "${FLAGS[@]}"; do
    [ "$a" = "-isystem" ] && MODFLAGS+=(-I) || MODFLAGS+=("$a")
done

modules=(juce_core juce_events juce_data_structures juce_audio_basics juce_audio_formats juce_dsp)
kernel=(WavetableDsp WavetableEngine WavetableParams)
frameworks=(-framework Accelerate -framework AudioToolbox -framework CoreAudio -framework CoreMIDI
            -framework Foundation -framework AppKit -framework IOKit -framework Security -framework QuartzCore)

compile() { # <out.o> <src> <extra flags...>
    local out="$1" src="$2"
    shift 2
    if [ ! -f "$out" ] || [ "$src" -nt "$out" ] || [ "$0" -nt "$out" ]; then
        echo "  $(basename "$out")"
        "$CXX" "${FLAGS[@]}" "$@" -w -c "$src" -o "$out"
    fi
}

compile_module() { # <out.o> <src> <extra flags...>
    local out="$1" src="$2"
    shift 2
    if [ ! -f "$out" ] || [ "$0" -nt "$out" ]; then
        echo "  $(basename "$out")"
        "$CXX" "${MODFLAGS[@]}" "$@" -w -c "$src" -o "$out"
    fi
}

variant() { # <name> <extra flags...>
    local name="$1"
    shift
    local dir="$BUILD_DIR/$name"
    mkdir -p "$dir"
    echo "$name: $*"
    local objs=()
    for m in "${modules[@]}"; do
        # The FFT choice is juce_dsp's alone; juce_audio_basics needs
        # Accelerate's headers (for os_workgroup) whatever it is.
        if [ "$m" = juce_dsp ]; then
            compile_module "$dir/$m.o" "$juce/$m/$m.mm" "$@" ${FFT_FLAGS:-}
        else
            compile_module "$dir/$m.o" "$juce/$m/$m.mm" "$@"
        fi
        objs+=("$dir/$m.o")
    done
    compile_module "$dir/compilation_time.o" "$juce/juce_core/juce_core_CompilationTime.cpp" "$@"
    objs+=("$dir/compilation_time.o")
    for k in "${kernel[@]}"; do
        compile "$dir/$k.o" "$CARVE_DAW/src/kernels/wavetable/$k.cpp" "$@"
        objs+=("$dir/$k.o")
    done
    compile "$dir/ref_render.o" "$here/ref_render.cpp" -I "$CARVE_DAW/src" "$@"
    "$CXX" "${FLAGS[@]}" "$@" "${objs[@]}" "$dir/ref_render.o" "${frameworks[@]}" -o "$BUILD_DIR/ref_$name"
}

# Flags given later win, so -ffp-contract=off overrides the default "on".
pids=()
variant nofma -ffp-contract=off & pids+=($!)
variant default & pids+=($!)
FFT_FLAGS=-DJUCE_USE_VDSP_FRAMEWORK=0 variant fallback_nofma -ffp-contract=off & pids+=($!)
for p in "${pids[@]}"; do wait "$p"; done

echo "built: $BUILD_DIR/ref_{nofma,default,fallback_nofma}"
