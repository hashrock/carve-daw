#!/usr/bin/env python3
"""Keep code from branching on a Generator's or an Effect's type by name.

  python3 scripts/check-type-branches.py            check
  python3 scripts/check-type-branches.py --counts   print today's counts

What differs between generator types belongs in the type tables:
GeneratorTypeInfo in src/model/GeneratorTypes.cpp, EffectDescriptor in
src/plugins/EffectTypes.cpp (docs/DEVELOPMENT.md, ジェネレーターの型を足す).
A branch on the type's name -- `generator.isUtau()`, `getType() ==
Generator::gabberKickType` -- is the same fact written somewhere else, and
the next type added finds the table and misses the branch.

#113 moved such branches into the tables twice, and both times they grew
back within days (lines with a predicate call): f8b4cd4 took them from 86
to 73, and two days later there were 90; 806e0d7 took them to 80, and by
2026-12-13 there were 90 again. One that came in with 4df7c02:

    if ((generator.isSoundFont() || generator.isUtau() || generator.isBreak())
        && sounds.size() > 1)

-- "keeps one sound" is a capability, and it went in as a list of names.

Too many to forbid outright, so this is a ratchet: BASELINE holds how many
each file has today. A file with more fails; a file with fewer fails too,
until its number here is lowered, so the count only goes down.

What counts: a call to one of Generator's or Effect's isX() predicates that
compares the type (read from src/model/SongModel.h, so a new one is counted
too), and a comparison with a Generator:: or Effect:: ...Type constant.
The tables themselves (GeneratorTypes.cpp, EffectTypes.cpp) and the
predicates' own definitions do not count.

An exception goes on the line, with why, until when, and who said yes:

    if (generator.isUtau())   // type-branch: <reason> (until 2027-01-31, approved by <name>)

An exception past its date fails.
"""

import datetime
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCES = ("src",)
SUFFIXES = {".cpp", ".h", ".mm"}
TABLES = {"src/model/GeneratorTypes.cpp", "src/plugins/EffectTypes.cpp"}
MODEL_HEADER = "src/model/SongModel.h"

# Path -> how many branches on a type's name it has. Lower a number when you
# remove one; never raise it.
BASELINE = {
    "src/app/EffectSlotList.cpp": 1,
    "src/app/ExportComponent.cpp": 1,
    "src/app/GeneratorController.cpp": 29,
    "src/app/GeneratorWindow.cpp": 15,
    "src/app/MainComponent.cpp": 1,
    "src/app/MainComponentReference.cpp": 3,
    "src/app/MainComponentWindows.cpp": 1,
    "src/app/MixerComponent.cpp": 2,
    "src/app/PlaylistAutomation.cpp": 1,
    "src/app/PlaylistClipboard.cpp": 2,
    "src/app/PlaylistComponent.cpp": 6,
    "src/app/PlaylistDrags.cpp": 1,
    "src/app/PlaylistEditing.cpp": 1,
    "src/app/PlaylistFileDrop.cpp": 1,
    "src/app/PlaylistPaint.cpp": 2,
    "src/app/PlaylistRack.cpp": 2,
    "src/model/GeneratorModel.cpp": 1,
    "src/model/ModelProblems.cpp": 6,
    "src/model/SongModel.cpp": 4,
    "src/sync/CoreSong.cpp": 1,
    "src/sync/SongPlugins.cpp": 1,
    "src/visual/VisualRenderer.cpp": 1,
}

PREDICATE = re.compile(r'bool\s+(is\w+)\s*\(\)\s*const\s*\{\s*return\s+getType\s*\(\)\s*==')
CONSTANT = re.compile(r'[!=]=\s*(?:model::)?(?:Generator|Effect)::\w+Type\b'
                      r'|\b(?:Generator|Effect)::\w+Type\s*[!=]=')
EXCEPTION = re.compile(r'//\s*type-branch:.*\(until (\d{4}-\d{2}-\d{2}), approved by [^)]+\)')


def predicates():
    text = (ROOT / MODEL_HEADER).read_text(encoding="utf-8")
    return sorted(set(PREDICATE.findall(text)))


def count_file(path, calls, today, expired):
    n = 0
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        code = line.split("//", 1)[0]
        hits = len(calls.findall(code)) + len(CONSTANT.findall(code))
        if hits == 0 or PREDICATE.search(code):
            continue
        if (m := EXCEPTION.search(line)):
            if datetime.date.fromisoformat(m.group(1)) < today:
                expired.append(f"{path.relative_to(ROOT)}:{number}: exception expired {m.group(1)}")
            continue
        n += hits
    return n


def main():
    names = predicates()
    calls = re.compile(r'(?:\.|->)(?:' + "|".join(names) + r')\s*\(\s*\)')
    today = datetime.date.today()
    expired = []
    counts = {}

    for top in SOURCES:
        for path in sorted((ROOT / top).rglob("*")):
            rel = str(path.relative_to(ROOT))
            if path.suffix not in SUFFIXES or rel in TABLES:
                continue
            if (n := count_file(path, calls, today, expired)):
                counts[rel] = n

    if "--counts" in sys.argv:
        for rel, n in sorted(counts.items()):
            print(f'    "{rel}": {n},')
        return 0

    grew, shrank = [], []
    for rel in sorted(set(counts) | set(BASELINE)):
        now, was = counts.get(rel, 0), BASELINE.get(rel, 0)
        if now > was:
            grew.append(f"{rel}: {now} branches on a type's name, {was} allowed")
        elif now < was:
            shrank.append(f"{rel}: {now} now, BASELINE says {was}")

    if grew:
        print("New branches on a Generator's or Effect's type by name.")
        print("Say what differs in the type's row instead: GeneratorTypeInfo in")
        print("src/model/GeneratorTypes.cpp, EffectDescriptor in src/plugins/EffectTypes.cpp,")
        print("and ask the table (docs/DEVELOPMENT.md, ジェネレーターの型を足す).\n")
        print("\n".join(grew))
    if shrank:
        print("\nFewer branches than BASELINE in scripts/check-type-branches.py: lower these")
        print("numbers to what is there now, so they cannot come back.\n")
        print("\n".join(shrank))
    if expired:
        print("\n" + "\n".join(expired))

    if grew or shrank or expired:
        return 1

    print(f"type branches: {sum(counts.values())} in {len(counts)} files, none new "
          f"(predicates: {', '.join(names)})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
