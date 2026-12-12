#!/usr/bin/env python3
"""Writes cases.json: the event sequences and settings both renderers play.

One case is { name, rate, samples, instrument, events: [[sample, note, velocity]] }
plus optional "repeat" (render N times, for timing) and "cppFresh" (C++ only:
leave the plugin's tree empty instead of writing the patch to it).

Both sides read the same file, split it into 512-sample blocks the same way,
and turn velocity v into v / 127 the way JUCE does.
"""

import json
import sys

DRUMS = {"kick": 36, "rim": 37, "snare": 38, "clap": 39, "lowTom": 41, "closedHat": 42,
         "midTom": 45, "openHat": 46, "highTom": 48, "cowbell": 56}

cases = []


def case(name, instrument, events, seconds, rate=44100, **extra):
    cases.append({"name": name, "rate": rate, "samples": int(round(seconds * rate)),
                  "instrument": instrument, "events": sorted(events, key=lambda e: e[0]), **extra})


def groove(rate, bars=2, bpm=120):
    """Two bars of sixteenths touching every drum, with the closed hat choking
    the open one and a few hits off the grid."""
    step = 60.0 / bpm / 4 * rate
    ev = []
    for bar in range(bars):
        for s in range(16):
            at = int(round((bar * 16 + s) * step)) + (7 if s % 2 else 0)  # a little swing, off the block grid
            if s in (0, 6, 10):
                ev.append([at, 36, 120 if s == 0 else 96])
            if s in (4, 12):
                ev.append([at, 38, 110])
                ev.append([at, 39, 90])
            if s % 2 == 0 and s not in (6, 14):
                ev.append([at, 42, 70 + 4 * s])
            if s in (6, 14):
                ev.append([at, 46, 100])  # choked by the next closed hat
            if s == 3:
                ev.append([at, 37, 80])
            if s == 9:
                ev.append([at, 56, 90])
            if bar == bars - 1 and s >= 12:
                ev.append([at, (41, 45, 48, 50)[s - 12], 100])
    return ev


DS = {"type": "drumSynth"}

# Every drum alone, at three velocities, off the block grid.
for drum, note in DRUMS.items():
    for vel in (1, 64, 127):
        case(f"ds-{drum}-v{vel}", DS, [[300, note, vel]], 2.5)

# Aliases, a key with no drum, and a velocity-0 note-on (JUCE: a note-off).
case("ds-aliases", DS, [[100, 40, 100], [20000, 43, 100], [40000, 44, 100], [60000, 47, 100],
                         [80000, 50, 100], [100000, 60, 127], [100500, 38, 0]], 3.0)

# Every knob away from its default.
nondefault = {"type": "drumSynth", "kickTune": 72, "kickDecay": 1.3, "kickSweep": 0.9, "kickDrive": 0.65,
              "kickClick": 0.7, "snareSnappy": 0.2, "snareDecay": 0.4, "clapDecay": 0.6,
              "closedHatDecay": 0.25, "openHatDecay": 1.2, "tomDecay": 0.8,
              "kickLevel": -6, "rimLevel": 4.5, "snareLevel": -12.5, "clapLevel": 5, "closedHatLevel": -20,
              "openHatLevel": 3, "tomLevel": -2.25, "cowbellLevel": 6}
case("ds-params", nondefault, [[i * 9000 + 13, n, 100] for i, n in enumerate(DRUMS.values())], 4.0)

# Out of range: clipped to the parameter's range, as tracktion clips it.
clipped = {"type": "drumSynth", "kickTune": 200, "kickDecay": -1, "kickSweep": 3, "snareDecay": 9,
           "closedHatDecay": 0.001, "kickLevel": 20, "snareLevel": -60}
case("ds-clipped", clipped, [[50, 36, 127], [30000, 38, 127], [60000, 42, 127]], 2.0)

# The closed hat chokes the open one: later, at the very next sample, and at the same sample.
case("ds-hat-choke", DS, [[1000, 46, 120], [9000, 42, 100], [30000, 46, 127], [30001, 42, 90],
                           [50000, 46, 110], [50000, 42, 110], [70000, 42, 100], [72000, 46, 100]], 3.0)

# Retriggers mid-decay: the filters and (for clap, hats, cowbell) the oscillators carry on.
case("ds-retrigger", DS, [[100, 36, 127], [6100, 36, 90], [20000, 38, 120], [21000, 38, 60],
                           [40000, 39, 127], [40600, 39, 100], [60000, 41, 110], [64000, 41, 110],
                           [80000, 56, 100], [83000, 56, 127], [100000, 37, 100], [100900, 37, 100]], 3.5)

# Hits on block edges and several in one block.
case("ds-block-edges", DS, [[0, 36, 100], [511, 42, 100], [512, 38, 100], [1023, 39, 100], [1024, 46, 100],
                             [1030, 37, 100], [1031, 56, 100], [1032, 45, 100], [1032, 48, 100]], 2.0)

for i in range(8):
    case(f"ds-preset{i}", {"type": "drumSynth", "preset": i}, groove(44100), 6.0)

case("ds-groove-48k", DS, groove(48000), 6.0, rate=48000)
case("ds-groove-96k", {"type": "drumSynth", "preset": "Techno Rumble"}, groove(96000), 6.0, rate=96000)

# Gabber Kick: every factory preset at both rates, one full-velocity hit at
# sample 0 (so the output is the rendered kick itself), then a pattern that
# cuts, repitches and scales it.
for rate in (44100, 48000):
    for i in range(8):
        case(f"gk-p{i}-{rate}-hit", {"type": "gabberKick", "preset": i}, [[0, 36, 127]], 1.3, rate=rate)
    for i in range(8):
        r = rate
        ev = [[0, 36, 127], [int(0.25 * r) + 3, 36, 100], [int(0.5 * r), 38, 110], [int(0.75 * r) + 100, 24, 127],
              [int(1.0 * r) + 511, 48, 90], [int(1.4 * r), 36, 1], [int(1.6 * r), 36, 127], [int(1.6 * r) + 200, 35, 127],
              [int(2.0 * r) + 17, 37, 64]]
        case(f"gk-p{i}-{rate}-pattern", {"type": "gabberKick", "preset": i}, ev, 3.0, rate=rate)

custom_stages = [
    {"shape": "Linear", "drive": 3, "mix": 1, "startFreq": 90, "endFreq": 4000, "startGain": -6, "endGain": 9, "q": 0.5},
    {"shape": "Hard Clip", "points": [[-1, -0.9], [-0.3, -0.85], [0, 0.1], [0.4, 0.9], [1, 0.95]], "output": 2},
    {"shape": "Wavefold", "drive": 20, "mix": 0.5, "q": 4},
    {"shape": "Rectifier", "enabled": False},
    {"shape": "Asymmetric", "drive": -6, "mix": 0.3, "output": -9},
    {"shape": "Soft Clip", "points": [[-1, 1], [1, -1]]},
]
case("gk-custom", {"type": "gabberKick", "base": 48, "sweep": 400, "pitchDecay": 0.03, "attack": 0.004,
                   "duration": 1.0, "click": 0.9, "noise": 0.6, "gain": -3, "normalize": False,
                   "stages": custom_stages}, [[10, 36, 127], [30000, 31, 127]], 2.0)
case("gk-limited", {"type": "gabberKick", "preset": "Industrial", "gain": 12}, [[0, 36, 127]], 1.0)
case("gk-extreme", {"type": "gabberKick", "base": 1000, "sweep": -5, "pitchDecay": 0, "attack": 0,
                    "duration": 5, "click": 2, "noise": -1, "gain": 40,
                    "stages": [{"q": 100, "drive": 50, "output": 30, "startFreq": 1, "endFreq": 1e6,
                                "startGain": 80, "endGain": -80, "mix": 7}]}, [[0, 36, 127], [44100, 60, 127]], 1.5)
case("gk-no-stages", {"type": "gabberKick", "stages": []}, [[0, 36, 127]], 1.0)
# What a brand-new generator plays in carve-daw: nothing written to its tree,
# so the stages never went through JSON. Rust always rounds them as if they
# had (see dsp::juce_json_round_trip), so a small difference is expected here.
case("gk-fresh-default", {"type": "gabberKick"}, [[0, 36, 127]], 1.0, cppFresh=True)

# Timing workloads: a minute of each, rendered a few times.
bench_ds = []
for k in range(30):
    bench_ds += [[e[0] + k * 88200, e[1], e[2]] for e in groove(44100, bars=1)]
case("bench-drumSynth", {"type": "drumSynth", "preset": 3}, bench_ds, 60.0, repeat=5)
bench_gk = []
for k in range(120):
    bench_gk += [[k * 22050, 36 if k % 4 else 31, 120]]
case("bench-gabberKick", {"type": "gabberKick", "preset": 2}, bench_gk, 60.0, repeat=5)

json.dump(cases, open(sys.argv[1] if len(sys.argv) > 1 else "cases.json", "w"), indent=1)
