#!/usr/bin/env python3
"""Check that no source under src/ includes a header from a layer above it.

  python3 scripts/check-layers.py

The layers, bottom up (docs/DEVELOPMENT.md, "レイヤ構成"):

  base        src/base       juce_core only (PerfProbe)
  kernels     src/kernels    the generators' sound, state and MIDI: no engine, no GUI
  voice       src/voice      the singers' DSP and text: leaves
  visual      src/visual     pictures, flipbooks, GIFs: a leaf
  model       src/model      the song document (may use voice and visual)
  plugins     src/plugins    the tracktion plugins (may use voice, not the model)
  sync        src/sync       the model projected onto the engine
  export      src/export     the video encoders (visual, and the audio formats)
  engine      src/*.h|.cpp   EngineSetup.h and the headless renderer
  app         src/app        the GUI
  devhost     src/devhost    a kernel and its editor on their own (stand-alone host, renderer)
  playground  src/playground the UI playground

A file may include its own layer and the ones its row allows below. It fails
(exit 1) on any other #include "...", and on an engine or GUI module (the
<tracktion_engine/...> or <juce_gui_...> headers) included below the plugins.
The exceptions it knows about are listed in EXCEPTIONS with the reason; one
that no longer happens is reported too, so the list does not outlive them.
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
TESTS = ROOT / "tests"

ALLOWED = {
    "base":       {"base"},
    "kernels":    {"base", "kernels"},
    "voice":      {"base", "voice"},
    "visual":     {"base", "visual"},
    "model":      {"base", "voice", "visual", "model"},
    "plugins":    {"base", "voice", "visual", "kernels", "plugins"},
    "sync":       {"base", "voice", "visual", "kernels", "model", "plugins", "sync"},
    "export":     {"base", "visual", "export"},
    "engine":     {"base", "voice", "visual", "kernels", "model", "plugins", "sync", "export", "engine"},
    "app":        {"base", "voice", "visual", "kernels", "model", "plugins", "sync", "export", "engine", "app"},
    # The app's editors are what it shows, but never the parts of the app
    # that need the engine: check_devhost_includes below.
    "devhost":    {"base", "kernels", "app", "devhost"},
    "playground": {"base", "voice", "visual", "kernels", "model", "plugins", "sync", "export", "engine", "app",
                   "devhost", "playground"},
}

# Layers that stay headless and engine-free: the model's tests link them
# without tracktion or a GUI (docs/DEVELOPMENT.md, テスト).
HEADLESS = {"base", "kernels", "voice", "visual", "model", "export"}
HEAVY_MODULE = re.compile(r"^(tracktion_engine/|juce_gui_|juce_audio_processors/)")

# (including file, included file), both relative to the repository, and why
# it is allowed for now.
EXCEPTIONS = {
    ("src/visual/VisualRenderer.h", "src/model/VisualSampler.h"):
        "the renderer builds its scene from model::Song (VisualScene::build); "
        "splitting the scene from the model is a design change of its own",
    **{("src/RenderMain.cpp", f"tests/{name}"): "V5: the renderer's --check-* modes live in tests/"
       for name in ["NoteOffPlayback.h", "SignalPathChecks.h", "DuckerCheck.h", "ReinitialiseCheck.h", "DryReplayCheck.h", "WavetableAnalysis.h",
                    "VideoExportCheck.h", "PresetAudition.h", "UtauResynthesis.h", "UtauMemoryBench.h",
                    "EnglishSinging.h", "CorePlaybackCheck.h", "CoreExportCheck.h", "WebGenerators.h", "RustPortsCheck.h"]},
}

INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*([<"])([^">]+)[">]')


def layer_of(path):
    parts = path.relative_to(ROOT).parts

    if parts[0] == "tests":
        return "tests"

    return "engine" if len(parts) == 2 else parts[1]


def resolve(including, name):
    for candidate in (including.parent / name, SRC / name, TESTS / name):
        if candidate.is_file():
            return candidate.resolve()

    return None


def quoted_includes(path):
    for line in path.read_text(encoding="utf-8", errors="replace").split("\n"):
        m = INCLUDE.match(line)

        if m:
            yield m.groups()


def check_devhost_includes():
    """A dev host runs without the engine, so nothing it includes, however
    deep, may include <tracktion_engine/...>: an editor it shows has to stay
    engine-free (WavetableEditor.h over WavetableControls.h, not the plugin)."""
    problems = []

    for start in sorted((SRC / "devhost").rglob("*")):
        if start.suffix not in (".h", ".cpp") or not start.is_file():
            continue

        seen, stack = set(), [(start, [start])]

        while stack:
            path, chain = stack.pop()

            for quote, name in quoted_includes(path):
                if quote == "<":
                    if name.startswith("tracktion_engine/"):
                        via = " -> ".join(str(c.relative_to(ROOT)) for c in chain)
                        problems.append(f"{via} includes <{name}>: a dev host has no engine")
                    continue

                target = resolve(path, name)

                if target is not None and target not in seen:
                    seen.add(target)
                    stack.append((target, chain + [target]))

    return problems


def main():
    problems = check_devhost_includes()
    seen_exceptions = set()

    for path in sorted(SRC.rglob("*")):
        if path.suffix not in (".h", ".hpp", ".cpp", ".mm") or not path.is_file():
            continue

        layer = layer_of(path)

        if layer not in ALLOWED:
            problems.append(f"{path.relative_to(ROOT)}: src/{layer} is in no layer (add it to ALLOWED)")
            continue

        for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").split("\n"), 1):
            m = INCLUDE.match(line)

            if not m:
                continue

            quote, name = m.groups()
            where = f"{path.relative_to(ROOT)}:{number}"

            if quote == "<":
                if layer in HEADLESS and HEAVY_MODULE.match(name):
                    problems.append(f"{where}: {layer} includes <{name}>")
                continue

            target = resolve(path, name)

            if target is None:
                continue   # generated (JuceHeader, binary data) or a dependency's

            target_layer = layer_of(target)

            if target_layer in ALLOWED[layer]:
                continue

            pair = (str(path.relative_to(ROOT)), str(target.relative_to(ROOT)))

            if pair in EXCEPTIONS:
                seen_exceptions.add(pair)
                continue

            problems.append(f"{where}: {layer} includes {target_layer} ({target.relative_to(ROOT)})")

    for pair in EXCEPTIONS:
        if pair not in seen_exceptions:
            problems.append(f"exception no longer needed: {pair[0]} -> {pair[1]} (remove it from EXCEPTIONS)")

    for p in problems:
        print(f"error: {p}")

    print(f"layers: {len(problems)} problems, {len(seen_exceptions)} known exceptions")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
