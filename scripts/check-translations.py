#!/usr/bin/env python3
"""Check src/app/Translations_ja.h against the TRANS() calls in src/app (and
src/export and src/sync, whose messages the app shows).

  python3 scripts/check-translations.py

Fails (exit 1) on what would quietly break a translation:
  - a line in the table that does not parse, or an English key given twice;
  - a <marker> on one side and not the other (the call site's .replace()
    would leave "<name>" on screen, or the value would vanish);
  - a key that no TRANS ("...") in src/app uses any more (the English was
    reworded and the Japanese now does nothing).

Lists, without failing, the TRANS() strings in src/app that the table does
not have: those show in English, which is allowed, but is usually an
oversight. JUCE's own keys (OK, Cancel, Hide...) are used inside JUCE, so
they are exempt from the unused check.

Also warns, without failing, about English that never reaches TRANS at all:
a display call (setText, setTooltip, addItem, drawText ...) whose first
argument is a quoted literal with a word in it. A literal that is meant to
stay as it is -- a name, a unit, a format -- is let through by a
"// notrans" comment on its line, or by NOT_TRANSLATED below when it is the
same everywhere.

And fails on a table line that breaks the naming policy at the top of
Translations_ja.h: Carve's concept names (Generator, Pattern, Playlist ...)
stay English in Japanese too. The names are read from the "concepts:" and
"katakana:" lines of that header, the one place they are listed:
  - a concept name in the English (a capitalised whole word) has to be in
    the Japanese, spelled the same;
  - the Japanese may not have a katakana rendering of one (パターン,
    ミキサー ...). マスタリングチェーン and テンポ are general words and are
    not on the list.
A line that is right to differ goes in CONCEPT_EXCEPTIONS, with its reason.
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TABLE = ROOT / "src/app/Translations_ja.h"
JUCE_KEYS = {"OK", "Cancel", "Yes", "No", "Hide", "Hide Others", "Show All", "Quit"}

# A C++ string literal's contents: anything but an unescaped quote.
LITERAL = r'"((?:[^"\\]|\\.)*)"'


def unescape(s):
    return (s.replace('\\"', '"').replace("\\'", "'")
             .replace("\\t", "\t").replace("\\r", "\r").replace("\\n", "\n"))


def unescape_cpp(s):
    return s.replace('\\"', '"').replace("\\\\", "\\").replace("\\n", "\n").replace("\\t", "\t")


def markers(s):
    return sorted(re.findall(r"<[a-z][a-zA-Z0-9]*>", s))


def table_entries():
    text = TABLE.read_text(encoding="utf-8")
    # Several adjacent literals (MSVC's per-literal limit), joined as C++ does.
    body = "".join(re.findall(r'R"ja\((.*?)\)ja"', text, re.S))
    entries, problems = {}, []

    for number, line in enumerate(body.splitlines(), 1):
        line = line.strip()

        if not line.startswith('"'):
            continue

        m = re.fullmatch(LITERAL + r"\s*=\s*" + LITERAL, line)

        if not m:
            problems.append(f"table line {number} does not parse: {line}")
            continue

        english, japanese = unescape(m.group(1)), unescape(m.group(2))

        if english in entries:
            problems.append(f"table line {number}: {english!r} is given twice")

        if markers(english) != markers(japanese):
            problems.append(f"table line {number}: markers differ: {english!r} -> {japanese!r}")

        entries[english] = japanese

    return entries, problems


def trans_calls(folder="src/app"):
    used = {}

    for path in sorted((ROOT / folder).glob("*.[hc]*")):
        if path.name == TABLE.name:
            continue

        # Comment lines are dropped (their line count kept), so an example
        # in a comment is not taken for a call.
        source = "\n".join("" if l.lstrip().startswith("//") else l
                           for l in path.read_text(encoding="utf-8").split("\n"))

        # TRANS ("a" "b") -- adjacent literals are one string. NEEDS_TRANS
        # marks a literal that reaches TRANS through a variable.
        for m in re.finditer(r"\b(?:NEEDS_)?TRANS\s*\(\s*((?:" + LITERAL + r"\s*)+)\)", source):
            parts = re.findall(LITERAL, m.group(1))
            key = unescape_cpp("".join(parts))
            line = source.count("\n", 0, m.start()) + 1
            used.setdefault(key, f"{path.relative_to(ROOT)}:{line}")

        # juce::translate ("key", "English shown when there is no table"):
        # a key of its own for a word the engine also translates.
        for m in re.finditer(r"\btranslate\s*\(\s*" + LITERAL + r"\s*,", source):
            line = source.count("\n", 0, m.start()) + 1
            used.setdefault(unescape_cpp(m.group(1)), f"{path.relative_to(ROOT)}:{line}")

    return used


# The bottom bar's entries are plain { "keys", "action" } pairs, translated in
# ShortcutHelpBar::setEntries rather than by a TRANS at each list. Their
# literals count as used, in the touch wording too (ShortcutHelpBar::forTouch).
HELP_FILES = ["MainComponent.h", "MixerWindow.h", "PianoRollWindow.h", "PianoRollWindow.cpp", "SampleBrowser.cpp", "PlaylistComponent.cpp",
              "ShortcutHelpBar.h"]
HELP_LINE = re.compile(r'push_back \(\{|Entry \{|setEntries \(\{|onShortcutHelpChanged \(\{|^\s*\{ "|^\s*return \{ \{')


def touch_forms(text):
    t = text.replace("Alt+drag", "long press").replace("Alt+click", "long press")
    for a, b in [("right-click", "long press"), ("right click", "long press"), ("double click", "double tap"),
                 ("double-click", "double tap"), ("dbl-click", "double tap"), ("click", "tap")]:
        t = re.sub(re.escape(a), b, t, flags=re.I)
    return t


def help_literals():
    found = set()

    for name in HELP_FILES:
        for line in (ROOT / "src/app" / name).read_text(encoding="utf-8").split("\n"):
            if HELP_LINE.search(line):
                for literal in re.findall(LITERAL, line):
                    found.add(unescape_cpp(literal))
                    found.add(touch_forms(unescape_cpp(literal)))

    return found


# The calls that put text in front of the user, with the literal as their
# first argument -- or second, after a receiver such as a Graphics or a
# ComboBox id (addItem ("x", 1) has it first, addSectionHeading too).
DISPLAY_CALL = re.compile(
    r"\b(setText|setButtonText|setTooltip|setTitle|setDescription|setHelpText|setTextToShowWhenEmpty"
    r"|addItem|addSectionHeading|addSubMenu|drawText|drawFittedText|drawMultiLineText"
    r"|showMessageBoxAsync)\s*\(\s*" + LITERAL)

# Literals that are the same in every language: formats, units and names that
# are written in English on purpose (see the table's policy).
NOT_TRANSLATED = {"WAV", "Ogg Vorbis", "English", "Cmd+L", "+ FX", "MASTER", "KICK", "OUTPUT", "DRIVE STAGES",
                  "DRIVE", "EQ", "GR ", "Pitch", "Reduction", "Copyright (C) 2026 hashrock"}


# Table lines allowed to break the concept-name rule, by English key, with
# why. Empty for now: the header's list was written so that the table as it
# stands passes.
CONCEPT_EXCEPTIONS = {}


def concept_lists():
    """The header's "concepts:" and "katakana:" lines, each list joined."""
    concepts, katakana = [], []

    for line in TABLE.read_text(encoding="utf-8").split("\n"):
        m = re.match(r"\s*//\s+(concepts|katakana):\s*(.*)$", line)

        if m:
            names = [n.strip() for n in m.group(2).split(",") if n.strip()]
            (concepts if m.group(1) == "concepts" else katakana).extend(names)

    return concepts, katakana


def concept_problems(entries):
    concepts, katakana = concept_lists()
    problems = []

    if not concepts or not katakana:
        return ["the concepts: / katakana: lines are missing from the table's header"]

    for english, japanese in entries.items():
        if english in CONCEPT_EXCEPTIONS:
            continue

        for concept in concepts:
            # "Song mode (Song)": the English to look for, and what the
            # Japanese has to keep of it ("Song モード").
            m = re.fullmatch(r"(.*?)\s*\((.*)\)", concept)
            name, kept = (m.group(1), m.group(2)) if m else (concept, concept)

            if re.search(r"(?<![A-Za-z])" + re.escape(name) + r"(?![A-Za-z])", english) and kept not in japanese:
                problems.append(f"concept {name!r} is not kept in English: {english!r} -> {japanese!r}")

        for word in katakana:
            if word in japanese:
                problems.append(f"katakana {word!r} for a concept name: {english!r} -> {japanese!r}")

    return problems


def unwrapped_literals(folder="src/app"):
    found = []

    for path in sorted((ROOT / folder).glob("*.[hc]*")):
        if path.name == TABLE.name:
            continue

        for number, line in enumerate(path.read_text(encoding="utf-8").split("\n"), 1):
            if line.lstrip().startswith("//") or "// notrans" in line:
                continue

            for m in DISPLAY_CALL.finditer(line):
                text = unescape_cpp(m.group(2))

                # A word, two letters or more: "-", "+", "L" and "%" are not English.
                if re.search(r"[A-Za-z]{2,}", text) and text not in NOT_TRANSLATED:
                    found.append(f"{path.relative_to(ROOT)}:{number}: {m.group(1)} ({text!r})")

    return found


def main():
    entries, problems = table_entries()
    used = trans_calls()

    # The video encoders (src/export) say why there is no video export, and
    # the export panel shows it: their strings are the app's.
    for key, where in trans_calls("src/export").items():
        used.setdefault(key, where)

    # As are why a track is not heard or a file not rendered (src/sync), which
    # the app shows as it is given.
    for key, where in trans_calls("src/sync").items():
        used.setdefault(key, where)

    help_used = help_literals()
    unwrapped = unwrapped_literals()
    problems += concept_problems(entries)

    # The plugins TRANS a few messages of their own (parameter names, and
    # the Wavetable kernel's load errors, which the editor shows): a key they use is not unused. They
    # count for that only; what they leave untranslated (parameter names,
    # mostly) is not listed as missing below, which stays about src/app.
    plugin_used = trans_calls("src/plugins")

    # The kernels too, one folder each (src/kernels/<name>): the Wavetable
    # table import's errors are in its WavetableParams.cpp.
    for kernel in sorted(p for p in (ROOT / "src/kernels").iterdir() if p.is_dir()):
        for key, where in trans_calls(str(kernel.relative_to(ROOT))).items():
            plugin_used.setdefault(key, where)

    for english in entries:
        if (english not in used and english not in plugin_used
                and english not in JUCE_KEYS and english not in help_used):
            problems.append(f"unused key (no TRANS uses it): {english!r}")

    missing = [(where, key) for key, where in used.items() if key not in entries]

    for where, key in sorted(missing):
        print(f"untranslated: {where}: {key!r}")

    for where in unwrapped:
        print(f"not in TRANS: {where}")

    for p in problems:
        print(f"error: {p}")

    print(f"{len(entries)} translations, {len(used)} TRANS strings in src/app, "
          f"{len(missing)} untranslated, {len(unwrapped)} not in TRANS, {len(problems)} errors")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
