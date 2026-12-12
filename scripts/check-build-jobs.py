#!/usr/bin/env python3
"""Find a build command whose --parallel has no job count.

  python3 scripts/check-build-jobs.py

With the Makefile generator a bare --parallel hands make a -j with no number,
which is unlimited: a clean build ran ~145 compilers at once on a 10-core Mac
and took twice as long as -j10 (docs/build-time-profile.md). Nor does
CMAKE_BUILD_PARALLEL_LEVEL help: CMake reads it only when --parallel is not
given at all. So every command an agent or a person might copy -- in a
script, a workflow, a doc, a comment -- carries a number: `--parallel 8`, or
a variable that holds one (`--parallel "$jobs"`).

AGENTS.md said so in words, and the bare form kept coming back: eight of them
were on main when this check was written, one added two days after the rule.

Looks at every tracked text file. Fails (exit 1) naming each line.
"""

import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

# A build command runs to the end of the line or to what ends a command in a
# doc or a script: a backtick, &&, ;, a pipe. Within it, --parallel (or -j)
# not followed by a count -- a digit, or a shell variable that holds one.
COMMAND = re.compile(r'cmake\s+--build\b[^`;|&\n]*')
BARE = re.compile(r'(?:--parallel|(?<!\S)-j)(?![ \t=]*(?:\d|"?\$))')

SKIP_SUFFIXES = {".png", ".jpg", ".gif", ".wav", ".ogg", ".mp3", ".m4a", ".sf2",
                 ".pdf", ".ico", ".icns", ".zip", ".a", ".dylib", ".idx", ".itf.json"}


def tracked_files():
    out = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, check=True,
                         capture_output=True).stdout.decode()
    for name in out.split("\0"):
        if name and not any(name.endswith(s) for s in SKIP_SUFFIXES) \
                and not name.startswith((".cache/", "fuzz/corpus/")):
            yield name


def main():
    problems = []

    for name in tracked_files():
        try:
            text = (ROOT / name).read_text(encoding="utf-8")
        except (UnicodeDecodeError, IsADirectoryError, FileNotFoundError):
            continue

        for number, line in enumerate(text.splitlines(), 1):
            if any(BARE.search(command.group()) for command in COMMAND.finditer(line)):
                problems.append(f"{name}:{number}: {line.strip()}")

    if problems:
        print("A build command whose --parallel has no job count (make then runs an unlimited -j).")
        print("Give it one: `--parallel 8`, or `--parallel \"$jobs\"` from a variable.\n")
        print("\n".join(problems))
        return 1

    print("build commands: every --parallel has a job count")
    return 0


if __name__ == "__main__":
    sys.exit(main())
