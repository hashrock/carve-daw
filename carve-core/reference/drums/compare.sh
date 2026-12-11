#!/bin/bash
# Renders every case in cases.json with the Rust port and with carve-daw's C++
# (built twice by build.sh: without and with fused multiply-add), then prints
# per-case max abs difference against Rust, and the timings.
#
#   reference/drums/compare.sh            (CARVE_DAW, BUILD_DIR as in build.sh)
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${TMPDIR:-/tmp}/carve-core-drums-ref}"
export BUILD_DIR

"$here/build.sh"
python3 "$here/make_cases.py" "$BUILD_DIR/cases.json"

out="$BUILD_DIR/out"
rm -rf "$out"
mkdir -p "$out/rust" "$out/cpp-nofma" "$out/cpp-default"

(cd "$root" && cargo build --release --quiet --example drums_reference)
"$root/target/release/examples/drums_reference" "$BUILD_DIR/cases.json" "$out/rust" > "$out/rust.times"
"$BUILD_DIR/ref_render_nofma" "$BUILD_DIR/cases.json" "$out/cpp-nofma" "$BUILD_DIR/settings" > "$out/cpp-nofma.times"
"$BUILD_DIR/ref_render_default" "$BUILD_DIR/cases.json" "$out/cpp-default" "$BUILD_DIR/settings" > "$out/cpp-default.times"

python3 "$here/compare.py" "$BUILD_DIR/cases.json" "$out/rust" "$out/cpp-nofma" "$out/cpp-default"

echo
echo "timings (seconds per run: prepare = construct + settings + prepare/initialise incl. the kick render; render = block loop)"
printf '%-22s %10s %10s %10s %10s %10s %10s\n' case rust-prep rust-render nofma-prep nofma-render dflt-prep dflt-render
join -t $'\t' <(sort "$out/rust.times") <(sort "$out/cpp-nofma.times") | join -t $'\t' - <(sort "$out/cpp-default.times") \
    | grep -E '^(bench|gk-p[0-9]-(44100|48000)-hit)' \
    | awk -F'\t' '{ printf "%-22s %10.4f %10.4f %10.4f %10.4f %10.4f %10.4f\n", $1, $2, $3, $4, $5, $6, $7 }'
