#!/usr/bin/env python3
"""Level-matches the Wavetable factory presets.

Reads the table the preset audition writes (carve-render --audition-presets
<folder> Wavetable), and moves each preset's volume (...) in
src/plugins/presets/WavetablePresets.cpp so its loudest 400 ms lands on its category's
target -- without letting the peak above -1 dBFS. The volume is a plain gain
after the synth, so one pass lands within a fraction of a dB; run the
audition again to check.

    ./build/carve-render_artefacts/Release/carve-render --audition-presets /tmp/wt Wavetable
    python3 scripts/calibrate-wavetable-presets.py /tmp/wt/presets.md
"""
import re
import sys

TARGETS = {"Init": -18.0, "Bass": -16.0, "Lead": -19.0, "Pluck": -22.0,
           "Pad": -20.0, "Keys": -20.0, "FX": -20.0}
PEAK_CEILING = -1.0
SOURCE = "src/plugins/presets/WavetablePresets.cpp"


def main(table_path):
    measured = {}
    for line in open(table_path, encoding="utf-8"):
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cells) < 6 or cells[0] != "Wavetable":
            continue
        try:
            measured[cells[2]] = (float(cells[3]), float(cells[4]))
        except ValueError:
            pass

    source = open(SOURCE, encoding="utf-8").read()
    changed = 0

    for name, (peak, rms) in measured.items():
        category = name.split(":")[0]
        target = TARGETS.get(category)
        if target is None:
            continue

        gain_db = min(target - rms, PEAK_CEILING - peak)
        # The preset's add (...) call, up to the next one.
        start = source.find('add ("%s"' % name)
        if start < 0:
            print("not found:", name)
            continue
        end = source.find("add (", start + 5)
        end = len(source) if end < 0 else end
        block = source[start:end]
        m = re.search(r"volume \(([0-9.]+)\)", block)
        if m is None:
            print("no volume:", name)
            continue

        old = float(m.group(1))
        new = min(4.0, round(old * 10 ** (gain_db / 20.0), 3))   # the knob's top, +12 dB
        if abs(gain_db) < 0.3:
            continue

        block = block[:m.start(1)] + ("%g" % new) + block[m.end(1):]
        source = source[:start] + block + source[end:]
        changed += 1
        print("%-28s rms %6.1f peak %6.1f  %+5.1f dB  volume %.3f -> %g" % (name, rms, peak, gain_db, old, new))

    open(SOURCE, "w", encoding="utf-8").write(source)
    print(changed, "preset(s) changed")


if __name__ == "__main__":
    main(sys.argv[1])
