#!/bin/sh
#
# The compiler launcher of the targets that precompile tracktion_engine.h
# (carve_precompile_engine in CMakeLists.txt):
#
#   ccache-pch-launcher.sh <cmake> <ccache> [key=value ...] <compiler> <args...>
#
# Every compile but the one that makes the PCH goes to ccache unchanged.
# That one is changed in two ways:
#
#   * base_dir is taken off its ccache settings, so its cache entry is keyed
#     by this checkout's absolute paths. A clang PCH records the absolute
#     paths of the files it was made from (the cmake_pch.hxx stub in the
#     build directory among them) and checks them whenever it is read. One
#     made in another checkout, handed back by a cache shared through
#     base_dir, names that checkout's files: compiles here fail once they
#     are gone ("could not find file ... referenced by AST file"), and
#     depend on them until then.
#
#   * <pch>.sum is written beside it: the compile's arguments and the
#     contents of every file the PCH was made from, with this checkout's
#     path replaced by a placeholder. With pch_external_checksum=true
#     ccache hashes the .sum in place of the PCH for the compiles that use
#     it, so those are still shared between checkouts although each
#     checkout's PCH differs in the paths inside it. When the inputs cannot
#     be listed the .sum holds a hash of the PCH itself: correct, only not
#     shared.

cmake=$1
shift

is_pch=0
for arg in "$@"; do
    if [ "$arg" = "-emit-pch" ]; then
        is_pch=1
        break
    fi
done
if [ $is_pch = 0 ]; then
    exec "$@"
fi

# Rebuild the command without base_dir=, remembering its value, and find the
# output and the depfile. ccache's own path and its key=value settings come
# before the compiler; n_launcher counts them.
base_dir=
out=
depfile=
prev=
n_launcher=0
phase=ccache
for arg in "$@"; do
    case $phase in
        ccache)
            set --
            n_launcher=1
            phase=settings ;;
        settings)
            case $arg in
                -*|/*) phase=compiler ;;
                base_dir=*) base_dir=${arg#base_dir=}; continue ;;
                *=*) n_launcher=$((n_launcher + 1)) ;;
                *) phase=compiler ;;
            esac ;;
    esac
    case $prev in
        -o) out=$arg ;;
        -MF) depfile=$arg ;;
    esac
    prev=$arg
    set -- "$@" "$arg"
done

if [ -z "$out" ]; then
    exec "$@"
fi
sum="$out.sum"
rm -f "$sum"

"$@" || exit $?

if [ -n "$base_dir" ]; then
    escaped=$(printf '%s\n' "$base_dir" | sed 's/[][\.*^$|&/]/\\&/g')
    normalise() { sed "s|$escaped|@CHECKOUT@|g"; }
else
    normalise() { cat; }
fi

tmp="$sum.tmp.$$"
{
    echo "carve pch sum 1"
    i=0
    for arg in "$@"; do
        i=$((i + 1))
        [ $i -gt $n_launcher ] && printf '%s\n' "$arg"
    done | normalise
} > "$tmp" || exit 1

listed=0
if [ -n "$depfile" ] && [ -f "$depfile" ]; then
    # The depfile is Make syntax: drop the target and the line continuations,
    # and let xargs undo the backslash of an escaped space.
    if sed -e '1s/^[^:]*:[[:space:]]*//' -e 's/\\$//' "$depfile" \
            | xargs "$cmake" -E sha256sum > "$tmp.files" 2>/dev/null; then
        normalise < "$tmp.files" >> "$tmp" && listed=1
    fi
    rm -f "$tmp.files"
fi
if [ $listed = 0 ]; then
    echo "pch itself" >> "$tmp"
    "$cmake" -E sha256sum "$out" >> "$tmp" || { rm -f "$tmp"; exit 1; }
fi
mv -f "$tmp" "$sum"
