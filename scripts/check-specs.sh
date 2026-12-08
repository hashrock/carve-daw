#!/usr/bin/env bash
#
# Check every Quint model under spec/ (spec/README.md): typecheck it, run its
# tests, and simulate the invariants it asks for.
#
#   scripts/check-specs.sh               all of spec/*.qnt
#   scripts/check-specs.sh spec/x.qnt    just these
#
# What to simulate lives in the spec itself, as comment lines, so a new spec
# is picked up without touching this script or the workflow:
#
#   // quint-ci: run      --main=current --invariant=holds     --max-steps=20 --max-samples=50000
#   // quint-ci: violates --main=legacy  --invariant=knobsKept --max-steps=5  --max-samples=50000
#   // quint-ci: test     --main=fixed
#
# `run` must hold. `violates` must still be broken: it is for a module that
# keeps an old, buggy version of the code (document.qnt's `legacy`), and is
# what shows the model can still find the bug it was written to find -- a
# change that made the model blind to it would otherwise pass in silence.
# The rest of the line goes to `quint run` as it is. Keep the samples modest:
# the CI runner has four cores, and this whole script should stay at minutes.
#
# `test` runs `quint test` with the rest of the line, once per line: a spec
# whose modules take constants has to name the instance module to test, as
# the default main (the file's name) is the uninstantiated one. A spec with
# no `test` line gets a plain `quint test` when it has a definition whose
# name ends in Test (quint's own default); with none, quint says "no tests
# matched" and fails, so it is skipped. A spec with no `run` line is
# typechecked only, with a warning.
#
# Exits non-zero on the first kind of problem in any spec, after checking all
# of them. Needs quint on the PATH (mise.toml pins it: `mise install`).

set -uo pipefail

cd "$(dirname "$0")/.."

if ! command -v quint > /dev/null; then
    echo "error: quint not found (mise install, or npm i -g @informalsystems/quint)" >&2
    exit 1
fi

if [[ $# -gt 0 ]]; then
    specs=("$@")
else
    specs=(spec/*.qnt)
fi

failures=0
fail() { echo "FAIL: $*"; failures=$((failures + 1)); }

for spec in "${specs[@]}"; do
    echo "== $spec"

    if ! quint typecheck "$spec"; then
        fail "$spec: typecheck"
        continue   # the rest would only repeat the same error
    fi

    if ! grep -Eq '^\s*//\s*quint-ci:\s*test\b' "$spec" \
        && grep -Eq '^\s*(pure\s+)?(val|def|run)\s+[A-Za-z_0-9]*Test\b' "$spec"; then
        echo "-- quint test $spec"
        quint test "$spec" || fail "$spec: quint test"
    fi

    runs=0

    while IFS= read -r line; do
        # "// quint-ci: run --main=..." -> kind "run", args "--main=..."
        rest=${line#*quint-ci:}
        read -r kind args <<< "$rest"
        read -ra argv <<< "$args"

        case "$kind" in
            run|violates) ;;
            test)
                echo "-- quint test $spec ${argv[*]}"
                quint test "$spec" "${argv[@]}" || fail "$spec: quint test ${argv[*]}"
                continue ;;
            *) fail "$spec: unknown quint-ci directive '$kind'"; continue ;;
        esac

        runs=$((runs + 1))
        echo "-- quint run $spec ${argv[*]} ($kind)"
        output=$(quint run "$spec" "${argv[@]}" 2>&1)
        status=$?
        # The last lines carry the seed to reproduce a run with.
        echo "$output" | tail -n 4

        if [[ $kind == run ]]; then
            if [[ $status -ne 0 ]]; then
                echo "$output"
                fail "$spec: ${argv[*]} does not hold"
            fi
        elif ! grep -q 'Invariant violated' <<< "$output"; then
            # Exit 1 is also an argument error (a renamed invariant), so a
            # violation is told by quint's own message, not the status.
            echo "$output"
            fail "$spec: ${argv[*]} was expected to find a violation and did not"
        else
            echo "ok: violated, as expected (the old code's bug is still found)"
        fi
    done < <(grep -E '^\s*//\s*quint-ci:' "$spec")

    if [[ $runs -eq 0 ]]; then
        echo "warning: $spec has no '// quint-ci: run ...' line, so only its types are checked"
    fi
done

if [[ $failures -gt 0 ]]; then
    echo "specs: $failures problems"
    exit 1
fi

echo "specs: ok (${#specs[@]} files)"
