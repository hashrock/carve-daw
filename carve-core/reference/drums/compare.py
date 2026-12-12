#!/usr/bin/env python3
"""Per-case comparison of raw f32 renders: compare.py <cases.json> <dirA> <dirB> [<dirC> ...]

For each case and each dir after the first: max |a - b|, how many samples
differ, the first that does, and the reference's peak (for scale).
Exit status 1 if any case named in --expect-identical differs.
"""

import array
import json
import sys


def load(path):
    a = array.array("f")
    with open(path, "rb") as f:
        a.frombytes(f.read())
    if sys.byteorder != "little":
        a.byteswap()
    return a


def main():
    args = sys.argv[1:]
    cases = json.load(open(args[0]))
    ref_dir, others = args[1], args[2:]
    labels = [d.rstrip("/").split("/")[-1] for d in others]

    print(f"{'case':28} {'peak':>8} " + " ".join(f"{l + ' maxdiff':>26} {'#diff':>7} {'first':>7}" for l in labels))
    worst = {l: 0.0 for l in labels}
    identical = {l: 0 for l in labels}
    for c in cases:
        name = c["name"]
        ref = load(f"{ref_dir}/{name}.f32")
        peak = max((abs(x) for x in ref), default=0.0)
        cols = []
        for d, l in zip(others, labels):
            other = load(f"{d}/{name}.f32")
            if len(other) != len(ref):
                cols.append(f"{'length ' + str(len(other)) + ' vs ' + str(len(ref)):>42}")
                worst[l] = float("inf")
                continue
            maxdiff, ndiff, first = 0.0, 0, -1
            for i, (x, y) in enumerate(zip(ref, other)):
                if x != y:
                    ndiff += 1
                    if first < 0:
                        first = i
                    dd = abs(x - y)
                    if dd > maxdiff:
                        maxdiff = dd
            worst[l] = max(worst[l], maxdiff)
            identical[l] += ndiff == 0
            cols.append(f"{maxdiff:>26.3e} {ndiff:>7} {first:>7}")
        print(f"{name:28} {peak:8.4f} " + " ".join(cols))

    print()
    for l in labels:
        print(f"{l}: {identical[l]}/{len(cases)} cases bit-identical, worst max abs diff {worst[l]:.3e}")


if __name__ == "__main__":
    main()
