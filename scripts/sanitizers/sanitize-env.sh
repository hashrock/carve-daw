# Sourced by run.sh (and usable from CI) with one argument -- address, thread
# or realtime -- from the repository root. Sets build_dir, config and
# configure_args for a sanitizer build of carve-tests, carve-sync-tests and
# carve-render, and exports the sanitizer's runtime options -- this
# script's, then whatever *SAN_OPTIONS already held, which win. See
# docs/DEVELOPMENT.md (Sanitizer).
#
# Every kind compiles the whole tree with the sanitizer, JUCE
# included -- ASan's container checks and TSan's happens-before both go
# wrong when only part of a program is instrumented. Debug, for the
# assertions the suites rely on (and so -O0: JUCE's recommended config
# flags put that after anything given here).
#
# Findings inside JUCE are silenced in this directory's files,
# each with the reason; nothing of src/ is.

carve_sanitizer_dir="$(pwd)/scripts/sanitizers"
carve_sanitizer_cxx_flags=
carve_sanitizer_common="-fno-omit-frame-pointer -g"

# clang everywhere: GCC, a Linux machine's default, takes no ignorelist.
carve_sanitizer_compiler=()
if [[ "$(uname)" != "Darwin" ]]; then
    carve_sanitizer_compiler=(-DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}")
fi

case "$1" in
    address)
        # ASan and UBSan together, and any UBSan finding fatal: a report
        # that scrolls past in a passing run is a report nobody reads.
        build_dir=build-sanitize
        carve_sanitizer_flags="-fsanitize=address,undefined -fno-sanitize-recover=all"
        carve_sanitizer_flags+=" -fsanitize-ignorelist=$carve_sanitizer_dir/ubsan-ignorelist.txt"
        # Neither make nor ccache sees the list as an input. Its hash on
        # every compile line makes make recompile when it changes, and
        # extra_files_to_hash keeps ccache from handing back an object
        # compiled under the old list (a -D alone does not: ccache's
        # preprocessor mode leaves -D out of the key).
        carve_sanitizer_flags+=" -DCARVE_SANITIZER_LIST=$(shasum "$carve_sanitizer_dir/ubsan-ignorelist.txt" | cut -c1-12)"
        export CCACHE_EXTRAFILES="$carve_sanitizer_dir/ubsan-ignorelist.txt"
        carve_sanitizer_link="-fsanitize=address,undefined"
        # LeakSanitizer does not run on macOS; off on Linux too, so both hold
        # the suites to the same (the fuzzers look for leaks, scripts/fuzz.sh).
        # check_initialization_order is left at its default (off): every TU
        # that declares juce::Identifier globals (the model's ids) builds
        # them at start-up through juce::StringPool, which reads a
        # juce::Atomic in juce_Time.cpp that is dynamically initialised (to
        # the 0 it already holds) -- JUCE's order, harmless, and not
        # suppressible by file in Apple's ASan.
        export ASAN_OPTIONS="halt_on_error=1:detect_leaks=0:suppressions=$carve_sanitizer_dir/asan.supp:detect_stack_use_after_return=1:strict_string_checks=1:print_stacktrace=1${ASAN_OPTIONS:+:$ASAN_OPTIONS}"
        export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1${UBSAN_OPTIONS:+:$UBSAN_OPTIONS}"
        ;;
    thread)
        build_dir=build-tsan
        carve_sanitizer_flags="-fsanitize=thread"
        carve_sanitizer_link="-fsanitize=thread"
        # TSan gives every function a landing pad that runs __tsan_func_exit
        # when an exception passes, and where the function had no personality
        # routine of its own it uses ___gcc_personality_v0. With C++'s, Objective-C's
        # and carve-core's rust_eh_personality that makes four, and Apple's
        # compact unwind encoding holds three, so ld refuses the link. Without
        # compact unwind info the unwinder reads __eh_frame (DWARF) instead:
        # slower to throw, which a test build does not mind.
        if [[ "$(uname)" == "Darwin" ]]; then
            carve_sanitizer_link+=" -Wl,-no_compact_unwind"
        fi
        export TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1:suppressions=$carve_sanitizer_dir/tsan.supp${TSAN_OPTIONS:+:$TSAN_OPTIONS}"
        ;;
    realtime)
        # RealtimeSanitizer is LLVM 20 and later; Apple's clang does not have
        # it, so on the Mac this one builds with Homebrew's (brew install llvm), and
        # elsewhere with the one at CARVE_LLVM_PREFIX.
        carve_llvm=${CARVE_LLVM_PREFIX:-$(brew --prefix llvm 2>/dev/null || echo /opt/homebrew/opt/llvm)}
        if [[ ! -x $carve_llvm/bin/clang++ ]]; then
            echo "RealtimeSanitizer needs LLVM 20 or later (brew install llvm, or set CARVE_LLVM_PREFIX)" >&2
            return 2 2>/dev/null || exit 2
        fi
        build_dir=build-rtsan
        carve_sanitizer_flags="-fsanitize=realtime"
        carve_sanitizer_link="-fsanitize=realtime"
        carve_sanitizer_compiler=(-DCMAKE_C_COMPILER="$carve_llvm/bin/clang" -DCMAKE_CXX_COMPILER="$carve_llvm/bin/clang++")
        if [[ "$(uname)" == "Darwin" ]]; then
            # The SDK spelled out: Homebrew's clang looks for one named after
            # the running macOS, which Xcode need not ship, and CMake 4 no
            # longer picks one by itself. Apple's ar and ranlib, which take the
            # flags CMakeLists.txt gives them. And the SDK's libc++ headers
            # rather than Homebrew's: those are newer than the system libc++
            # the program runs against, and the headers should match the
            # library.
            carve_sdk=$(xcrun --show-sdk-path)
            carve_sanitizer_cxx_flags="-nostdinc++ -isystem $carve_sdk/usr/include/c++/v1"
            carve_sanitizer_compiler+=(-DCMAKE_OSX_SYSROOT="$carve_sdk" -DCMAKE_AR=/usr/bin/ar -DCMAKE_RANLIB=/usr/bin/ranlib)
        fi
        # The first violation ends the run with a failing status, as the
        # other kinds do; RTSAN_OPTIONS=halt_on_error=0 instead lists every
        # distinct stack once and exits 0 (the counts are printed at exit).
        export RTSAN_OPTIONS="halt_on_error=1:print_stats_on_exit=1:suppressions=$carve_sanitizer_dir/rtsan.supp${RTSAN_OPTIONS:+:$RTSAN_OPTIONS}"
        ;;
    *)
        echo "--sanitize takes address, thread or realtime, not '$1'" >&2
        return 2 2>/dev/null || exit 2
        ;;
esac

config=Debug
configure_args=(
    -DCMAKE_BUILD_TYPE=Debug
    ${carve_sanitizer_compiler[@]+"${carve_sanitizer_compiler[@]}"}
    -DCMAKE_C_FLAGS="$carve_sanitizer_common $carve_sanitizer_flags"
    -DCMAKE_CXX_FLAGS="$carve_sanitizer_common $carve_sanitizer_flags $carve_sanitizer_cxx_flags"
    -DCMAKE_EXE_LINKER_FLAGS="$carve_sanitizer_link"
    -DCMAKE_SHARED_LINKER_FLAGS="$carve_sanitizer_link"
    # Not run under a sanitizer, so not configured here either.
    -DCARVE_BUILD_PLAYGROUND=OFF
)
