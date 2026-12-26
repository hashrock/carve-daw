#!/usr/bin/env bash
# The web version of Carve (web/README.md): builds its wasm and serves it on
# this machine. pages.yml publishes it (scripts/stage-web-app.py).
#
#   scripts/web-app.sh            build, serve on 127.0.0.1:8770, rebuild the wasm on change
#   scripts/web-app.sh --port N   another port
#   scripts/web-app.sh --once     build once, no server (what the check uses)
#   scripts/web-app.sh --refresh  first rewrite web/src/tables.json from the app
#                                 (needs build/carve-render; ./run.sh --render builds it)
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
web=$root/web
port=8770
once=0
refresh=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --port)    port=${2:?--port takes a number}; shift 2 ;;
        --once)    once=1; shift ;;
        --refresh) refresh=1; shift ;;
        -h|--help) sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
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
    "$render" --dump-web-tables "$web/src/tables.json"
fi

build() {
    local started=$SECONDS
    if (cd "$web" && CARGO_TARGET_DIR=$root/carve-core/target \
            cargo build --release --lib --target wasm32-unknown-unknown --quiet); then
        cp "$root/carve-core/target/wasm32-unknown-unknown/release/carve_web_app.wasm" "$web/www/carve_web_app.wasm"
        echo "$(date +%H:%M:%S) built the wasm in $((SECONDS - started)) s"
    else
        echo "$(date +%H:%M:%S) the build failed; the page keeps the last wasm"
        return 1
    fi
}

if [[ $once == 1 ]]; then
    build
    exit
fi
stamp=$(mktemp)
build || true

python3 "$web/serve.py" "$port" &
server=$!
trap 'kill $server 2>/dev/null; rm -f "$stamp"' EXIT
echo "Rebuilding on changes to the .rs files. Reload the page to see one. Ctrl-C to stop."

while sleep 1; do
    if [[ -n $(find "$root/carve-core/src" "$root/carve-core/web/src" "$web/src" \( -name '*.rs' -o -name '*.json' \) -newer "$stamp" -print -quit) ]]; then
        touch "$stamp"
        build || true
    fi
done
