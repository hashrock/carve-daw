#!/usr/bin/env bash
#
# Build Carve DAW from this checkout and start one instance for a
# verification run. Prints the run directory; pid, window id and the app's log
# land there, and so does every piece of evidence drive.sh writes.
#
#   launch.sh [--no-build] [run-id]
#
# The run directory is build/verify-runs/<run-id>/. build/ is git-ignored and
# cleanup.sh never deletes it, so the evidence outlives the instance.
set -euo pipefail

repo=$(cd "$(dirname "$0")/../../../.." && pwd)
cd "$repo"

build=1
if [[ ${1:-} == --no-build ]]; then build=0; shift; fi
run_id=${1:-$(date +%Y%m%d-%H%M%S)}
run_dir="$repo/build/verify-runs/$run_id"
mkdir -p "$run_dir"

if [[ $build == 1 ]]; then
    # Always a job count: a bare --parallel is unlimited with make (AGENTS.md).
    cmake --build build --target carve --parallel 8 > "$run_dir/build.log" 2>&1 \
        || { tail -20 "$run_dir/build.log" >&2; echo "build failed: $run_dir/build.log" >&2; exit 1; }
fi

binary="$repo/build/carve_artefacts/Release/Carve DAW.app/Contents/MacOS/Carve DAW"
[[ -x $binary ]] || { echo "no app binary at $binary (configure build/ first: cmake -B build -DCMAKE_BUILD_TYPE=Release)" >&2; exit 1; }

# The pid comes from $!, never from pgrep: other sessions run the same binary
# from the same path, and pgrep would hand back one of theirs.
"$binary" > "$run_dir/app.log" 2>&1 &
pid=$!
echo "$pid" > "$run_dir/pid"
git rev-parse HEAD > "$run_dir/commit"

# Ready means the main window is on screen, titled "<song> - Carve DAW".
for _ in $(seq 1 60); do
    window=$(cua-driver list_windows "{\"pid\":$pid}" 2>/dev/null | python3 -c '
import json, sys
for w in json.load(sys.stdin).get("windows", []):
    if w["title"].endswith(" - Carve DAW"):
        print(w["window_id"]); break
' || true)
    if [[ -n $window ]]; then
        echo "$window" > "$run_dir/window"
        echo "$run_dir"
        exit 0
    fi
    kill -0 "$pid" 2>/dev/null || { echo "app exited during startup; see $run_dir/app.log" >&2; exit 1; }
    sleep 0.5
done
echo "no main window after 30 s (pid $pid); see $run_dir/app.log. Run cleanup.sh $run_dir" >&2
exit 1
