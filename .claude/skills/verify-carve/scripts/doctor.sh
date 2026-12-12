#!/usr/bin/env bash
#
# Read-only: is the instance of this run worth driving?
#
#   doctor.sh <run-dir>
#
# Checks that the pid is alive and is this checkout's binary, that the binary
# is not older than the newest commit, that the main window is on screen, that
# cua-driver has Accessibility and Screen Recording, and which UI language the
# app uses (the journeys match Japanese labels). Exit 1 on any failure.
set -uo pipefail

run_dir=${1:?usage: doctor.sh <run-dir>}
repo=$(cd "$(dirname "$0")/../../../.." && pwd)
binary="$repo/build/carve_artefacts/Release/Carve DAW.app/Contents/MacOS/Carve DAW"
fail=0
ok()  { echo "ok    $*"; }
bad() { echo "FAIL  $*"; fail=1; }

pid=$(cat "$run_dir/pid" 2>/dev/null) || { echo "FAIL  no pid in $run_dir"; exit 1; }
window=$(cat "$run_dir/window" 2>/dev/null)

if kill -0 "$pid" 2>/dev/null; then ok "pid $pid alive"; else bad "pid $pid not running"; fi

command=$(ps -o command= -p "$pid" 2>/dev/null)
if [[ $command == "$binary"* ]]; then ok "pid $pid is $binary"; else bad "pid $pid runs '$command', not this checkout's build"; fi

head_time=$(git -C "$repo" log -1 --format=%ct)
bin_time=$(stat -f %m "$binary" 2>/dev/null || echo 0)
if (( bin_time >= head_time )); then ok "binary built after HEAD's commit"; else bad "binary older than HEAD's commit: rebuild (launch.sh without --no-build)"; fi

if [[ -n $window ]] && cua-driver list_windows "{\"pid\":$pid}" 2>/dev/null | grep -q "\"window_id\": $window"; then
    ok "main window $window on screen"
else
    bad "main window ${window:-?} not found for pid $pid"
fi

perm=$(cua-driver check_permissions '{}' 2>/dev/null)
if echo "$perm" | grep -q '"accessibility": true' && echo "$perm" | grep -q '"screen_recording": true'; then
    ok "cua-driver has Accessibility and Screen Recording"
else
    bad "cua-driver lacks Accessibility or Screen Recording: ask the user to grant them"
fi

lang=$(sed -n 's/.*name="language" val="\([^"]*\)".*/\1/p' "$HOME/Library/Carve DAW/Settings.xml" 2>/dev/null | head -1)
echo "info  UI language setting: '${lang:-<unset, follows the system>}' (journeys match Japanese labels)"

exit $fail
