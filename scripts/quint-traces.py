#!/usr/bin/env python3
"""Regenerate the Quint traces the tests replay against the real code.

  python3 scripts/quint-traces.py [--spec document|transport|transport-app|touch|all] [--traces N] [--steps N] [--seed 7]

Runs a spec's main module through `quint run` (which has to be on the PATH:
npm i -g @informalsystems/quint), checking `holds` on every state, and
writes each trace to tests/traces/<spec>/NN.itf.json:

  document   spec/document.qnt's `current`, 16 traces of 24 steps. Replayed
             by tests/QuintTraceReplay.cpp ("Quint traces replay ..." in
             carve-sync-tests): it does each trace's actions to a real Song,
             UndoManager and Edit and compares what it gets with the state
             the spec says comes next.
  transport  spec/transport.qnt's `transportFixed`, 24 traces of 40 steps,
             and one of each of its named scenarios (`quint test`).
             Replayed by carve-core's player trace test
             (carve-core/src/player/trace_tests.rs, `cargo test trace`): each
             trace's commands sent to a real Session and Player, and every
             block compared with the spec (what each track was sent, its
             held keys, which instrument it plays).
  transport-app  the same spec's `transportApp` (a queue that does not fill)
             stepped by `timeStep` (the position, the loop and the tempo),
             24 traces of 40 steps and its scenarios. Replayed by
             tests/TransportTraceReplay.cpp in carve-sync-tests through the
             app's own Transport and CorePlayback, over carve-core: what
             turns beats into seconds, and at which song's tempo.
  touch      spec/touch.qnt's `touchFixed`, 36 traces of 30 steps, over every
             setting of the fingers, and its scenarios. Replayed by tests/TouchTraceReplay.cpp in
             carve-sync-tests: the fingers put on a real playlist in a
             window, with the volume's fader and the long press.

The traces are committed, so the tests need no Quint. Run this again after
a change to the spec and commit what it writes; with the same seed and the
same spec it writes the same files.

What is kept of Quint's ITF output: the variables the replay reads, under
their own names (Quint's Rust backend prefixes them with the module path),
and a few cut down to what the replay compares (document's `history` to its
length; transport's queue and backlog to theirs, `sent` to its last entry,
the player's tracks to what the code has too).
Everything else is as Quint wrote it, ints as {"#bigint": "..."} and all.
"""

import argparse
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def big(n):
    return {"#bigint": str(n)}


def document_state(plain):
    kept = {name: plain[name] for name in ["lastAction", "doc", "liveType", "liveKnob", "pos", "file", "savedCompare"]}
    kept["historyLength"] = big(len(plain["history"]))
    return kept


def transport_state(plain):
    kept = {name: plain[name] for name in ["lastAction", "song", "tempo", "doc", "down", "uiLoop", "uiSent",
                                          "playing", "pos", "region", "missing"]}
    # Of the player's tracks, what the code has too: not the notes (the
    # song has them), not what the instruments sound (the events say).
    kept["arr"] = {"doc": plain["arr"]["doc"], "tempo": plain["arr"]["tempo"], "tracks": [
        {"id": t["id"], "kind": t["kind"], "active": t["active"], "flush": t["flush"], "heard": t["heard"],
         "inst": {key: t["inst"][key] for key in ["ok", "kind", "doc", "id"]}}
        for t in plain["arr"]["tracks"]]}
    kept["queueLength"] = big(len(plain["queue"]))
    kept["backlogLength"] = big(len(plain["backlog"]))
    kept["lastSent"] = plain["sent"][-1] if plain["sent"] else None
    return kept


def touch_state(plain):
    s = plain["s"]
    kept = {"lastAction": plain["lastAction"]}
    kept.update({name: s[name] for name in ["doc", "popup", "noLongPress", "timing", "down"]})
    kept["held"] = s["held"]["is"]
    kept["phase"] = s["one"]["phase"]
    kept["selected"] = s["sel"]["kind"]
    kept["drags"], kept["asks"] = s["drags"], s["asks"]
    kept["undoSteps"] = big(len(s["history"]))
    return kept


def transport_app_state(plain):
    kept = {name: plain[name] for name in ["lastAction", "tempo", "loadedTempo", "uiLoop", "playing", "pos"]}
    kept["playerTempo"] = plain["arr"]["tempo"]
    kept["lastSent"] = plain["sent"][-1] if plain["sent"] else None
    return kept


SPECS = {
    "document": {"main": "current", "traces": 16, "steps": 24, "state": document_state},
    # Its named scenarios (`run ...Test`) too: random traces seldom land an
    # edit on a sounding note, or on a loop's owed releases.
    "transport": {"main": "transportFixed", "traces": 24, "steps": 40, "state": transport_state, "tests": True},
    "transport-app": {"spec": "transport", "main": "transportApp", "step": "timeStep", "traces": 24, "steps": 40,
                      "state": transport_app_state, "tests": True},
    "touch": {"main": "touchFixed", "init": "initAny", "traces": 36, "steps": 30, "state": touch_state, "tests": True},
}


def generate(quint, name, traces, steps, seed):
    spec = SPECS[name]
    traces = traces or spec["traces"]
    steps = steps or spec["steps"]
    source = ROOT / "spec" / f"{spec.get('spec', name)}.qnt"
    out_dir = ROOT / "tests" / "traces" / name

    with tempfile.TemporaryDirectory() as scratch:
        pattern = str(pathlib.Path(scratch) / "t_{seq}.itf.json")
        subprocess.run([quint, "run", str(source), f"--main={spec['main']}", f"--init={spec.get('init', 'init')}",
                        f"--step={spec.get('step', 'step')}", "--invariant=holds",
                        f"--max-steps={steps}", f"--max-samples={traces}",
                        f"--n-traces={traces}", f"--seed={seed}", f"--out-itf={pattern}"],
                       check=True, cwd=ROOT, stdout=subprocess.DEVNULL)

        written = sorted(pathlib.Path(scratch).glob("t_*.itf.json"), key=lambda p: int(p.stem.split("_")[1].split(".")[0]))
        if not written:
            sys.exit(f"quint wrote no traces for {name}")
        files = [(f"{index:02d}", path, index) for index, path in enumerate(written)]

        if spec.get("tests"):
            tests = pathlib.Path(scratch) / "tests"
            tests.mkdir()
            subprocess.run([quint, "test", str(source), f"--main={spec['main']}", "--max-samples=1",
                            f"--seed={seed}", f"--out-itf={tests}/{{test}}_{{seq}}.itf.json"],
                           check=True, cwd=ROOT, stdout=subprocess.DEVNULL)
            for path in sorted(tests.glob("*.itf.json")):
                # Without the module's path: Windows has no ":" in a file name.
                test = path.name.rsplit("_", 1)[0].split("::")[-1]
                files.append((test, path, test))

        if out_dir.exists():
            for old in out_dir.glob("*.itf.json"):
                old.unlink()
        out_dir.mkdir(parents=True, exist_ok=True)

        for stem, path, index in files:
            trace = json.loads(path.read_text())
            states = []
            for state in trace["states"]:
                plain = {key.split("::")[-1]: value for key, value in state.items()}
                kept = {"#meta": plain["#meta"]}
                kept.update(spec["state"](plain))
                states.append(kept)

            out = {"#meta": {"format": "ITF", "source": f"spec/{source.name}", "main": spec["main"],
                             "seed": seed, "trace": index},
                   "vars": [key for key in states[0] if key != "#meta"],
                   "states": states}
            (out_dir / f"{stem}.itf.json").write_text(json.dumps(out, separators=(",", ":")) + "\n")

    print(f"{len(files)} traces in {out_dir.relative_to(ROOT)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--spec", choices=[*SPECS, "all"], default="all")
    parser.add_argument("--traces", type=int, help="default: the spec's own")
    parser.add_argument("--steps", type=int, help="default: the spec's own")
    parser.add_argument("--seed", default="7")
    args = parser.parse_args()

    quint = shutil.which("quint")
    if quint is None:
        sys.exit("quint is not on the PATH (npm i -g @informalsystems/quint)")

    for name in SPECS if args.spec == "all" else [args.spec]:
        generate(quint, name, args.traces, args.steps, args.seed)


if __name__ == "__main__":
    main()
