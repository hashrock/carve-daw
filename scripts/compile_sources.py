"""What scripts/check-no-pch.py and scripts/check-shadow.py share: which
sources to check, and how each one is compiled, from compile_commands.json.

"Changed" is from where this branch left the base (origin/main unless
CARVE_FORMAT_BASE says otherwise) to the working tree, as in
scripts/check-tidy.sh. A changed header is checked through the source next
to it (Foo.h -> Foo.cpp) when there is one, since a header is only ever
compiled as part of a source.
"""

import json
import os
import shlex
import subprocess
import sys

ROOT = os.path.realpath(os.path.join(os.path.dirname(__file__), ".."))
OURS = ("src", "tests")


def usage_and_exit(doc):
    print(doc.strip())
    sys.exit(0)


def parse_args(argv, doc):
    """Returns (mode, base, files): mode is changed, all or files."""
    mode, base, files = "changed", os.environ.get("CARVE_FORMAT_BASE", "origin/main"), []
    if argv[:1] == ["--all"]:
        mode = "all"
    elif argv[:1] == ["--"]:
        mode, files = "files", argv[1:]
    elif argv[:1] in (["-h"], ["--help"]):
        usage_and_exit(doc)
    elif argv:
        base = argv[0]
    return mode, base, files


def load_database(build_dir):
    """Every compile in the build, one per source (the first target that
    builds it), as {path: (directory, arguments)}."""
    path = os.path.join(build_dir, "compile_commands.json")
    if not os.path.isfile(path):
        sys.exit(f"no {path}. Configure first (cmake -B {build_dir}), "
                 "or point CARVE_TIDY_BUILD_DIR at a build directory that has one.")
    compiles = {}
    for e in json.load(open(path)):
        source = os.path.realpath(os.path.join(e["directory"], e["file"]))
        if source not in compiles:
            args = e["arguments"] if "arguments" in e else shlex.split(e["command"])
            compiles[source] = (e["directory"], args)
    return compiles


def without_pch(args):
    """The compile without the precompiled header, as a build with
    CARVE_USE_PCH=OFF (CI's no-pch job) does it: no -include-pch, and no
    -include of the header the PCH was made from either, so every source has
    to include what it uses. Also without -o/-c, for -fsyntax-only."""
    kept, i = [], 0
    while i < len(args):
        a = args[i]
        nxt = args[i + 1] if i + 1 < len(args) else None
        if a == "-Xclang" and nxt in ("-include-pch", "-include"):
            i += 4          # -Xclang -include(-pch) -Xclang <file>
        elif a == "-Xclang" and nxt == "-fno-pch-timestamp":
            i += 2
        elif a in ("-include",) and nxt and "cmake_pch" in nxt:
            i += 2
        elif a in ("-Winvalid-pch", "-fpch-instantiate-templates"):
            i += 1
        elif a in ("-o", "-c"):
            i += 2
        else:
            kept.append(a)
            i += 1
    return kept


def ours(source):
    return os.path.relpath(source, ROOT).split(os.sep)[0] in OURS


def changed_files(base):
    if subprocess.run(["git", "rev-parse", "--verify", "--quiet", base + "^{commit}"],
                      cwd=ROOT, capture_output=True).returncode != 0:
        sys.exit(f"no such revision '{base}' to compare with. "
                 "Fetch it (git fetch origin main) or name another.")
    merge_base = subprocess.run(["git", "merge-base", base, "HEAD"], cwd=ROOT,
                                capture_output=True, text=True, check=True).stdout.strip()
    out = subprocess.run(["git", "diff", "--name-only", "--diff-filter=ACMR", merge_base,
                          "--", "*.cpp", "*.h"], cwd=ROOT, capture_output=True, text=True,
                         check=True).stdout
    # A new file not yet added is a change too, and git diff leaves it out.
    out += subprocess.run(["git", "ls-files", "--others", "--exclude-standard",
                           "--", "*.cpp", "*.h"], cwd=ROOT, capture_output=True, text=True,
                          check=True).stdout
    return [os.path.join(ROOT, f) for f in out.split()]


def choose(compiles, mode, base, files, name):
    """The sources to compile, and the files whose findings count (the
    changed ones, headers included; None means every file of ours)."""
    if mode == "all":
        return sorted(s for s in compiles if ours(s)), None
    wanted = changed_files(base) if mode == "changed" else [os.path.realpath(f) for f in files]
    chosen = []
    for f in wanted:
        source = f if f.endswith(".cpp") else os.path.splitext(f)[0] + ".cpp"
        if source in compiles:
            chosen.append(source)
        elif f.endswith(".cpp"):
            print(f"{name}: {os.path.relpath(f, ROOT)} is not compiled in this build; skipped.",
                  file=sys.stderr)
    return sorted(set(chosen)), set(wanted)


def sdk_args():
    """Homebrew's libclang does not know where the Mac SDK is, which
    AppleClang finds by itself."""
    if sys.platform == "darwin":
        sdk = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True)
        if sdk.returncode == 0:
            return ["-isysroot", sdk.stdout.strip()]
    return []
