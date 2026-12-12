#!/usr/bin/env bash
#
# The save / edit / undo verification for one generator, in one command:
#
#   1. spec/document.qnt: typecheck, simulate `current` against `holds`, and
#      confirm `legacy` still breaks knobsKept and saveReloadsAsSeen
#      (the file's own `// quint-ci:` lines, via scripts/check-specs.sh).
#   2. The C++ replay: every trace under tests/traces/document done again to
#      the real Song, UndoManager and Edit (carve-sync-tests "[quint]").
#   3. Whether the covered code changed since the last confirmed commit
#      (SYNC in SKILL.md): a reminder, not a failure.
#
#   check.sh            all three
#   check.sh --model    only 1 (seconds; no engine build)
#
# Exit non-zero if 1 or 2 failed.
set -uo pipefail

repo=$(cd "$(dirname "$0")/../../.." && pwd)
cd "$repo"
skill="$(dirname "$0")/SKILL.md"
status=0

echo "== 1. spec/document.qnt"
scripts/check-specs.sh spec/document.qnt || status=1

if [[ ${1:-} != --model ]]; then
    echo "== 2. C++ replay of tests/traces/document"
    log=$(mktemp)
    ./run.sh --sync-test "[quint]" > "$log" 2>&1
    grep -E "FAILED|with expansion|with messages|itf.json|^  CHECK|^All tests passed|^test cases|^assertions" -A1 "$log" | head -60
    grep -q "^All tests passed" "$log" || { status=1; echo "replay FAILED: full log in $log"; }
fi

echo "== 3. covered code since the sync commit"
sync=$(sed -n 's/^SYNC: \([0-9a-f]\{7,40\}\).*/\1/p' "$skill" | head -1)
files=$(sed -n 's/^| `\([^`]*\)` |.*/\1/p' "$skill" | grep '/' | grep -v '^spec/\|^tests/traces' | sort -u)
if [[ -n $sync ]]; then
    # shellcheck disable=SC2086
    changed=$(git diff --name-only "$sync" -- $files)
    if [[ -n $changed ]]; then
        echo "covered files changed since $sync (read the diff against the model, see SKILL.md):"
        echo "$changed" | sed 's/^/  /'
    else
        echo "no covered file changed since $sync"
    fi
fi

exit $status
