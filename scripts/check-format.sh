#!/usr/bin/env bash
#
# Checks that the C++ lines a change touches follow .clang-format. Only those
# lines: the tree as a whole is not formatted to it (.clang-format says why),
# and a check of whole files would fail on every one of them.
#
#   scripts/check-format.sh              lines changed since origin/main
#   scripts/check-format.sh <base>       ... since <base> (a branch, a commit)
#   CARVE_FORMAT_BASE=<base> scripts/check-format.sh
#
# "Changed" is from where this branch left <base> (their merge base) to the
# working tree, so uncommitted edits count and what landed on <base> since
# does not. A new file counts once it is added to the index (git add -N is
# enough); git does not diff files it has never been told about.
#
# Exits 1 and prints the diff that would fix it when a changed line is off;
# apply it with
#
#   git clang-format --binary <clang-format> $(git merge-base <base> HEAD)
#
# Exits 0, saying so, when clang-format is not installed: the check is for
# machines that have it (brew install llvm, apt install clang-format), not a
# reason to fail a build on one that does not.

set -euo pipefail

cd "$(dirname "$0")/.."

base=${1:-${CARVE_FORMAT_BASE:-origin/main}}

# clang-format and its git wrapper, from PATH first (a versioned name is what
# apt installs), then Homebrew's LLVM, which is keg-only and so not on PATH.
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

if ! clang_format=$(find_tool clang-format) || ! git_clang_format=$(find_tool git-clang-format); then
    echo "check-format: clang-format (and git-clang-format) not found; skipping." >&2
    echo "check-format: install it with 'brew install llvm' or 'apt install clang-format'." >&2
    exit 0
fi

if ! git rev-parse --verify --quiet "$base^{commit}" > /dev/null; then
    echo "check-format: no such revision '$base' to compare with." >&2
    echo "check-format: fetch it (git fetch origin main) or name another: scripts/check-format.sh <base>" >&2
    exit 2
fi

merge_base=$(git merge-base "$base" HEAD)

# --diff prints the changes rather than making them. Its exit status is no
# guide (older versions return 0 either way), so the output is: when nothing
# needs changing it is one of two fixed messages, or nothing at all.
out=$("$git_clang_format" --binary "$clang_format" --diff \
        --extensions c,h,cc,cpp,cxx,hpp,hxx,m,mm \
        "$merge_base" 2>&1) || true

case "$out" in
    "" | "no modified files to format" | "clang-format did not modify any files")
        echo "check-format: changed lines since $(git rev-parse --short "$merge_base") ($base) are formatted."
        exit 0
        ;;
esac

echo "$out"
echo
echo "check-format: the lines above, changed since $base, do not follow .clang-format." >&2
echo "check-format: to apply the fix: git clang-format --binary $clang_format $merge_base" >&2
exit 1
