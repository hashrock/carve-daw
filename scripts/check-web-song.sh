#!/usr/bin/env bash
# Whether the web version (web/) makes of a .carve what the app makes of it:
# the song handed to carve-core, number for number, and the exported sound.
#
#   scripts/check-web-song.sh [file.carve ...]
#
# With no files: the songs the app ships, web/tests/everything.carve
# and drawn-pitch.carve, and three that play files: sounds, a UTAU voicebank and an SFZ (web/examples/files_song.rs). Needs
# build/carve-render (./run.sh --render builds it). Neither rewrites a file.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
render=$root/build/carve-render_artefacts/Release/carve-render
[[ -x $render ]] || { echo "No $render: build it with ./run.sh --render" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

export CARGO_TARGET_DIR=$root/carve-core/target
(cd "$root/web" && cargo build --release --examples --quiet)
if [[ $# -eq 0 ]]; then
    mkdir "$work/files"
    "$CARGO_TARGET_DIR/release/examples/files_song" "$work/files"
    set -- "$root"/assets/songs/*.carve "$root"/web/tests/{everything,drawn-pitch}.carve "$work"/files/{files,voice,sfz}.carve
fi
"$root/scripts/web-app.sh" --once

# One song: what each made of it, compared.
check() {
    local song=$1 out=$2
    CARVE_DUMP_SONG=$out/app.json "$render" "$song" "$out/app.wav" > "$out/render.log" 2>&1 || { cat "$out/render.log"; return 1; }
    "$CARGO_TARGET_DIR/release/examples/song" "$song" "$out/web.json" "$out/web.f32" || return 1
    node "$root/web/export.mjs" "$song" "$out/wasm.f32" || return 1
    python3 "$root/scripts/compare-web-song.py" "$out/app.json" "$out/web.json" "$out/app.wav" "$out/web.f32" "$out/wasm.f32"
}

# The types and knobs the web version reads songs by are the app's.
"$render" --dump-web-tables "$work/tables.json" > "$work/tables.log" 2>&1
if ! cmp -s "$work/tables.json" "$root/web/src/tables.json"; then
    echo "FAIL: web/src/tables.json is not the app's: scripts/web-app.sh --once --refresh"
    exit 1
fi

jobs=()
for song in "$@"; do
    out=$work/${#jobs[@]}
    mkdir "$out"
    check "$song" "$out" > "$out/log" 2>&1 &
    jobs+=($!)
done
failed=0
i=0
for song in "$@"; do
    code=0
    wait "${jobs[$i]}" || code=1
    echo "$(basename "$song"):"
    cat "$work/$i/log"
    [[ $code == 0 ]] || failed=1
    i=$((i + 1))
done

# The song a UST begins, with and without a voicebank to time it by. What the
# fuzzers found is in fuzz/corpus.
for ust in "$work/files/voice.ust" "$root"/fuzz/corpus/ust/*.ust "$root"/fuzz/corpus/ustx/*.ustx; do
    echo "$(basename "$ust"):"
    for bank in "" "$work/files/ボイス"; do
        "$render" --ust-song "$ust" "$work/ust.carve" ${bank:+"$bank"} > "$work/ust.log" 2>&1 || echo none > "$work/ust.carve"
        "$CARGO_TARGET_DIR/release/examples/ust" "$ust" "$work/ust.carve" ${bank:+"$bank"} || failed=1
    done
done
exit $failed
