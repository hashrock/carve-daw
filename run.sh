#!/usr/bin/env bash
#
# Build and run the app. Output goes to this terminal (which is the point of
# using this rather than double-clicking the .app); Ctrl-C quits.
#
#   ./run.sh                          the GUI, Release
#   ./run.sh --asan                   the GUI, AddressSanitizer build
#   ./run.sh --render --demo out.wav  the headless renderer, arguments passed through
#   ./run.sh --test                   the property tests, arguments passed through
#   ./run.sh --sync-test              the property tests that need the engine
#   ./run.sh --playground             the UI playground, arguments passed through
#                                     (docs/ui-playground.md: --story, --snapshot)
#   ./run.sh --web                    carve-core's generators in the browser, rebuilt
#                                     on change (scripts/web-playground.sh, carve-core/docs/web.md)
#   ./run.sh --web-app                the web version of Carve, on this machine
#                                     (scripts/web-app.sh, web/README.md)
#   ./run.sh --check                  the fast checks: scripts, what only
#                                     Linux/Windows compilers would catch (no-PCH
#                                     compile, shadowing), the property tests and,
#                                     when spec/ changed, the Quint specs
#   ./run.sh --check-full             --check, then clang-tidy, what needs the
#                                     engine (sync tests, render checks, dev builds)
#                                     and the fuzz corpus replay: before a big merge
#   ./run.sh --sanitize KIND --test   a suite or the renderer under a sanitizer, in
#                                     a build directory of its own: KIND is address
#                                     (ASan+UBSan), thread (TSan) or realtime (RTSan);
#                                     then --test, --sync-test or --render ...
#
# The first configure on a machine downloads JUCE (~300MB)
# and takes a while. It goes to a directory every checkout and build directory
# shares (CARVE_DEPS_DIR in CMakeLists.txt), so --asan, --test and worktrees
# do not fetch it again.

set -euo pipefail

cd "$(dirname "$0")"

usage() { sed -n '3,28p' "$0" | cut -c3-; }

# --- --check / --check-full ---
#
# What CI runs (.github/workflows/test.yml), in one command, so a change can
# be checked before it is pushed rather than after. Every step runs even when
# an earlier one fails, and the failures are listed at the end: a format nit
# should not hide a broken test. Exits non-zero when any step failed.
#
# The build directories are the ones --test and --sync-test use (build-tests
# as CI builds it, build at Release with the tests on), so a check reuses
# whatever those built, and the other way round.
check_failures=()

# How build-tests is configured, here and in CI (test.yml): optimised a little,
# since the DSP tests ran three times slower at Debug's -O0, with
# JUCE_FORCE_DEBUG keeping the assertions the properties rely on.
tests_configure_args=(
    -DCMAKE_BUILD_TYPE=RelWithDebInfo
    -DCMAKE_C_FLAGS_RELWITHDEBINFO=-O1
    -DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O1
    -DCMAKE_C_FLAGS=-DJUCE_FORCE_DEBUG=1
    -DCMAKE_CXX_FLAGS=-DJUCE_FORCE_DEBUG=1
)

# Returns 0 either way: under set -e, a failure has to be recorded rather than
# returned, or the first one would end the run.
check_step() {
    local name=$1
    shift
    printf '\n== %s\n' "$name"

    if ! "$@"; then
        check_failures+=("$name")
    fi
}

# A job count, always: see the build at the bottom.
check_jobs() { echo "${CMAKE_BUILD_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"; }

check_tests() {
    cmake -B build-tests "${tests_configure_args[@]}" > /dev/null || return 1
    cmake --build build-tests --target carve-tests --parallel "$(check_jobs)" || return 1
    build-tests/carve-tests_artefacts/RelWithDebInfo/carve-tests
}

# Only when a spec changed since origin/main: the check holds the specs to
# themselves, so nothing done to the C++ or the Rust can fail it. What ties the
# two together, the replay of the specs' traces, is in carve-sync-tests and
# carve-core's own tests.
check_specs() {
    local base
    base=$(git merge-base origin/main HEAD 2>/dev/null || echo HEAD)

    if [[ -z $(git diff --name-only "$base" -- spec scripts/check-specs.sh mise.toml;
               git ls-files --others --exclude-standard -- spec) ]]; then
        echo "(spec/ is as it is on main: skipped. scripts/check-specs.sh runs it anyway)"
        return 0
    fi

    if ! command -v quint > /dev/null; then
        echo "(quint is not installed: skipped. mise install, or npm i -g @informalsystems/quint)"
        return 0
    fi

    scripts/check-specs.sh
}

# One configure and one build for everything that needs the engine or a
# window, in the app's own directory as --sync-test has it: JUCE and
# carve-core are compiled there once for all three.
check_engine_build() {
    # Configured every time: CARVE_BUILD_TESTS is sticky in the cache, and a
    # directory configured without it has no carve-sync-tests.
    cmake -B build -DCMAKE_BUILD_TYPE=Release -DCARVE_BUILD_TESTS=ON > /dev/null || return 1
    cmake --build build --target carve-sync-tests carve-render carve-playground \
        --parallel "$(check_jobs)"
}

run_checks() {
    local name=$1
    local render=build/carve-render_artefacts/Release/carve-render

    check_step "check-layers.py" python3 scripts/check-layers.py
    check_step "check-translations.py" python3 scripts/check-translations.py
    check_step "check-orphans.py" python3 scripts/check-orphans.py
    check_step "check-build-jobs.py" python3 scripts/check-build-jobs.py
    check_step "check-type-branches.py" python3 scripts/check-type-branches.py
    check_step "generate-iconoir.py --check" python3 scripts/generate-iconoir.py --check
    # What a Mac build lets through and CI's Linux and Windows builds do not:
    # a missing include the PCH hid, and a local named like a base class's
    # member. Both read build/; main is merged without waiting
    # for CI, so these are the ones that keep it building there.
    check_step "check-no-pch.py" python3 scripts/check-no-pch.py
    check_step "check-shadow.py" python3 scripts/check-shadow.py
    check_step "carve-tests" check_tests
    check_step "check-specs.sh" check_specs

    if [[ $name == --check-full ]]; then
        check_step "check-tidy.sh" bash scripts/check-tidy.sh

        local failed_before=${#check_failures[@]}
        check_step "build: sync tests, renderer, playground" check_engine_build

        if [[ ${#check_failures[@]} -eq $failed_before ]]; then
            check_step "carve-sync-tests" build/carve-sync-tests_artefacts/Release/carve-sync-tests
            check_step "carve-render --check-signal-path" "$render" --check-signal-path
            check_step "carve-render --check-note-offs" "$render" --check-note-offs
            check_step "carve-render --check-core-export" "$render" --check-core-export
            check_step "carve-render --check-core-playback" "$render" --check-core-playback
            check_step "carve-render --check-reinitialise" "$render" --check-reinitialise
        fi

        # Its own build (build-fuzz-replay: the model sources and a cut-down
        # JUCE, no engine), so it runs whether or not the one above built.
        check_step "fuzz.sh --replay" scripts/fuzz.sh --replay
    fi

    echo

    if [[ ${#check_failures[@]} -eq 0 ]]; then
        echo "$name: all passed"
        return 0
    fi

    echo "$name: ${#check_failures[@]} failed"
    printf '  %s\n' "${check_failures[@]}"
    return 1
}

mode=release
target=carve
sanitize=

while [[ $# -gt 0 ]]; do
    case "$1" in
        --asan)     mode=asan; shift ;;
        --sanitize) sanitize=${2:?--sanitize takes address, thread or realtime}; shift 2 ;;
        --render)   target=carve-render; shift; break ;;
        --test)     mode=test; target=carve-tests; shift; break ;;
        --sync-test) mode=sync-test; target=carve-sync-tests; shift; break ;;
        --playground) target=carve-playground; shift; break ;;
        --web)      shift; exec scripts/web-playground.sh "$@" ;;
        --web-app)  shift; exec scripts/web-app.sh "$@" ;;
        --check|--check-full) run_checks "$1"; exit ;;
        -h|--help)  usage; exit 0 ;;
        *)          break ;;
    esac
done

if [[ -n $sanitize ]]; then
    # Sanitizer builds of the suites and the renderer: docs/DEVELOPMENT.md
    # (Sanitizer). The flags and runtime options live in the script, so CI
    # and this share one definition.
    [[ $target == carve-tests || $target == carve-sync-tests || $target == carve-render ]] \
        || { echo "--sanitize goes with --test, --sync-test or --render" >&2; exit 2; }
    # shellcheck source=scripts/sanitizers/sanitize-env.sh
    source scripts/sanitizers/sanitize-env.sh "$sanitize"
    # Every time, not only the first: the flags carry the ignorelist's hash.
    cmake -B "$build_dir" "${configure_args[@]}" > /dev/null
elif [[ $mode == test ]]; then
    # Its own directory, so the app's Release build is left alone. Configured
    # every time: one made before these flags has Debug in its cache.
    build_dir=build-tests
    config=RelWithDebInfo
    configure_args=("${tests_configure_args[@]}")
    cmake -B "$build_dir" "${configure_args[@]}" > /dev/null
elif [[ $mode == sync-test ]]; then
    # These link the engine, so they live in the app's own build directory:
    # JUCE and carve-core are compiled there already and this target reuses
    # them rather than paying for a second copy the way a Debug test build
    # would.
    build_dir=build
    config=Release
    configure_args=(-DCMAKE_BUILD_TYPE=Release -DCARVE_BUILD_TESTS=ON)

    # The option is sticky in the cache, and a build directory configured
    # before this target existed will have it off.
    cmake -B "$build_dir" "${configure_args[@]}" > /dev/null
elif [[ $mode == asan ]]; then
    build_dir=build-asan
    config=Debug
    configure_args=(
        -DCMAKE_BUILD_TYPE=Debug
        -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g"
        -DCMAKE_CXX_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g"
        -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address
    )
    export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0:print_stacktrace=1}
else
    build_dir=build
    config=Release
    configure_args=(-DCMAKE_BUILD_TYPE=Release)
fi

[[ -d $build_dir ]] || cmake -B "$build_dir" "${configure_args[@]}"
# A job count, always: a bare --parallel hands make a -j with no number, which
# is unlimited. A clean build then ran ~145 compilers at once on a 10-core Mac
# and took twice as long as -j10 (docs/build-time-profile.md).
# CMAKE_BUILD_PARALLEL_LEVEL, when set, still wins.
jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}
cmake --build "$build_dir" --target "$target" --parallel "$jobs"

if [[ $target == carve-sync-tests ]]; then
    binary="$build_dir/carve-sync-tests_artefacts/$config/carve-sync-tests"
elif [[ $target == carve ]]; then
    if [[ "$(uname)" == "Darwin" ]]; then
        binary="$build_dir/carve_artefacts/$config/Carve DAW.app/Contents/MacOS/Carve DAW"
    else
        binary="$build_dir/carve_artefacts/$config/Carve DAW"
    fi
elif [[ $target == carve-playground ]]; then
    if [[ "$(uname)" == "Darwin" ]]; then
        binary="$build_dir/carve-playground_artefacts/$config/carve-playground.app/Contents/MacOS/carve-playground"
    else
        binary="$build_dir/carve-playground_artefacts/$config/carve-playground"
    fi
elif [[ $target == carve-tests ]]; then
    binary="$build_dir/carve-tests_artefacts/$config/carve-tests"
else
    binary="$build_dir/carve-render_artefacts/$config/carve-render"
fi

exec "$binary" "$@"
