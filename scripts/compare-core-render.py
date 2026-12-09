#!/usr/bin/env python3
"""Render songs with tracktion and with carve-core and list where they differ.

carve-core (the Rust engine, sync/CoreRender.h) plays the same plugins
EditSync sets up, so a song it carries fully should come out the same as
tracktion's render, down to the 24-bit rounding of tracktion's WAV. This runs
carve-render twice per song (plain and --core), compares the two, and for a
song that differs does the same per generator (--only) to say which.

    scripts/compare-core-render.py                     # every sample song
    scripts/compare-core-render.py --sample 2 4        # some of them
    scripts/compare-core-render.py song.carve ...      # project files
    scripts/compare-core-render.py --per-track ...     # every generator, always

Needs a build with CARVE_RUST_WAVETABLE (carve-render --core) and numpy.

The rate is 48 kHz by default rather than the export's 44.1 kHz: at 44.1 kHz
a beat at 96 bpm is 27562.5 samples, and an event exactly half a sample in
rounds one way or the other in tracktion by the floating-point error of its
block arithmetic -- a one-sample difference that says nothing about either
engine.
"""

import argparse
import os
import struct
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_RENDER = os.path.join(HERE, "..", "build", "carve-render_artefacts", "Release", "carve-render")

# tracktion's file is 24-bit: one step is -138.5 dBFS, so anything at or
# under this is the rounding of its file and nothing else.
SAME_DB = -130.0


def read_wav(path):
    with open(path, "rb") as f:
        data = f.read()
    pos, fmt = 12, None
    while pos + 8 <= len(data):
        cid = data[pos:pos + 4]
        size = struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, channels, rate, _, _, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE:
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, channels, rate, bits)
        elif cid == b"data":
            tag, channels, rate, bits = fmt
            if tag == 3 and bits == 32:
                a = np.frombuffer(body, dtype="<f4").astype(np.float64)
            elif bits == 24:
                b = np.frombuffer(body, dtype=np.uint8).reshape(-1, 3).astype(np.int32)
                v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
                a = np.where(v >= 1 << 23, v - (1 << 24), v) / float(1 << 23)
            elif bits == 16:
                a = np.frombuffer(body, dtype="<i2") / 32768.0
            else:
                raise ValueError(f"{path}: {bits}-bit format {tag} is not read here")
            return a.reshape(-1, channels), rate
        pos += 8 + size + (size & 1)
    raise ValueError(f"{path}: no audio")


def db(x):
    return 20.0 * np.log10(max(float(x), 1e-12))


def render(binary, song_args, out, rate, core, only=None):
    args = [binary, "--rate", str(rate)]
    if core:
        args.append("--core")
    if only is not None:
        args += ["--only", only]
    result = subprocess.run(args + song_args + [out], capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"{' '.join(args + song_args)}: {result.stderr.strip() or result.stdout.strip()}")
    return result.stdout


def compare(a_path, b_path):
    # tracktion's file is 24-bit and so clipped at full scale; carve-core's
    # float file is not. Clip both alike, or a mix that goes over says
    # nothing but that.
    top = 1.0 - 2.0 ** -23
    a = np.clip(read_wav(a_path)[0], -1.0, top)
    b = np.clip(read_wav(b_path)[0], -1.0, top)
    n = min(len(a), len(b))
    d = a[:n] - b[:n]
    rms = lambda x: np.sqrt(np.mean(x ** 2)) if x.size else 0.0
    peak_db = db(np.abs(d).max()) if n else -240.0
    out = {"peak": peak_db, "relative": db(rms(d)) - db(rms(a[:n])), "lengths": (len(a), len(b))}
    if peak_db > SAME_DB:
        first = int(np.argmax(np.abs(d).max(axis=1) > 10 ** (SAME_DB / 20)))
        out["first"] = first
    return out


def describe(c, rate):
    if c["peak"] <= SAME_DB:
        return "same"
    return (f"DIFFERS  peak {c['peak']:.1f} dBFS, {c['relative']:.1f} dB under the signal, "
            f"from {c['first'] / rate:.3f} s")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("songs", nargs="*", help=".carve files")
    parser.add_argument("--sample", nargs="*", help="sample song numbers or names (none given: all)")
    parser.add_argument("--rate", type=int, default=48000)
    parser.add_argument("--per-track", action="store_true", help="compare every generator, not only in songs that differ")
    parser.add_argument("--carve-render", default=DEFAULT_RENDER)
    parser.add_argument("--keep", help="folder to keep the renders in")
    args = parser.parse_args()

    targets = [(os.path.basename(s), [s]) for s in args.songs]
    if args.sample is not None or not targets:
        samples = args.sample or ["1", "2", "3", "4"]
        targets += [(f"sample {s}", ["--sample", s]) for s in samples]

    folder = args.keep or tempfile.mkdtemp(prefix="compare-core-")
    os.makedirs(folder, exist_ok=True)
    failures = 0

    for index, (name, song_args) in enumerate(targets):
        te_wav = os.path.join(folder, f"{index}-tracktion.wav")
        core_wav = os.path.join(folder, f"{index}-core.wav")
        try:
            render(args.carve_render, song_args, te_wav, args.rate, core=False)
            log = render(args.carve_render, song_args, core_wav, args.rate, core=True)
        except RuntimeError as e:
            print(f"{name}: could not render: {e}")
            failures += 1
            continue

        generators = [l.split(": ", 1)[1] for l in log.splitlines() if l.strip().startswith("generator: ")]
        left_out = [l.split(": ", 1)[1] for l in log.splitlines() if "left out" in l]
        whole = compare(te_wav, core_wav)
        print(f"{name}: {describe(whole, args.rate)}")
        for item in left_out:
            print(f"    left out: {item}")

        if whole["peak"] > SAME_DB:
            failures += 1
        if whole["peak"] <= SAME_DB and not args.per_track:
            continue

        for g, generator in enumerate(generators):
            te_one = os.path.join(folder, f"{index}-{g}-tracktion.wav")
            core_one = os.path.join(folder, f"{index}-{g}-core.wav")
            try:
                render(args.carve_render, song_args, te_one, args.rate, core=False, only=generator)
                render(args.carve_render, song_args, core_one, args.rate, core=True, only=generator)
            except RuntimeError as e:
                print(f"    {generator}: could not render: {e}")
                continue
            print(f"    {generator}: {describe(compare(te_one, core_one), args.rate)}")

    if not args.keep:
        print(f"(renders in {folder})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
