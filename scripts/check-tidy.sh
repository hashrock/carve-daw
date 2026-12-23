#!/usr/bin/env bash
#
# Runs clang-tidy (.clang-tidy: bugprone-*, the static analyser, two more)
# over the C++ sources a change touches.
#
#   scripts/check-tidy.sh              .cpp files changed since origin/main
#   scripts/check-tidy.sh <base>       ... since <base> (a branch, a commit)
#   scripts/check-tidy.sh --all        every source in the build
#   scripts/check-tidy.sh -- <file>... the files named
#
#   CARVE_FORMAT_BASE=<base>     the default base, as check-format.sh reads it
#   CARVE_TIDY_BUILD_DIR=<dir>   the build directory to read (default: build)
#   CARVE_TIDY_JOBS=<n>          files checked at once (default: the CPUs)
#
# "Changed" is from where this branch left <base> to the working tree, as in
# scripts/check-format.sh. A header is checked through the sources that
# include it: a change to a header alone checks nothing here, so name a
# source that includes it after --.
#
# It reads <build dir>/compile_commands.json, which CMake writes when it
# configures (CMAKE_EXPORT_COMPILE_COMMANDS in CMakeLists.txt); configure
# first. The compiles in it are rewritten for clang-tidy, which is not the
# compiler that built them: the precompiled header (CARVE_USE_PCH, on by
# default on the Mac) is AppleClang's and unreadable to another clang, so
# it is dropped and its header included as text instead -- the same source,
# a slower parse. A file compiled by more than one target is checked once.
#
# Exits 1 when clang-tidy reports anything, 0 with a note when clang-tidy is
# not installed.

set -euo pipefail

cd "$(dirname "$0")/.."

mode=changed
base=${CARVE_FORMAT_BASE:-origin/main}
files=()

case "${1:-}" in
    --all) mode=all ;;
    --)    mode=files; shift; files=("$@") ;;
    -h|--help) sed -n '3,30p' "$0" | cut -c3-; exit 0 ;;
    "")    ;;
    *)     base=$1 ;;
esac

build_dir=${CARVE_TIDY_BUILD_DIR:-build}
jobs=${CARVE_TIDY_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}

find_tool() {
    local name=$1 candidate
    for candidate in "$name" "$name"-{23,22,21,20,19,18,17}; do
        if command -v "$candidate" > /dev/null 2>&1; then
            command -v "$candidate"
            return 0
        fi
    done
    for candidate in /opt/homebrew/opt/llvm/bin/"$name" /usr/local/opt/llvm/bin/"$name"; do
        if [[ -x $candidate ]]; then
            echo "$candidate"
            return 0
        fi
    done
    return 1
}

if ! clang_tidy=$(find_tool clang-tidy); then
    echo "check-tidy: clang-tidy not found; skipping." >&2
    echo "check-tidy: install it with 'brew install llvm' or 'apt install clang-tidy'." >&2
    exit 0
fi

if [[ ! -f $build_dir/compile_commands.json ]]; then
    echo "check-tidy: no $build_dir/compile_commands.json. Configure first (cmake -B $build_dir)," >&2
    echo "check-tidy: or point CARVE_TIDY_BUILD_DIR at a build directory that has one." >&2
    exit 2
fi

if [[ $mode == changed ]]; then
    if ! git rev-parse --verify --quiet "$base^{commit}" > /dev/null; then
        echo "check-tidy: no such revision '$base' to compare with." >&2
        echo "check-tidy: fetch it (git fetch origin main) or name another: scripts/check-tidy.sh <base>" >&2
        exit 2
    fi
    merge_base=$(git merge-base "$base" HEAD)
    while IFS= read -r f; do
        files+=("$f")
    done < <(git diff --name-only --diff-filter=ACMR "$merge_base" -- '*.cpp'
             # A new file not yet added is a change too.
             git ls-files --others --exclude-standard -- '*.cpp')
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/carve-tidy.XXXXXX")
trap 'rm -rf "$tmp"' EXIT

# The rewritten compile database, and the list of files to check: those
# asked for that the build compiles (a source no target builds on this
# platform -- a Windows-only one, say -- is skipped, with a note).
python3 - "$build_dir/compile_commands.json" "$tmp" "$mode" "${files[@]+"${files[@]}"}" <<'EOF'
import json, os, shlex, sys

db_path, out_dir, mode, wanted = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
root = os.getcwd()

entries, seen = [], set()
for e in json.load(open(db_path)):
    path = os.path.realpath(os.path.join(e["directory"], e["file"]))
    if path in seen:
        continue
    seen.add(path)
    args = e["arguments"] if "arguments" in e else shlex.split(e["command"])
    kept, i = [], 0
    while i < len(args):
        a = args[i]
        nxt = args[i + 1] if i + 1 < len(args) else None
        if a == "-Xclang" and nxt == "-include-pch":
            i += 4      # -Xclang -include-pch -Xclang <pch>
            continue
        if a == "-Xclang" and nxt == "-fno-pch-timestamp":
            i += 2
            continue
        if a in ("-Winvalid-pch", "-fpch-instantiate-templates"):
            i += 1
            continue
        kept.append(a)
        i += 1
    entries.append({"directory": e["directory"], "file": path, "arguments": kept})

json.dump(entries, open(os.path.join(out_dir, "compile_commands.json"), "w"))

ours = [e["file"] for e in entries
        if os.path.relpath(e["file"], root).split(os.sep)[0] in ("src", "tests")]

if mode == "all":
    chosen = sorted(ours)
else:
    chosen = []
    for f in wanted:
        path = os.path.realpath(f)
        if path in seen:
            chosen.append(path)
        else:
            print(f"check-tidy: {f} is not compiled in this build; skipped.", file=sys.stderr)

with open(os.path.join(out_dir, "files"), "w") as out:
    out.write("".join(p + "\n" for p in chosen))
EOF

count=$(wc -l < "$tmp/files" | tr -d ' ')
if [[ $count == 0 ]]; then
    echo "check-tidy: no changed sources to check."
    exit 0
fi

# Homebrew's clang-tidy on the Mac does not know where the SDK is, which
# AppleClang (the compiler in the database) finds by itself.
extra=
if [[ $(uname) == Darwin ]] && command -v xcrun > /dev/null 2>&1; then
    extra="--extra-arg=-isysroot$(xcrun --show-sdk-path)"
fi

echo "check-tidy: $count file(s), $jobs at a time, with $clang_tidy"

# One clang-tidy per file, each one's report kept whole and printed after
# them all. Every finding is an error (--warnings-as-errors), which is what
# makes clang-tidy's exit status say whether there was one. The "N warnings
# generated" lines count what HeaderFilterRegex in .clang-tidy kept out of
# the report (JUCE's headers, mostly) and are dropped.
mkdir "$tmp/out"
export CARVE_TIDY="$clang_tidy" CARVE_TIDY_TMP="$tmp" CARVE_TIDY_EXTRA="$extra"
tr '\n' '\0' < "$tmp/files" \
    | xargs -0 -n 1 -P "$jobs" sh -c '
        log="$CARVE_TIDY_TMP/out/$(printf "%s" "$0" | tr "/" "_").log"
        "$CARVE_TIDY" -p "$CARVE_TIDY_TMP" --quiet --warnings-as-errors="*" $CARVE_TIDY_EXTRA "$0" > "$log" 2>&1 \
            || echo "$0" >> "$CARVE_TIDY_TMP/failed"
        ' \
    || true

for log in "$tmp"/out/*.log; do
    grep -v -E '^[0-9]+ warnings? (and [0-9]+ errors? )?generated\.$' "$log" || true
done

if [[ -s $tmp/failed ]]; then
    echo "check-tidy: clang-tidy found problems in $(wc -l < "$tmp/failed" | tr -d ' ') of $count file(s)." >&2
    exit 1
fi
echo "check-tidy: $count file(s) clean."
