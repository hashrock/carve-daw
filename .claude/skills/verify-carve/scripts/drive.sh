#!/usr/bin/env bash
#
# Run one journey (a cua-driver run_script body) against this run's instance.
#
#   drive.sh <run-dir> <journey.js> [name]
#
# The journey sees three constants prepended to it: PID, MAIN (the main
# window id) and OUT (the run directory, for screenshot_out_file paths). The
# whole driver response goes to <run-dir>/<name>.json; the journey's return
# value is printed. Exit 1 when the script threw or returned {pass:false}.
set -euo pipefail

run_dir=${1:?usage: drive.sh <run-dir> <journey.js> [name]}
journey=${2:?usage: drive.sh <run-dir> <journey.js> [name]}
name=${3:-$(basename "$journey" .js)}
pid=$(cat "$run_dir/pid")
window=$(cat "$run_dir/window")

request=$(python3 - "$journey" "$pid" "$window" "$run_dir" <<'PY'
import json, sys
journey, pid, window, out = sys.argv[1:]
prelude = f"const PID = {int(pid)}; const MAIN = {int(window)}; const OUT = {json.dumps(out)};\n"
print(json.dumps({"script": prelude + open(journey).read(), "timeout_ms": 120000, "max_calls": 300}))
PY
)

cua-driver run_script "$request" > "$run_dir/$name.json" 2>&1 || true

python3 - "$run_dir/$name.json" <<'PY'
import json, sys
try:
    d = json.load(open(sys.argv[1]))
except ValueError:
    print(open(sys.argv[1]).read()); sys.exit(1)
if not d.get("ok"):
    print(json.dumps(d.get("error"), ensure_ascii=False, indent=1)); sys.exit(1)
value = d.get("value")
print(json.dumps(value, ensure_ascii=False, indent=1))
sys.exit(1 if isinstance(value, dict) and value.get("pass") is False else 0)
PY
