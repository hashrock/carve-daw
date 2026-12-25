#!/usr/bin/env bash
#
# Fuzz the parsers and decoders (fuzz/, docs/DEVELOPMENT.md ファジング).
#
#   scripts/fuzz.sh                       every target, a minute each
#   scripts/fuzz.sh song midi             those targets only
#   scripts/fuzz.sh --seconds 3600 song   an hour on the song file
#   scripts/fuzz.sh --jobs 4 song         four fuzzing processes at once
#   scripts/fuzz.sh --replay              the committed corpora once each, as
#                                         a regression test (any compiler)
#   scripts/fuzz.sh --replay --generated  ...and what fuzzing has found since
#   scripts/fuzz.sh --minimize song crash-<hash>
#                                         the smallest input that still fails
#   scripts/fuzz.sh --build               build, do not run
#
# Fuzzing needs a clang with libFuzzer, which Apple's has not: Homebrew's
# (brew install llvm), or $FUZZ_CXX. It configures build-fuzz with it.
# --replay builds in build-fuzz-replay with the default compiler instead.
#
# Corpora: fuzz/corpus/<target> is the seed corpus, committed, small, and
# only ever read here. What fuzzing finds goes to fuzz/generated/<target>
# and a failing input to fuzz/artifacts/<target>; both stay out of git. A
# failure found is minimized, fixed, and its input copied into the seed
# corpus, where every --replay runs it from then on.

set -euo pipefail

cd "$(dirname "$0")/.."

all_targets=(song ust ustx midi gif voicebank zip sfz psd portrait)
seconds=60
jobs=1
mode=fuzz
generated=0
targets=()

usage() { sed -n '3,25p' "$0" | cut -c3-; }

while [[ $# -gt 0 ]]; do
    case "$1" in
        --seconds)   seconds=$2; shift 2 ;;
        --jobs)      jobs=$2; shift 2 ;;
        --replay)    mode=replay; shift ;;
        --generated) generated=1; shift ;;
        --minimize)  mode=minimize; shift ;;
        --build)     mode=build; shift ;;
        -h|--help)   usage; exit 0 ;;
        -*)          echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
        *)           targets+=("$1"); shift ;;
    esac
done

build_jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}

# Abort rather than exit on a report, so libFuzzer keeps the input.
#
# The leak checker only off the Mac. Apple's ASan has none (and refuses to
# start when asked for one); Homebrew's has, but there it reports its own
# symbolizer's buffers, and libFuzzer runs a whole-heap leak scan after
# every input that allocated more than it freed -- which, with JUCE's string
# pool growing as it should, is most of them: the voicebank target ran at 1
# input a second with it, 236 without. On Linux it is on, with what it must
# not report in fuzz/lsan.supp, each with why.
if [[ $(uname) == Darwin ]]; then
    leaks=0
else
    leaks=1
fi
export ASAN_OPTIONS=${ASAN_OPTIONS:-abort_on_error=1:detect_leaks=$leaks:print_stacktrace=1}
export UBSAN_OPTIONS=${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}
export LSAN_OPTIONS=${LSAN_OPTIONS:-suppressions=$PWD/fuzz/lsan.supp}

if [[ $mode == replay ]]; then
    build_dir=build-fuzz-replay
    if [[ ! -f $build_dir/CMakeCache.txt ]]; then
        cmake -B "$build_dir" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
              -DCARVE_BUILD_FUZZERS=ON -DCARVE_BUILD_TESTS=OFF -DCARVE_BUILD_PLAYGROUND=OFF
    fi
    [[ ${#targets[@]} -gt 0 ]] || targets=("${all_targets[@]}")
    build_targets=()
    for t in "${targets[@]}"; do build_targets+=("carve-fuzz-$t-replay"); done
    cmake --build "$build_dir" --target "${build_targets[@]}" --parallel "$build_jobs"

    status=0
    for t in "${targets[@]}"; do
        dirs=("fuzz/corpus/$t")
        [[ $generated == 1 && -d fuzz/generated/$t ]] && dirs+=("fuzz/generated/$t")
        log="$build_dir/replay-$t.log"
        if "$build_dir/fuzz/carve-fuzz-$t-replay" "${dirs[@]}" > "$log" 2>&1; then
            echo "== $t: $(tail -n 1 "$log")"
        else
            # The last "Running:" line names the input; the report follows it.
            echo "== $t: FAILED" >&2
            tail -n 40 "$log" >&2
            status=1
        fi
    done
    exit $status
fi

if [[ $(uname) == Darwin ]]; then
    cxx=${FUZZ_CXX:-/opt/homebrew/opt/llvm/bin/clang++}
else
    cxx=${FUZZ_CXX:-clang++}
fi
cc=${FUZZ_CC:-${cxx%++}}

if ! command -v "$cxx" > /dev/null; then
    echo "No clang with libFuzzer at $cxx: brew install llvm, or set FUZZ_CXX." >&2
    exit 1
fi

# Apple's ar and ranlib on the Mac, not the LLVM ones beside that clang:
# CMakeLists.txt hands ranlib an Apple-only flag for every archive.
archive_tools=()
if [[ $(uname) == Darwin ]]; then
    archive_tools=(-DCMAKE_AR="$(xcrun -f ar)" -DCMAKE_RANLIB="$(xcrun -f ranlib)")
fi

build_dir=build-fuzz
if [[ ! -f $build_dir/CMakeCache.txt ]]; then
    # RelWithDebInfo at -O1: fast enough to fuzz, with lines in the stacks.
    # NDEBUG, so jassert stays quiet; what a target holds the code to it
    # checks itself (CARVE_FUZZ_CHECK).
    cmake -B "$build_dir" \
          -DCMAKE_BUILD_TYPE=RelWithDebInfo \
          -DCMAKE_C_FLAGS_RELWITHDEBINFO="-O1 -g" \
          -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-O1 -g" \
          -DCMAKE_C_COMPILER="$cc" \
          -DCMAKE_CXX_COMPILER="$cxx" \
          ${archive_tools[@]+"${archive_tools[@]}"} \
          -DCARVE_USE_PCH=OFF \
          -DCARVE_BUILD_FUZZERS=ON \
          -DCARVE_BUILD_TESTS=OFF \
          -DCARVE_BUILD_PLAYGROUND=OFF
fi

if [[ $mode == minimize ]]; then
    [[ ${#targets[@]} == 2 ]] || { echo "--minimize <target> <input>" >&2; exit 2; }
    t=${targets[0]} input=${targets[1]}
    cmake --build "$build_dir" --target "carve-fuzz-$t" --parallel "$build_jobs"
    mkdir -p "fuzz/artifacts/$t"
    out="fuzz/artifacts/$t/minimized-$(basename "$input")"
    "$build_dir/fuzz/carve-fuzz-$t" -minimize_crash=1 -max_total_time=120 \
        -exact_artifact_path="$out" "$input" || true
    echo "minimized: $out"
    exit 0
fi

[[ ${#targets[@]} -gt 0 ]] || targets=("${all_targets[@]}")
build_targets=()
for t in "${targets[@]}"; do build_targets+=("carve-fuzz-$t" "carve-fuzz-$t-replay"); done
cmake --build "$build_dir" --target "${build_targets[@]}" --parallel "$build_jobs"

[[ $mode == build ]] && exit 0

status=0
for t in "${targets[@]}"; do
    mkdir -p "fuzz/generated/$t" "fuzz/artifacts/$t"
    # A hang is one input running past -timeout. Every input here takes
    # well under a second, but on a loaded machine (several fuzzers and
    # builds at once) ones that took 0.1 s on their own hit 10 s, so the
    # limit leaves that room; a real hang runs past any of it.
    args=(
        -max_total_time="$seconds"
        -timeout=30
        -rss_limit_mb=4096
        -max_len=65536
        -print_final_stats=1
        -artifact_prefix="fuzz/artifacts/$t/"
    )
    [[ -f fuzz/dict/$t.dict ]] && args+=(-dict="fuzz/dict/$t.dict")
    # Fork mode for several processes: it shares one corpus between them
    # and still stops at the time limit, which -jobs does not.
    if [[ $jobs -gt 1 ]]; then
        args+=(-fork="$jobs")
    fi

    echo "== $t: $seconds s"
    # The generated directory first: libFuzzer writes what it finds into the
    # first one it is given, and only reads the seeds.
    if ! "$build_dir/fuzz/carve-fuzz-$t" "${args[@]}" "fuzz/generated/$t" "fuzz/corpus/$t"; then
        echo "== $t: FAILED, input in fuzz/artifacts/$t" >&2
        status=1
    fi
done

exit $status
