#!/usr/bin/env python3
"""Writes the comparison cases (cases.json) for compare.sh: one patch each,
with the notes and controller events that exercise it. Times in samples at
44.1 kHz. See examples/wavetable_reference.rs for the format."""

import json
import sys

SR = 44100


def s(sec):
    return int(round(sec * SR))


def chords():
    """Two overlapping chords, a high run (upper mip levels), a low note."""
    notes = []
    for n, v in ((48, 100), (55, 90), (60, 110), (64, 70)):
        notes.append([s(0.0), s(0.9), n, v])
    for i, (n, v) in enumerate(((57, 127), (60, 60), (64, 95), (69, 30))):
        notes.append([s(0.7) + 37 * i, s(0.8), n, v])
    for i, n in enumerate((84, 91, 96, 103, 108)):
        notes.append([s(1.6 + 0.12 * i), s(0.1), n, 100])
    notes.append([s(2.3), s(0.5), 28, 120])
    return notes, 3.2


def mono_line():
    """Overlapping notes (legato), a gap, a repeat, a held note under others."""
    notes = [
        [s(0.0), s(0.45), 48, 100],
        [s(0.4), s(0.45), 55, 80],
        [s(0.8), s(0.30), 60, 120],
        [s(1.3), s(0.20), 60, 90],
        [s(1.6), s(1.20), 43, 100],  # held while the next two come and go
        [s(1.9), s(0.30), 67, 100],
        [s(2.1), s(0.30), 70, 64],
    ]
    return notes, 3.4


def base(**kw):
    inst = {"type": "wavetable"}
    inst.update(kw)
    return inst


cases = []


def case(name, inst, pattern=chords, events=(), seconds=None, repeat=1):
    notes, secs = pattern()
    cases.append({"name": name, "instrument": inst, "notes": notes, "events": list(events),
                  "seconds": seconds or secs, "repeat": repeat})


case("defaults", base())

# Each warp, on a table worth warping, its amount swept by LFO 1.
sweep = [{"source": "lfo1", "dest": "aWarp", "amount": 0.4}]
for warp, table in (("sync", "Basic Shapes"), ("bend", "Sine to Saw"), ("pwm", "Saw to Square"),
                    ("mirror", "FM 1:1"), ("feedback", "Spectral Tilt"), ("fold", "Basic Shapes")):
    case(f"warp_{warp}", base(oscA={"table": table, "warp": warp, "warpAmount": 0.5}, lfo1={"rateHz": 3.0}, mod=sweep))
# FM reads the other osc: B on.
case("warp_fm", base(oscA={"warp": "fm", "warpAmount": 0.6}, oscB={"on": True, "table": "Vowels", "semitones": 7}, mod=sweep))
case("warp_fm_b", base(oscA={"table": "Bell"}, oscB={"on": True, "warp": "fm", "warpAmount": 0.8, "semitones": 12}))

# Each filter type, with resonance, drive, key tracking and the env.
for f in ("lp12", "lp24", "hp12", "hp24", "bp12", "notch"):
    case(f"filter_{f}", base(filter=f, cutoff=900, resonance=0.6, drive=0.3, keyTrack=0.5, envAmount=0.5,
                             oscA={"table": "Saw to Square", "position": 0.2}))
case("filter_drive_full", base(filter="lp24", cutoff=300, resonance=1.0, drive=1.0, envAmount=-0.4))

case("unison", base(oscA={"voices": 7, "detune": 0.5, "blend": 0.3, "width": 0.8, "pan": -0.2, "randomPhase": 0.5, "phase": 0.25},
                    oscB={"on": True, "table": "FM Growl", "voices": 4, "detune": 0.9, "semitones": -12, "cents": 7, "level": 0.5, "pan": 0.4}))
case("unison_16", base(oscA={"voices": 16, "detune": 1.0, "blend": 1.0, "table": "Hiss", "position": 0.5}))

case("mono_legato_glide", base(polyphony=1, legato=True, glide=0.12, filter="lp24", cutoff=1200, envAmount=0.3), mono_line)
case("mono_retrigger", base(polyphony=1, oscA={"table": "Talk Bass"}), mono_line)
case("mono_glide_no_legato", base(polyphony=1, glide=0.3, oscA={"table": "Pulse Width", "position": 0.1}), mono_line)
case("poly_glide", base(glide=0.2), mono_line)

# Every source to some destination; the mod wheel moved by CC 1.
case("mod_matrix", base(
    oscA={"table": "Spectra A"}, oscB={"on": True, "table": "Formant Sweep", "level": 0.5},
    filter="bp12", cutoff=1500, resonance=0.4,
    lfo1={"shape": "sampleHold", "rateHz": 7.0}, lfo2={"shape": "smoothRandom", "rateHz": 3.0, "retrigger": False},
    env3={"attack": 0.2, "decay": 0.5, "sustain": 0.3, "release": 0.4},
    mod=[
        {"source": "env2", "dest": "aPosition", "amount": 0.8},
        {"source": "env3", "dest": "bPitch", "amount": -0.05},
        {"source": "lfo1", "dest": "cutoff", "amount": 0.3},
        {"source": "lfo2", "dest": "pan", "amount": 0.7},
        {"source": "velocity", "dest": "resonance", "amount": 0.5},
        {"source": "note", "dest": "bPosition", "amount": 0.6},
        {"source": "modWheel", "dest": "lfo1Rate", "amount": 1.0},
        {"source": "random", "dest": "amp", "amount": -0.3},
    ]),
    events=[[s(0.2), "cc", 1, 40], [s(0.9), "cc", 1, 127], [s(1.7), "cc", 1, 0]])
case("mod_dests", base(
    subOn=True, noiseOn=True, oscB={"on": True},
    lfo1={"shape": "triangle", "rateHz": 5.0}, lfo2={"shape": "sawDown", "rateHz": 1.5},
    mod=[
        {"source": "lfo1", "dest": "aPitch", "amount": 0.02},
        {"source": "lfo2", "dest": "aLevel", "amount": -0.5},
        {"source": "lfo1", "dest": "aDetune", "amount": 0.5},
        {"source": "lfo2", "dest": "bWarp", "amount": 0.5},
        {"source": "env2", "dest": "bLevel", "amount": 0.5},
        {"source": "lfo1", "dest": "subLevel", "amount": 0.4},
        {"source": "lfo2", "dest": "noiseLevel", "amount": 0.3},
        {"source": "env2", "dest": "lfo2Rate", "amount": 0.5},
    ]))
case("lfo_shapes", base(lfo1={"shape": "square", "rateHz": 6.0}, lfo2={"shape": "sawUp", "rateHz": 2.0},
                        oscA={"table": "Vocoder"},
                        mod=[{"source": "lfo1", "dest": "aPosition", "amount": 0.3},
                             {"source": "lfo2", "dest": "drive", "amount": 0.5}], filter="lp12", cutoff=4000))

case("sub_noise", base(subOn=True, subShape=2, subOctave=-2, subLevel=0.8, noiseOn=True, noiseColour=0.2, noiseLevel=0.4))
case("sub_square_bright_noise", base(subOn=True, subShape=3, subOctave=0, noiseOn=True, noiseColour=0.85, oscA={"on": False}))
case("sub_triangle", base(subOn=True, subShape=1, oscA={"level": 0.2}))

# Sustain pedal: notes let go of under the pedal ring until it lifts.
case("sustain_pedal", base(amp={"release": 0.3}),
     events=[[s(0.1), "cc", 64, 127], [s(1.5), "cc", 64, 0], [s(2.0), "cc", 64, 100], [s(2.6), "cc", 64, 10]])
# Pitch bend, up and down, held through notes.
case("pitch_bend", base(bendRange=7, subOn=True),
     events=[[s(0.2) + 100 * i, "bend", 8192 + 300 * i] for i in range(20)] + [[s(1.0), "bend", 0], [s(1.8), "bend", 16383], [s(2.5), "bend", 8192]])
case("all_notes_off", base(amp={"release": 2.0}), events=[[s(1.2), "cc", 123, 0]])

# Voice stealing: past the polyphony, and past the 24 voice slots.
case("poly_2", base(polyphony=2, amp={"release": 0.5}))
case("steal_slots", base(polyphony=16, amp={"release": 3.0}),
     lambda: ([[s(0.05 * i), s(0.04), 36 + (i * 7) % 60, 100] for i in range(40)], 3.0))

# Every factory table: A and B on two of them, the position swept by Env 2
# from the last frame to the first.
for k in range(32):
    case(f"tables_{2 * k:02d}_{2 * k + 1:02d}",
         base(oscA={"table": 2 * k, "position": 0.0}, oscB={"on": True, "table": 2 * k + 1, "position": 0.0},
              env2={"attack": 0.001, "decay": 0.25, "sustain": 0.0, "release": 0.1},
              mod=[{"source": "env2", "dest": "aPosition", "amount": 1.0}, {"source": "env2", "dest": "bPosition", "amount": 1.0}]),
         lambda: ([[0, s(0.4), 45, 100], [s(0.1), s(0.3), 81, 100], [s(0.45), s(0.2), 100, 100]], 0.8))

# The speed test: eight held notes, 7 + 5 unison voices, the 4-pole filter.
bench = base(oscA={"voices": 7, "detune": 0.4}, oscB={"on": True, "table": "FM Growl", "voices": 5},
             filter="lp24", cutoff=2500, resonance=0.3, envAmount=0.3, subOn=True,
             mod=[{"source": "lfo1", "dest": "aPosition", "amount": 0.3}], amp={"release": 0.3})
cases.append({"name": "bench", "instrument": bench,
              "notes": [[s(2.5 * b), s(2.4), n, 100] for b in range(8) for n in (36, 48, 55, 60, 64, 67, 71, 74)],
              "events": [], "seconds": 20.5, "repeat": 3})

json.dump(cases, open(sys.argv[1] if len(sys.argv) > 1 else "cases.json", "w"), indent=1)
