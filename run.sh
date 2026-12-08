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
#   ./run.sh --sanitize KIND --test   a suite or the renderer under a sanitizer, in
#                                     a build directory of its own: KIND is address
#                                     (ASan+UBSan), thread (TSan) or realtime (RTSan);
#                                     then --test, --sync-test or --render ...
#
# The first configure on a machine downloads tracktion_engine and JUCE (~500MB)
# and takes a while. It goes to a directory every checkout and build directory
# shares (CARVE_DEPS_DIR in CMakeLists.txt), so --asan, --test and worktrees
# do not fetch it again.

set -euo pipefail

cd "$(dirname "$0")"

usage() { sed -n '3,16p' "$0" | cut -c3-; }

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
    # Its own directory at Debug, so the assertions the properties rely on are
    # live and the app's Release build is left alone.
    build_dir=build-tests
    config=Debug
    configure_args=(-DCMAKE_BUILD_TYPE=Debug)
elif [[ $mode == sync-test ]]; then
    # These link the engine, so they live in the app's own build directory:
    # tracktion is compiled there already and this target reuses it rather
    # than paying for a second copy the way a Debug test build would.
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
