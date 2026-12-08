#!/usr/bin/env python3
"""Regenerate the Quint traces the sync tests replay against the app's code.

  python3 scripts/quint-traces.py [--traces 16] [--steps 24] [--seed 7]

Runs spec/document.qnt's `current` module through `quint run` (which has to
be on the PATH: npm i -g @informalsystems/quint), checking `holds` on every
state, and writes each trace to tests/traces/document/NN.itf.json. The
replay is tests/QuintTraceReplay.cpp ("Quint traces replay ..." in
carve-sync-tests): it does each trace's actions to a real Song, UndoManager
and Edit and compares what it gets with the state the spec says comes next.

The traces are committed, so the test needs no Quint. Run this again after
a change to the spec and commit what it writes; with the same seed and the
same spec it writes the same files.

What is kept of Quint's ITF output: the variables the replay reads, under
their own names (Quint's Rust backend prefixes them with the module path),
and `history` cut down to its length, which is all the replay compares and
most of a trace's bytes. Everything else is as Quint wrote it, ints as
{"#bigint": "..."} and all.
"""

import argparse
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SPEC = ROOT / "spec" / "document.qnt"
OUT = ROOT / "tests" / "traces" / "document"

KEPT = ["lastAction", "doc", "liveType", "liveKnob", "pos", "file", "savedCompare"]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--traces", type=int, default=16)
    parser.add_argument("--steps", type=int, default=24)
    parser.add_argument("--seed", default="7")
    args = parser.parse_args()

    quint = shutil.which("quint")
    if quint is None:
        sys.exit("quint is not on the PATH (npm i -g @informalsystems/quint)")

    with tempfile.TemporaryDirectory() as scratch:
        pattern = str(pathlib.Path(scratch) / "t_{seq}.itf.json")
        subprocess.run([quint, "run", str(SPEC), "--main=current", "--invariant=holds",
                        f"--max-steps={args.steps}", f"--max-samples={args.traces}",
                        f"--n-traces={args.traces}", f"--seed={args.seed}", f"--out-itf={pattern}"],
                       check=True, cwd=ROOT, stdout=subprocess.DEVNULL)

        written = sorted(pathlib.Path(scratch).glob("t_*.itf.json"), key=lambda p: int(p.stem.split("_")[1].split(".")[0]))
        if not written:
            sys.exit("quint wrote no traces")

        if OUT.exists():
            for old in OUT.glob("*.itf.json"):
                old.unlink()
        OUT.mkdir(parents=True, exist_ok=True)

        for index, path in enumerate(written):
            trace = json.loads(path.read_text())
            states = []

            for state in trace["states"]:
                plain = {name.split("::")[-1]: value for name, value in state.items()}
                kept = {"#meta": plain["#meta"]}
                kept.update({name: plain[name] for name in KEPT})
                kept["historyLength"] = {"#bigint": str(len(plain["history"]))}
                states.append(kept)

            out = {"#meta": {"format": "ITF", "source": "spec/document.qnt", "main": "current",
                             "seed": args.seed, "trace": index},
                   "vars": KEPT + ["historyLength"],
                   "states": states}
            (OUT / f"{index:02d}.itf.json").write_text(json.dumps(out, separators=(",", ":")) + "\n")

    print(f"{len(written)} traces in {OUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
