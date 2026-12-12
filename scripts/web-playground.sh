#!/usr/bin/env bash
# The web playground: carve-core's generators in the browser, for quick work
# on patches, sound and UI (carve-core/docs/web.md).
#
#   scripts/web-playground.sh            build the wasm, serve on 127.0.0.1:8765, rebuild on change
#   scripts/web-playground.sh --port N   another port
#   scripts/web-playground.sh --once     build once, no server (what the check uses)
#   scripts/web-playground.sh --refresh  first rewrite www/generators.json from the app
#                                        (needs build/carve-render; ./run.sh --render builds it)
#
# A change to a .rs file under carve-core/ rebuilds the wasm and the open page
# swaps it in, keeping its patch; a change to www/ reloads the page.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
web=$root/carve-core/web
www=$web/www
port=8765
once=0
refresh=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --port)    port=${2:?--port takes a number}; shift 2 ;;
        --once)    once=1; shift ;;
        --refresh) refresh=1; shift ;;
        -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *)         echo "unknown option: $1" >&2; exit 1 ;;
    esac
done

if ! rustup target list --installed 2>/dev/null | grep -qx wasm32-unknown-unknown; then
    echo "The wasm target is missing: rustup target add wasm32-unknown-unknown" >&2
    exit 1
fi

if [[ $refresh == 1 ]]; then
    render=$root/build/carve-render_artefacts/Release/carve-render
    [[ -x $render ]] || { echo "No $render: build it with ./run.sh --render" >&2; exit 1; }
    "$render" --dump-web-generators "$www/generators.json" | grep -v "^Settings file\|^Audio block\|^Creating\|^Cleaning"
fi

hash_of() { cat "$@" 2>/dev/null | shasum | cut -c1-12; }

build() {
    local started=$SECONDS
    if (cd "$web" && CARGO_TARGET_DIR=$root/carve-core/target \
            cargo build --release --lib --target wasm32-unknown-unknown --quiet); then
        cp "$root/carve-core/target/wasm32-unknown-unknown/release/carve_web.wasm" "$www/carve_web.wasm"
        write_build_id
        echo "$(date +%H:%M:%S) built the wasm in $((SECONDS - started)) s"
    else
        echo "$(date +%H:%M:%S) the build failed; the page keeps the last wasm"
    fi
}

write_build_id() {
    echo "$(hash_of "$www/carve_web.wasm") $(hash_of "$www"/*.html "$www"/*.js "$www"/*.css "$www/generators.json" "$www"/help/*.* "$www"/help/*/*.html)" > "$www/build-id.txt"
}

build
[[ $once == 1 ]] && exit 0

python3 "$web/serve.py" "$port" &
server=$!
trap 'kill $server 2>/dev/null' EXIT

stamp=$(mktemp)
trap 'kill $server 2>/dev/null; rm -f "$stamp"' EXIT
echo "Rebuilding on changes to carve-core's .rs files and www/. Ctrl-C to stop."

while sleep 1; do
    if [[ -n $(find "$root/carve-core/src" "$web/src" -name '*.rs' -newer "$stamp" -print -quit) ]]; then
        touch "$stamp"
        build
    elif [[ -n $(find "$www" \( -name '*.html' -o -name '*.js' -o -name '*.css' -o -name 'generators.json' \) -newer "$stamp" -print -quit) ]]; then
        touch "$stamp"
        write_build_id
        echo "$(date +%H:%M:%S) the page changed; open pages reload"
    fi
done
