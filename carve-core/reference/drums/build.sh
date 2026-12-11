#!/bin/bash
# Builds the C++ reference renderer twice from carve-daw's unmodified sources:
#
#   ref_render_nofma   -ffp-contract=off: no fused multiply-add, like Rust
#   ref_render_default carve-daw's own flags (clang on arm64 fuses a*b+c)
#
# The plugin sources (DrumSynthPlugin, GabberKickPlugin, GabberKickDsp,
# DrumSynthPresets) are compiled here with the exact flags carve-daw's build
# uses (taken from its compile_commands.json, minus the precompiled header and
# warnings), then linked against carve-daw's prebuilt libcarve-engine.a
# (tracktion_engine + JUCE). Nothing in carve-daw is written to.
#
#   CARVE_DAW=<carve-daw checkout, built>   default: ../carve-daw next to carve-core
#   BUILD_DIR=<where objects go>            default: $TMPDIR/carve-core-drums-ref
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
CARVE_DAW="${CARVE_DAW:-$(cd "$here/../../.." && pwd)/carve-daw}"
BUILD_DIR="${BUILD_DIR:-${TMPDIR:-/tmp}/carve-core-drums-ref}"
mkdir -p "$BUILD_DIR"

db="$CARVE_DAW/build/compile_commands.json"
[ -f "$db" ] || { echo "no $db: build carve-daw first" >&2; exit 1; }
[ -f "$CARVE_DAW/build/libcarve-engine.a" ] || { echo "no libcarve-engine.a in $CARVE_DAW/build" >&2; exit 1; }

# The flags carve-daw compiles DrumSynthPlugin.cpp with, minus the PCH,
# warnings and output/input arguments.
flags_file="$BUILD_DIR/flags.txt"
python3 - "$db" > "$flags_file" <<'EOF'
import json, shlex, sys
for e in json.load(open(sys.argv[1])):
    if e["file"].endswith("src/plugins/DrumSynthPlugin.cpp") and "/carve-core.dir/" in e.get("command", e.get("output", "")):
        args = shlex.split(e["command"])[1:]
        break
else:
    sys.exit("DrumSynthPlugin.cpp not in compile_commands.json")
out, skip = [], 0
for i, a in enumerate(args):
    if skip:
        skip -= 1
        continue
    if a == "-Xclang" and i + 1 < len(args) and args[i + 1] in ("-include-pch", "-include"):
        skip = 3
        continue
    if a == "-Xclang" and i + 1 < len(args) and args[i + 1] == "-fno-pch-timestamp":
        skip = 1
        continue
    if a in ("-o", "-c"):
        skip = 1
        continue
    if a.startswith("-W") or a == "-fpch-instantiate-templates":
        continue
    out.append(a)
print(" ".join(shlex.quote(a) for a in out))
EOF
eval "FLAGS=($(cat "$flags_file"))"

sources=(
    "$CARVE_DAW/src/plugins/DrumSynthPlugin.cpp"
    "$CARVE_DAW/src/plugins/GabberKickPlugin.cpp"
    "$CARVE_DAW/src/plugins/GabberKickDsp.cpp"
    "$CARVE_DAW/src/plugins/presets/DrumSynthPresets.cpp"
    "$here/ref_render.cpp"
)

lib="$CARVE_DAW/build/libcarve-engine.a"
frameworks=(-framework CoreAudioKit -framework DiscRecording -framework WebKit -weak_framework Metal
            -weak_framework MetalKit -framework CoreAudio -framework CoreMIDI -framework AudioToolbox
            -framework Accelerate -framework QuartzCore -framework Cocoa -framework Foundation
            -framework IOKit -framework Security -liconv)

build_variant() {
    local name="$1"; shift
    local dir="$BUILD_DIR/$name"
    mkdir -p "$dir"
    local objs=() pids=()
    for src in "${sources[@]}"; do
        local obj="$dir/$(basename "$src").o"
        objs+=("$obj")
        if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || [ "$flags_file" -nt "$obj" ]; then
            c++ "${FLAGS[@]}" "$@" -c "$src" -o "$obj" &
            pids+=($!)
        fi
    done
    for p in "${pids[@]+"${pids[@]}"}"; do wait "$p"; done
    c++ -O3 -arch arm64 -mmacosx-version-min=12.0 "${objs[@]}" "$lib" "${frameworks[@]}" -o "$BUILD_DIR/ref_render_$name"
    echo "built $BUILD_DIR/ref_render_$name"
}

build_variant nofma -ffp-contract=off
build_variant default
