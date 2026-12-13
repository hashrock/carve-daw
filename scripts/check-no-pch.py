#!/usr/bin/env python3
"""Compiles the C++ sources a change touches without the precompiled
header, syntax only, as CI's no-pch job builds them.

    scripts/check-no-pch.py              sources changed since origin/main
    scripts/check-no-pch.py <base>       ... since <base>
    scripts/check-no-pch.py --all        every source in the build
    scripts/check-no-pch.py -- <file>... the files named

    CARVE_TIDY_BUILD_DIR=<dir>   the build directory to read (default: build)
    CARVE_TIDY_JOBS=<n>          files compiled at once (default: 8)

On the Mac the build has a precompiled header made from JUCE's modules
(src/JucePch.h, CARVE_USE_PCH), and it is included into every source, so a
source that uses a JUCE class without including its module compiles here
and fails on Linux and Windows. This compiles each one with the same
command as the build, minus the PCH, and stops at the syntax.

It reads <build dir>/compile_commands.json and the files the build
generates (BinaryData headers and the like): build the app once first.
"""

import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import compile_sources as cs

NAME = "check-no-pch"


def compile_one(compiles, source):
    directory, args = compiles[source]
    command = cs.without_pch(args) + ["-fsyntax-only", source]
    r = subprocess.run(command, cwd=directory, capture_output=True, text=True)
    return source, r.returncode, r.stderr


def main():
    mode, base, files = cs.parse_args(sys.argv[1:], __doc__)
    build_dir = os.environ.get("CARVE_TIDY_BUILD_DIR", "build")
    compiles = cs.load_database(os.path.join(cs.ROOT, build_dir))
    sources, _ = cs.choose(compiles, mode, base, files, NAME)
    if not sources:
        print(f"{NAME}: no changed sources to check.")
        return 0
    jobs = int(os.environ.get("CARVE_TIDY_JOBS", "8"))
    print(f"{NAME}: {len(sources)} file(s), {jobs} at a time")

    failed = []
    with ThreadPoolExecutor(jobs) as pool:
        for source, code, err in pool.map(lambda s: compile_one(compiles, s), sources):
            if code != 0:
                failed.append(source)
                # The errors, not the warnings the build shows anyway.
                print("\n".join(line for line in err.splitlines() if "error" in line) or err)
    if failed:
        print(f"{NAME}: {len(failed)} of {len(sources)} file(s) do not compile without the PCH; "
              "include what they use.", file=sys.stderr)
        for f in failed:
            print(f"  {os.path.relpath(f, cs.ROOT)}", file=sys.stderr)
        return 1
    print(f"{NAME}: {len(sources)} file(s) compile without the PCH.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
