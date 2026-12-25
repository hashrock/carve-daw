#!/usr/bin/env python3
"""Compares what the web version made of a song with what the app made of it
(scripts/check-web-song.sh runs it):

    compare-web-song.py <app.json> <web.json> [<app.wav> <native.f32> <wasm.f32>]

The songs must be the same, number for number: the app writes some numbers as
strings with every digit, and leaves out what is a default. The sounds may
differ in the last bits (another FFT and libm): past -80 dBFS fails.

The wasm's may differ more, and still be right: the Modelled Voice's folds are
a model that grows a difference in the last bit into another waveform of the
same voice (nudging its Breath knob by the least a float can moves the app's
own export further). So where the wasm's samples differ, its loudness, half
second by half second, must not."""

import array
import json
import math
import struct
import sys

# What a song means when it leaves these out (carve-core's song.rs).
DEFAULTS = {"group": None, "panLaw": None, "pan": 0.0, "loop": None}


def plain(value):
    if isinstance(value, dict):
        # What tells a rewritten file from the last: the app's is its time.
        return {k: plain(v) for k, v in value.items() if k != "modified" and not (k in DEFAULTS and plain(v) == DEFAULTS[k])}
    if isinstance(value, list):
        return [plain(v) for v in value]
    if isinstance(value, bool) or value is None:
        return value
    if isinstance(value, (int, float)):
        return float(value)
    try:
        return float(value) if value else value
    except ValueError:
        return value


def differences(a, b, at=""):
    if isinstance(a, dict) and isinstance(b, dict):
        for k in sorted(set(a) | set(b)):
            if k not in a or k not in b:
                yield f"{at}.{k}: only in the {'web' if k not in a else 'app'}'s"
            else:
                yield from differences(a[k], b[k], f"{at}.{k}")
    elif isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            yield f"{at}: {len(a)} in the app's, {len(b)} in the web's"
        for i, (x, y) in enumerate(zip(a, b)):
            yield from differences(x, y, f"{at}[{i}]")
    elif isinstance(a, float) and isinstance(b, float):
        # The app prints its JSON's plain numbers with 15 digits. A fader's
        # curve is floats, which each prints its own way.
        same_float = "Automation[" in at and struct.pack("f", a) == struct.pack("f", b)
        if not same_float and not math.isclose(a, b, rel_tol=1e-13, abs_tol=1e-13):
            yield f"{at}: {a!r} in the app's, {b!r} in the web's"
    elif at.endswith(".file") and isinstance(b, str) and not b.endswith(".wav"):
        pass  # the app plays a WAV made of it
    elif a != b:
        yield f"{at}: {a!r} in the app's, {b!r} in the web's"


def app_sound(path):
    """The export's samples, as floats: PCM of 16 or 24 bits, or float."""
    data = open(path, "rb").read()
    at, kind, bits = 12, 0, 0
    while at + 8 <= len(data):
        name, size = struct.unpack_from("<4sI", data, at)
        if name == b"fmt ":
            kind, bits = struct.unpack_from("<H12xH", data, at + 8)
            if kind == 0xFFFE:  # WAVE_FORMAT_EXTENSIBLE: its subformat
                kind = struct.unpack_from("<H", data, at + 32)[0]
        elif name == b"data":
            body = data[at + 8 : at + 8 + size]
            if (kind, bits) == (3, 32):
                return array.array("f", body)
            if (kind, bits) == (1, 16):
                return [s / 32768 for s in array.array("h", body)]
            if (kind, bits) == (1, 24):
                return [int.from_bytes(body[i : i + 3], "little", signed=True) / 8388608 for i in range(0, len(body), 3)]
            break
        at += 8 + size + size % 2
    raise SystemExit(f"{path}: not a WAV this reads (format {kind}, {bits} bits)")


def worst_difference(a, b):
    # The app rounds the length of its file its own way: a few frames of
    # silence more.
    if abs(len(a) - len(b)) > 8:
        raise SystemExit(f"FAIL: {len(a)} samples in the app's export, {len(b)} in the web's")
    worst = max(abs(x - y) for x, y in zip(a, b))
    return 20 * math.log10(worst) if worst else -math.inf


def loudness(samples, window=44100):
    for i in range(0, len(samples) - window, window):
        power = sum(x * x for x in samples[i : i + window]) / window
        yield 10 * math.log10(power + 1e-12)


def main():
    app, web = (plain(json.load(open(p))) for p in sys.argv[1:3])
    found = list(differences(app, web))
    for line in found[:20]:
        print("  " + line)
    if found:
        raise SystemExit(f"FAIL: {len(found)} differences in the song")
    print("  the song is the same")
    if len(sys.argv) < 6:
        return
    a = app_sound(sys.argv[3])
    native, wasm = (array.array("f", open(p, "rb").read()) for p in sys.argv[4:6])
    level = worst_difference(a, native)
    print(f"  the sound differs by {level:.1f} dBFS at most")
    if level > -80:
        raise SystemExit("FAIL: the sound is not the same")
    level = worst_difference(a, wasm)
    print(f"  the wasm's by {level:.1f} dBFS")
    if level > -80:
        # Quieter than -60 dBFS is not heard beside the rest.
        louder = max(abs(max(x, -60) - max(y, -60)) for x, y in zip(loudness(a), loudness(wasm)))
        print(f"  and is {louder:.2f} dB louder or quieter at most")
        if louder > 1.5:
            raise SystemExit("FAIL: the wasm's sound is not the same")


main()
