#!/bin/bash
# Renders every case in make_cases.py with the Rust port and with carve-daw's
# C++ kernel, and prints how far apart they are, per case:
#
#   nofma     Rust vs the C++ built with -ffp-contract=off (the port's claim:
#             identical)
#   shipped   Rust vs the C++ built with carve-daw's flags, FMA contraction
#             on (what carve-daw actually plays on arm64)
#   portable  Rust with --features portable-fft vs the C++ with JUCE's
#             fallback FFT (carve-daw on Linux / Windows), both without FMA
#
# and the render times, seconds per run (the "bench" case repeats 3 times):
# Rust, the C++ without FMA, the C++ as carve-daw builds it.
#
#   compare.sh [name-filter]       e.g. compare.sh warp_
#   BUILD_DIR=...                  where everything goes (see build.sh)
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
crate="$(cd "$here/../.." && pwd)"
export BUILD_DIR="${BUILD_DIR:-${TMPDIR:-/tmp}/carve-core-wavetable-ref}"
filter="${1:-}"
mkdir -p "$BUILD_DIR"

"$here/build.sh" > "$BUILD_DIR/build.log" 2>&1 || { cat "$BUILD_DIR/build.log"; exit 1; }
python3 "$here/make_cases.py" "$BUILD_DIR/cases.json"

(cd "$crate" && cargo build -q --release --example wavetable_reference)
(cd "$crate" && cargo build -q --release --example wavetable_reference --features portable-fft --target-dir "$BUILD_DIR/target-portable")
rust="$crate/target/release/examples/wavetable_reference"
portable="$BUILD_DIR/target-portable/release/examples/wavetable_reference"

out="$BUILD_DIR/out"
rm -rf "$out"
mkdir -p "$out/vdsp" "$out/portable"
"$rust" cases "$BUILD_DIR/cases.json" "$out/vdsp" > "$out/rust-times.txt"
"$portable" cases "$BUILD_DIR/cases.json" "$out/portable" > /dev/null

echo "settings: $("$BUILD_DIR/ref_nofma" --defaults "$out/vdsp/defaults.case")"
printf "%-24s %-10s %-10s %-56s %-9s %-9s %s\n" case nofma portable "shipped (C++ with FMA)" "rust s" "c++ s" "c++fma s"
while read -r name secs rust_s; do
    [[ -n "$filter" && "$name" != *"$filter"* ]] && continue
    c="$out/vdsp/$name.case"
    cpp_s=$("$BUILD_DIR/ref_nofma" "$c" "$out/vdsp/$name.nofma.f32")
    fma_s=$("$BUILD_DIR/ref_default" "$c" "$out/vdsp/$name.default.f32")
    "$BUILD_DIR/ref_fallback_nofma" "$out/portable/$name.case" "$out/portable/$name.cpp.f32" > /dev/null
    nofma=$("$rust" diff "$out/vdsp/$name.rust.f32" "$out/vdsp/$name.nofma.f32")
    port=$("$rust" diff "$out/portable/$name.rust.f32" "$out/portable/$name.cpp.f32")
    shipped=$("$rust" diff "$out/vdsp/$name.rust.f32" "$out/vdsp/$name.default.f32")
    short() { [ "$1" = identical ] && echo identical || echo "${1%% (*}"; }
    printf "%-24s %-10s %-10s %-56s %-9s %-9s %s\n" "$name" "$(short "$nofma")" "$(short "$port")" "$shipped" "$rust_s" "$cpp_s" "$fma_s"
done < "$out/rust-times.txt"
