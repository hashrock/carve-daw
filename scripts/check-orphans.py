#!/usr/bin/env python3
"""Find sources the build never sees and headers nothing includes.

  python3 scripts/check-orphans.py

Two kinds of orphan, under src/ and tests/:

  unbuilt   a .cpp/.mm/.c that CMakeLists.txt does not name, so no target
            compiles it: left behind by a move or a rename, or added and never
            listed. It still looks like code, and an agent reading it is
            reading something the app does not do.
  unused    a .h that no source or header includes (nor CMakeLists.txt, for a
            precompiled header). Usually the leftover half of a deleted class.

Sources count as listed when their path appears in CMakeLists.txt (every list
there is spelled out, src/... relative to the root) or matches one of its
file(GLOB ...) patterns (the playground's stories). A source that another
source #includes counts too. An include is matched loosely -- any header whose
path ends in the quoted name -- since the targets' include paths differ
(src/, src/kernels, tests/, the playground's fakes); a false "used" costs
less here than a false alarm.

It fails (exit 1) on any orphan not in EXCEPTIONS, and on an exception that is
no longer an orphan, so the list does not outlive them -- as check-layers.py.
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DIRS = ["src", "tests"]
SOURCE_SUFFIXES = {".cpp", ".mm", ".c"}
HEADER_SUFFIXES = {".h", ".hpp"}

# Path relative to the repository -> why it is allowed for now.
EXCEPTIONS = {
}

INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*[<"]([^">]+)[">]', re.MULTILINE)
# A path from the top of the tree (${CMAKE_SOURCE_DIR}/src/...) is the
# group "root", whichever CMakeLists.txt names it; any other is relative to
# that file's directory.
CMAKE_PATH = re.compile(r'(?:(?P<root>\$\{CMAKE_SOURCE_DIR\}/)|^|[\s"(/}])((?:src|tests)/[\w./+\-]+)')
GLOB = re.compile(r'file\s*\(\s*GLOB(?:_RECURSE)?\b([^)]*)\)', re.DOTALL)


def files_under(suffixes):
    for d in DIRS:
        for path in sorted((ROOT / d).rglob("*")):
            if path.suffix in suffixes and path.is_file():
                yield path.relative_to(ROOT).as_posix()


def cmake_files():
    return sorted(p for p in ROOT.glob("**/CMakeLists.txt")
                  if not any(part.startswith(("build", ".")) for part in p.relative_to(ROOT).parts[:-1]))


def listed_in_cmake():
    """Every src/... or tests/... path CMakeLists.txt names, and its globs."""
    listed, globs = set(), []

    for cmake in cmake_files():
        text = cmake.read_text(encoding="utf-8")
        text = re.sub(r"#.*", "", text)   # a path in a comment is not a source
        base = cmake.parent.relative_to(ROOT).as_posix()
        prefix = "" if base == "." else base + "/"

        for m in CMAKE_PATH.finditer(text):
            listed.add(m.group(2) if m.group("root") else prefix + m.group(2))

        for m in GLOB.finditer(text):
            for word in m.group(1).split():
                if "*" in word:
                    word = word.replace("${CMAKE_CURRENT_SOURCE_DIR}/", "")
                    globs.append(prefix + word)

    return listed, globs


def main():
    sources = list(files_under(SOURCE_SUFFIXES))
    headers = list(files_under(HEADER_SUFFIXES))
    listed, globs = listed_in_cmake()

    globbed = {p.relative_to(ROOT).as_posix() for g in globs for p in ROOT.glob(g)}

    includes = set()

    for path in sources + headers:
        text = (ROOT / path).read_text(encoding="utf-8", errors="replace")
        includes.update(INCLUDE.findall(text))

    for cmake in cmake_files():
        text = cmake.read_text(encoding="utf-8")
        includes.update(re.findall(r"<([\w./]+\.h)>", text))
        # A precompiled header named by its path (src/JucePch.h).
        for block in re.findall(r"target_precompile_headers\(([^)]*)\)", text):
            includes.update(re.findall(r"/((?:src|tests)/[\w./]+\.h)", block))

    def included(path):
        return any(path == name or path.endswith("/" + name) for name in includes)

    orphans = {}

    for path in sources:
        if path not in listed and path not in globbed and not included(path):
            orphans[path] = "unbuilt: no target compiles it (list it in CMakeLists.txt, or delete it)"

    for path in headers:
        if not included(path):
            orphans[path] = "unused: nothing includes it"

    problems, known = [], 0

    for path, why in sorted(orphans.items()):
        if path in EXCEPTIONS:
            known += 1
        else:
            problems.append(f"{path}: {why}")

    for path in EXCEPTIONS:
        if path not in orphans:
            problems.append(f"exception no longer needed: {path} (remove it from EXCEPTIONS)")

    for path in sorted(listed):
        if pathlib.PurePosixPath(path).suffix in SOURCE_SUFFIXES | HEADER_SUFFIXES and not (ROOT / path).is_file():
            problems.append(f"{path}: CMakeLists.txt lists it, but there is no such file")

    for p in problems:
        print(f"error: {p}")

    print(f"orphans: {len(problems)} problems, {known} known exceptions "
          f"({len(sources)} sources, {len(headers)} headers)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
