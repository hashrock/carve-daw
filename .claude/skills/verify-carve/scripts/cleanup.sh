#!/usr/bin/env bash
#
# Stop the instance this run started, and nothing else. The run directory and
# its evidence stay where they are.
#
#   cleanup.sh <run-dir>
set -uo pipefail

run_dir=${1:?usage: cleanup.sh <run-dir>}
repo=$(cd "$(dirname "$0")/../../../.." && pwd)
binary="$repo/build/carve_artefacts/Release/Carve DAW.app/Contents/MacOS/Carve DAW"
pid=$(cat "$run_dir/pid" 2>/dev/null) || { echo "no pid in $run_dir: nothing to stop"; exit 0; }

# Only if the pid is still our binary: after a crash the number can belong to
# something else by now.
if [[ $(ps -o command= -p "$pid" 2>/dev/null) == "$binary"* ]]; then
    kill "$pid"
    for _ in $(seq 1 20); do kill -0 "$pid" 2>/dev/null || break; sleep 0.25; done
    # A modal "save changes?" or a hung message loop keeps it alive.
    kill -0 "$pid" 2>/dev/null && kill -9 "$pid"
    echo "stopped pid $pid"
else
    echo "pid $pid is not running this checkout's app: left alone"
fi
echo "evidence kept in $run_dir"
