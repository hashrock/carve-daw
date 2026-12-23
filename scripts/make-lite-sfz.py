#!/usr/bin/env python3
"""Make the light SFZ instruments Carve DAW downloads from their full CC0 sources.

Reads library-server/sfz-lite.json. For each instrument there it reads one SFZ
mapping from the author's distribution (unpacked, unchanged), thins its regions
and writes, under --out:

  <id>/<id>.sfz          one flat mapping: <control>, <curve>s, <group>s, <region>s
  <id>/samples/...       every sample the mapping still plays, 16-bit FLAC
  <id>/README.txt        where it came from and what was taken out
  <id>/LICENSE.txt       the author's LICENSE, when there is one

What thinning keeps, per instrument (all optional):

  velocityLayers   at most this many velocity layers in each group of regions
                   that differ only in velocity and round robin. The softest
                   and the loudest layer always stay; the ones kept take over
                   the velocity range of the ones dropped.
  roundRobins      at most this many round robins per layer (seq_position or
                   lorand/hirand), renumbered so they still cover 0..1.
  layersAsRoundRobins
                   for drum maps that have many velocity layers and no round
                   robins: split the layers into velocityLayers buckets and play
                   roundRobins of each bucket's layers at random, so repeated
                   hits at one velocity still differ.
  keyStep          drop pitched sample zones (lokey < hikey) whose
                   pitch_keycenter is closer than this many semitones to the
                   last one kept, and widen the nearest kept zone over them.
                   3 = minor thirds.
  drop             regions to leave out: a list of {"opcode": name} (the region
                   has it) or {"opcode": name, "value": v} (it has it with v).
  strip            opcodes to remove everywhere, <control> included. A name may
                   hold * (lfo*): what the player here does not read, and so
                   would only be listed as ignored.
  fix              {"107": 0}: controllers held at one value. Regions that do not
                   sound at it are left out, and the conditions on it (loccN,
                   hiccN) with its label come off the rest. What it moved is
                   written as the value it moved it to. With this key, curves and
                   labels nothing kept uses any more are left out too.
  rebase           true: every opcode a controller still moves is written as the
                   value it has with the controller where the instrument starts
                   it, and the controller as the way from there. A player that
                   reads no modulation (Carve DAW 1.2.0) then plays the
                   instrument as it starts, not at the modulation's zero.
  articulations    more mappings to play from one instrument, by keyswitch:
                   [{"label": .., "key": .., "sfz": ..}, ..]; the first is the
                   default and has no "sfz", being the instrument's own.
  silence          true: sample=*silence, which mutes a group (a closed hi-hat the
                   open one) in players that know it, as a short silent file.
  loops            true: the loop a WAV keeps in itself is written into the mapping
                   (the FLAC would lose it), and looped samples are never cut.
  bakeFilter       true: a fixed two-pole high-pass on a region (fil_type=hpf_2p)
                   applied to its samples.
  crossfade        true: a crossfade over the whole of a controller
                   (xfin_hiccN=127, xfout_loccN=0) written as the same
                   equal-power amplitude_onccN, which the player here reads.
  defaultPath      in place of the mapping's default_path (one that names a
                   variable only the author's player sets).
  bakeVolume       true: each region's volume put into its sample instead, as far
                   as the sample has room for it: for samples recorded so low
                   that 16 bits, or trimDb, would take part of them.
  copy             {"their/file": "NAME.txt"}: more of the author's papers to keep
                   beside the LICENSE.
  volume           dB added to every region.
  maxSeconds       cut samples longer than this, with a fade.
  trimDb           cut each sample's tail after its last sample louder than
                   this (dBFS), with a fade. Regions with loops are not trimmed.
  sampleRate       resample to this rate (Hz).

  scripts/make-lite-sfz.py                       # all, into build-sfz-lite/
  scripts/make-lite-sfz.py --only emilyguitar
  scripts/make-lite-sfz.py --dry-run             # print what would be kept
  scripts/make-lite-sfz.py --source emilyguitar=~/sfz/karoryfer.emilyguitar

Needs ffmpeg and ffprobe on PATH. Python only, no packages.
"""

import argparse
import array
import concurrent.futures
import fnmatch
import json
import os
import re
import shutil
import subprocess
import sys
from collections import OrderedDict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CONFIG = ROOT / "library-server" / "sfz-lite.json"

VELOCITY = {"lovel", "hivel"}
ROUND_ROBIN = {"lorand", "hirand", "seq_position", "seq_length"}
# Opcodes that belong to one sample rather than to the zone it plays in: two
# velocity layers of one zone may each carry their own, and still be layers of
# one group.
PER_SAMPLE = {"sample", "end", "offset", "tune", "volume", "delay", "pan", "amp_random", "ampeg_release"}
KEY = {"lokey", "hikey", "key", "pitch_keycenter"}
LOOP = {"loop_start", "loop_end", "loopstart", "loopend"}
CONTROL_ONLY = {"default_path", "note_offset", "octave_offset"}
CONTROL_PREFIXES = ("label_cc", "set_cc", "set_hdcc", "label_key")
VELCURVE = re.compile(r"amp_velcurve_(\d+)$")

HEADER = re.compile(r"<(\w+)>")
OPCODE = re.compile(r"(?:(?<=\s)|^)([A-Za-z_][A-Za-z0-9_]*)=")


# --- reading ---------------------------------------------------------------

def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return "\n".join(line.split("//", 1)[0] for line in text.splitlines())


def preprocess(path: Path, base: Path, defines, seen):
    """The text of an SFZ file with #include and #define resolved. Includes
    are relative to the top file's folder, as sfizz and Sforzando read them."""
    if path in seen:
        sys.exit(f"#include cycle at {path}")
    seen = seen | {path}
    out = []
    for raw in strip_comments(path.read_text(encoding="utf-8", errors="replace")).splitlines():
        line = raw
        for name in sorted(defines, key=len, reverse=True):
            line = line.replace(name, defines[name])
        m = re.match(r'\s*#define\s+(\$\w+)\s+(.*?)\s*$', line)
        if m:
            defines[m.group(1)] = m.group(2)
            continue
        m = re.match(r'\s*#include\s+"([^"]+)"', line)
        if m:
            child = base / m.group(1).replace("\\", "/")
            out.append(preprocess(child, base, defines, seen))
            continue
        out.append(line)
    return "\n".join(out)


def tokens(text):
    """(kind, name, value): ("header", "group", None) or ("opcode", "lokey", "36")."""
    for line in text.splitlines():
        parts = HEADER.split(line)
        # HEADER.split gives text, header, text, header, ...
        for i, part in enumerate(parts):
            if i % 2 == 1:
                yield ("header", part, None)
                continue
            matches = list(OPCODE.finditer(part))
            for j, m in enumerate(matches):
                end = matches[j + 1].start() if j + 1 < len(matches) else len(part)
                yield ("opcode", m.group(1), part[m.end():end].strip())


class Instrument:
    def __init__(self):
        self.control = OrderedDict()
        self.curves = []      # list of OrderedDict
        self.regions = []     # list of OrderedDict, every level merged in


def parse(path: Path, default_path=None) -> Instrument:
    text = preprocess(path, path.parent, {}, frozenset())
    inst = Instrument()
    levels = {"global": OrderedDict(), "master": OrderedDict(), "group": OrderedDict()}
    current = None
    kind = None
    for t, name, value in tokens(text):
        if t == "header":
            if kind == "region":
                inst.regions.append(current)
            kind = name
            if name == "control":
                current = inst.control
            elif name == "curve":
                current = OrderedDict()
                inst.curves.append(current)
            elif name == "global":
                levels = {"global": OrderedDict(), "master": OrderedDict(), "group": OrderedDict()}
                current = levels["global"]
            elif name == "master":
                levels["master"] = OrderedDict()
                levels["group"] = OrderedDict()
                current = levels["master"]
            elif name == "group":
                levels["group"] = OrderedDict()
                current = levels["group"]
            elif name == "region":
                current = OrderedDict()
                for level in ("global", "master", "group"):
                    current.update(levels[level])
            else:
                current = OrderedDict()  # <effect>, <midi>, ...: not kept
            continue
        if current is None:
            continue
        current[name] = value
    if kind == "region":
        inst.regions.append(current)
    if default_path is None:
        default_path = inst.control.get("default_path", "")
    for region in inst.regions:
        sample = region.get("sample", "")
        if sample and not sample.startswith("*"):
            region["sample"] = (path.parent / (default_path + sample).replace("\\", "/")).resolve().as_posix()
    return inst


# --- thinning --------------------------------------------------------------

def num(region, name, default):
    try:
        return float(region.get(name, default))
    except ValueError:
        return default


def vel_range(region):
    return (int(num(region, "lovel", 0)), int(num(region, "hivel", 127)))


def rr_order(region):
    return (num(region, "seq_position", 1), num(region, "lorand", 0))


def group_key(region, also_ignore=()):
    ignore = VELOCITY | ROUND_ROBIN | PER_SAMPLE | set(also_ignore)
    return tuple((k, v) for k, v in region.items() if k not in ignore and not VELCURVE.match(k))


def pick(items, count):
    """count items spread evenly over items, keeping the first and the last."""
    n = len(items)
    if count >= n:
        return list(items)
    if count <= 1:
        return [items[-1]]
    return [items[round(i * (n - 1) / (count - 1))] for i in range(count)]


def set_velocity(region, lo, hi):
    old_hi = vel_range(region)[1]
    region.pop("lovel", None)
    region.pop("hivel", None)
    if lo > 0:
        region["lovel"] = str(lo)
    if hi < 127:
        region["hivel"] = str(hi)
    # Karoryfer's maps put amp_velcurve_<hivel>=1 on each layer so the layer
    # reaches full level at its top; move that point with the top.
    for k in list(region):
        m = VELCURVE.match(k)
        if m and int(m.group(1)) == old_hi and old_hi != hi:
            value = region.pop(k)
            region[f"amp_velcurve_{hi}"] = value


def set_round_robin(region, index, count, use_seq):
    for k in ROUND_ROBIN:
        region.pop(k, None)
    if count <= 1:
        return
    if use_seq:
        region["seq_length"] = str(count)
        if index > 0:
            region["seq_position"] = str(index + 1)
    else:
        if index > 0:
            region["lorand"] = f"{index / count:.3f}"
        if index < count - 1:
            region["hirand"] = f"{(index + 1) / count:.3f}"


def thin_group(regions, spec):
    layers = OrderedDict()
    for r in sorted(regions, key=lambda r: vel_range(r)):
        layers.setdefault(vel_range(r), []).append(r)
    ranges = sorted(layers)
    max_layers = spec.get("velocityLayers")
    max_rr = spec.get("roundRobins")
    use_seq = any("seq_position" in r or "seq_length" in r for r in regions)
    lo_all = ranges[0][0]
    hi_all = max(hi for _, hi in ranges)
    kept = []

    single = all(len(layers[v]) == 1 for v in ranges)
    if (spec.get("layersAsRoundRobins") and single and max_layers and max_rr
            and len(ranges) > max_layers):
        # Buckets of neighbouring layers; each bucket is one velocity layer
        # and some of its layers are its round robins.
        n = len(ranges)
        bounds = [round(i * n / max_layers) for i in range(max_layers + 1)]
        for b in range(max_layers):
            bucket = ranges[bounds[b]:bounds[b + 1]]
            lo = lo_all if b == 0 else bucket[0][0]
            hi = hi_all if b == max_layers - 1 else bucket[-1][1]
            # The round robins of a bucket are neighbouring layers, so that
            # one velocity does not jump between soft and loud hits; the
            # softest and the loudest layer stay.
            take = min(max_rr, len(bucket))
            if b == 0:
                first = 0
            elif b == max_layers - 1:
                first = len(bucket) - take
            else:
                first = (len(bucket) - take) // 2
            chosen = bucket[first:first + take]
            for i, v in enumerate(chosen):
                r = OrderedDict(layers[v][0])
                set_velocity(r, lo, hi)
                set_round_robin(r, i, len(chosen), False)
                kept.append(r)
        return kept

    chosen = pick(ranges, max_layers) if max_layers else ranges
    for i, v in enumerate(chosen):
        lo = lo_all if i == 0 else chosen[i - 1][1] + 1
        hi = hi_all if i == len(chosen) - 1 else v[1]
        rrs = sorted(layers[v], key=rr_order)
        if max_rr and len(rrs) > max_rr:
            rrs = rrs[:max_rr]
            renumber = True
        else:
            renumber = False
        for j, region in enumerate(rrs):
            r = OrderedDict(region)
            if v != (lo, hi):
                set_velocity(r, lo, hi)
            if renumber:
                set_round_robin(r, j, len(rrs), use_seq)
            kept.append(r)
    return kept


def thin_keys(regions, step):
    """Keep pitched zones at least step semitones apart and widen them over
    the ones dropped. A zone is the regions sharing everything but velocity,
    round robins, samples and key."""
    families = OrderedDict()
    for r in regions:
        lo, hi = num(r, "lokey", -1), num(r, "hikey", -1)
        if "pitch_keycenter" not in r or lo < 0 or hi <= lo:
            families.setdefault(("fixed", id(r)), []).append(r)
            continue
        families.setdefault(("zone", group_key(r, KEY)), []).append(r)
    out = []
    for key, members in families.items():
        if key[0] == "fixed":
            out += members
            continue
        centers = sorted({int(num(r, "pitch_keycenter", 60)) for r in members})
        keep = []
        for c in centers:
            if not keep or c - keep[-1] >= step:
                keep.append(c)
        if len(keep) == len(centers):
            out += members
            continue
        span = {c: [999, -1] for c in keep}
        for r in members:
            c = int(num(r, "pitch_keycenter", 60))
            target = min(keep, key=lambda k: (abs(k - c), k))
            span[target][0] = min(span[target][0], int(num(r, "lokey", c)))
            span[target][1] = max(span[target][1], int(num(r, "hikey", c)))
        for r in members:
            c = int(num(r, "pitch_keycenter", 60))
            if c in span:
                r = OrderedDict(r)
                r["lokey"], r["hikey"] = str(span[c][0]), str(span[c][1])
                out.append(r)
    return out


def matches(region, rule):
    if rule["opcode"] not in region:
        return False
    return "value" not in rule or region[rule["opcode"]] == str(rule["value"])


def fix_controllers(inst: Instrument, fixed):
    """Every region as it is with these controllers at these values, without
    the ones silent there."""
    kept = []
    for region in inst.regions:
        if any(not num(region, f"locc{cc}", 0) <= value <= num(region, f"hicc{cc}", 127)
               for cc, value in fixed.items()):
            continue
        kept.append(OrderedDict((k, v) for k, v in region.items()
                                if not any(k in (f"locc{cc}", f"hicc{cc}") for cc in fixed)))
    inst.regions = kept
    for cc, value in fixed.items():
        inst.control.pop(f"label_cc{cc}", None)
        inst.control.pop(f"set_hdcc{cc}", None)
        inst.control[f"set_cc{cc}"] = str(value)
    for region in inst.regions:
        for m in modulations(region):
            if m.cc in fixed:
                add_to_base(region, m, m.depth * curve_points(inst, m.curve)(fixed[m.cc]))
                m.remove(region)


# What a region's opcode is where it says nothing. The amplitude is multiplied
# by its controllers, every other is added to.
BASE = {"tune": 0, "pitch": 0, "volume": 0, "gain": 0, "amplitude": 100, "pan": 0, "width": 100, "offset": 0, "delay": 0,
        "ampeg_delay": 0, "ampeg_attack": 0, "ampeg_hold": 0, "ampeg_decay": 0, "ampeg_sustain": 100, "ampeg_release": 0}
MODULATION = re.compile(r"(" + "|".join(BASE) + r")_?(?:on)?cc(\d+)$")


class Modulation:
    def __init__(self, region, name, target, cc):
        self.name, self.target, self.cc = name, target, cc
        self.depth = num(region, name, 0)
        self.curve_name = next((k for k in (f"{target}_curvecc{cc}", f"{target}_curve_cc{cc}") if k in region), None)
        self.curve = region.get(self.curve_name, "0")

    def remove(self, region):
        for k in (self.name, self.curve_name, f"{self.target}_smoothcc{self.cc}"):
            region.pop(k, None)


def modulations(region):
    return [Modulation(region, k, m.group(1), m.group(2)) for k in list(region) if (m := MODULATION.match(k))]


def points_of(inst, index):
    """A curve as {controller value: output}, the lines between left out."""
    for curve in inst.curves:
        if curve.get("curve_index") == index:
            points = {int(k[1:]): float(v) for k, v in curve.items() if re.fullmatch(r"v\d+", k)}
            return {0: 0.0, 127: 1.0} | points
    built_in = {"0": {0: 0.0, 127: 1.0}, "1": {0: -1.0, 127: 1.0}, "2": {0: 1.0, 127: 0.0}, "3": {0: 1.0, 127: -1.0}}
    if index not in built_in:
        sys.exit(f"curve {index}: not one made of lines")
    return built_in[index]


def curve_points(inst, index):
    if index == CURVE_POWER_IN:
        return lambda value: (value / 127) ** 0.5
    if index == CURVE_POWER_OUT:
        return lambda value: (1 - value / 127) ** 0.5
    points = points_of(inst, index)

    def at(value):
        xs = sorted(points)
        for a, b in zip(xs, xs[1:]):
            if a <= value <= b:
                return points[a] + (points[b] - points[a]) * (value - a) / (b - a)
        return points[xs[-1]]
    return at


def add_to_base(region, m, amount):
    base = num(region, m.target, BASE[m.target])
    value = base * amount / 100 if m.target == "amplitude" else base + amount
    if m.target == "offset":
        value = round(value)
    region[m.target] = f"{value:.6g}"


def rebase(inst: Instrument):
    shifted = {}
    for region in inst.regions:
        for m in modulations(region):
            start = float(inst.control.get(f"set_cc{m.cc}", 0))
            at_start = curve_points(inst, m.curve)(start)
            if abs(at_start * m.depth) < 1e-9:
                continue  # nothing there to begin with (or, for the amplitude, silence)
            add_to_base(region, m, m.depth * at_start)
            if m.target == "amplitude":
                region[m.name] = f"{100 / at_start:.6g}"
                continue
            if (m.curve, start) not in shifted:
                index = str(max([20] + [int(c["curve_index"]) for c in inst.curves]) + 1)
                points = dict(points_of(inst, m.curve))
                points[round(start)] = at_start
                inst.curves.append(OrderedDict([("curve_index", index)] + [
                    (f"v{x:03d}", f"{y - at_start:.6g}") for x, y in sorted(points.items())]))
                shifted[(m.curve, start)] = index
            region.pop(m.curve_name, None)
            region[f"{m.target}_curvecc{m.cc}"] = shifted[(m.curve, start)]


def add_articulations(inst: Instrument, folder: Path, spec):
    entries = spec["articulations"]
    keys = [int(e["key"]) for e in entries]
    parts = [inst] + [parse(folder / e["sfz"], spec.get("defaultPath")) for e in entries[1:]]
    regions = []
    for entry, part in zip(entries, parts):
        for r in part.regions:
            r.update(sw_lokey=str(min(keys)), sw_hikey=str(max(keys)), sw_default=str(keys[0]),
                     sw_last=str(entry["key"]), sw_label=entry["label"])
            regions.append(r)
        for k, v in part.control.items():
            if inst.control.setdefault(k, v) != v and k != "default_path":
                sys.exit(f"{entry['sfz']}: {k}={v}, but {inst.control[k]} in the other mapping")
        if part is not inst and part.curves != inst.curves:
            sys.exit(f"{entry['sfz']}: other curves than the instrument's own mapping")
    inst.regions = regions


def wav_loop(path: Path):
    """The first loop of a WAV's smpl chunk, (first frame, last frame)."""
    data = path.read_bytes()
    at = 12
    while data[:4] == b"RIFF" and at + 8 <= len(data):
        name, size = data[at:at + 4], int.from_bytes(data[at + 4:at + 8], "little")
        if name == b"smpl" and int.from_bytes(data[at + 36:at + 40], "little") > 0:
            return tuple(int.from_bytes(data[at + o:at + o + 4], "little") for o in (52, 56))
        at += 8 + size + size % 2
    return None


def write_loops_out(inst: Instrument):
    """A loop that only the sample file knows of, which the FLAC would lose.
    One frame early, both ends: the same loop, but not up to the sample's very
    last frame, where Carve DAW 1.2.0 ends the note before it turns back."""
    loops = {}
    for r in inst.regions:
        if r.get("loop_mode") not in ("loop_continuous", "loop_sustain") or "loop_start" in r or r["sample"].startswith("*"):
            continue
        s = r["sample"]
        if s not in loops:
            loops[s] = wav_loop(Path(s))
        if loops[s] is None:
            sys.exit(f"{s}: looped, but it says nowhere where")
        start, end = loops[s]
        early = 1 if start > 0 else 0
        r["loop_start"], r["loop_end"] = str(start - early), str(end - early)


def bake_filters(inst: Instrument):
    """{sample: cutoff} of the high-passes taken off the regions."""
    cutoffs = {}
    for r in inst.regions:
        kind, cutoff = r.pop("fil_type", None), r.pop("cutoff", None)
        if kind not in (None, "hpf_2p"):
            sys.exit(f"fil_type={kind}: only hpf_2p is baked")
        cutoff = float(cutoff) if kind else None
        if not r["sample"].startswith("*") and cutoffs.setdefault(r["sample"], cutoff) != cutoff:
            sys.exit(f"{r['sample']}: played through more than one filter")
    return {s: c for s, c in cutoffs.items() if c}


# The player's built-in curves (SFZ 2): the square root of the way up, and of
# the way down.
CURVE_POWER_IN, CURVE_POWER_OUT = "5", "6"


def crossfades_to_curves(regions):
    for region in regions:
        for k in list(region):
            m = re.fullmatch(r"xf(in_hi|out_lo)cc(\d+)", k)
            if not m:
                continue
            fades_in = m.group(1) == "in_hi"
            if num(region, k, -1) != (127 if fades_in else 0):
                sys.exit(f"{k}={region[k]}: only a crossfade over a whole controller is read")
            del region[k]
            region[f"amplitude_oncc{m.group(2)}"] = "100"
            region[f"amplitude_curvecc{m.group(2)}"] = CURVE_POWER_IN if fades_in else CURVE_POWER_OUT


def drop_unused(inst: Instrument):
    """Leaves out the curves, labels and starting values of controllers that no
    region has a use for."""
    names = {k for r in inst.regions for k in r}
    used = {m.group(1) for k in names if (m := re.search(r"cc(\d+)$", k))}
    for k in list(inst.control):
        m = re.fullmatch(r"(?:label_|set_hd|set_)cc(\d+)", k)
        if m and m.group(1) not in used:
            del inst.control[k]
    curves = {v for r in inst.regions for k, v in r.items() if "_curvecc" in k}
    inst.curves = [c for c in inst.curves if c.get("curve_index") in curves]
    for k in [k for k in inst.control if k.startswith("set_cc") and float(inst.control[k]) == 0]:
        del inst.control[k]


def thin(inst: Instrument, spec):
    names = {k for r in inst.regions for k in r} | set(inst.control) | set(BASE)
    strip = {k for k in names if any(fnmatch.fnmatchcase(k, p) for p in spec.get("strip", []))}
    # Which regions are layers and round robins of one another, before anything
    # that tells two microphones apart (an offset, a condition) is taken off.
    kin = {}
    if spec.get("fix"):
        for r in inst.regions:
            r["_kin"] = str(kin.setdefault(group_key(r, KEY), len(kin)))
        fix_controllers(inst, spec["fix"])
    for name in list(inst.control):
        if name in strip:
            del inst.control[name]
    regions = [r for r in inst.regions if not any(matches(r, rule) for rule in spec.get("drop", []))]
    regions = [OrderedDict((k, v) for k, v in r.items() if k not in strip) for r in regions]
    if spec.get("crossfade"):
        crossfades_to_curves(regions)
    if spec.get("rebase"):
        inst.regions = regions
        rebase(inst)
    if spec.get("volume"):
        for r in regions:
            r["volume"] = f"{num(r, 'volume', 0) + spec['volume']:g}"
    if spec.get("keyStep"):
        regions = thin_keys(regions, spec["keyStep"])
    groups = OrderedDict()
    for r in regions:
        groups.setdefault(group_key(r), []).append(r)
    inst.regions = []
    for members in groups.values():
        inst.regions += thin_group(members, spec)
    for r in inst.regions:
        r.pop("_kin", None)
    if spec.get("fix"):
        drop_unused(inst)
    return inst


# --- writing ---------------------------------------------------------------

def sample_root(inst: Instrument) -> Path:
    """The folder every kept sample is under, so the copy does not repeat the
    source's own Samples/<mic>/ prefix."""
    paths = [r["sample"] for r in inst.regions if not r.get("sample", "*").startswith("*")]
    if len(paths) == 1:
        return Path(paths[0]).parent
    return Path(os.path.commonpath(paths))


def sample_name(source: Path, root: Path) -> str:
    return "samples/" + source.relative_to(root).with_suffix(".flac").as_posix()


SILENCE = "samples/silence.flac"


def write_sfz(inst: Instrument, path: Path, root: Path, title: str, silent=False):
    lines = [f"// {title}", "// Made by scripts/make-lite-sfz.py in Carve DAW. See README.txt.", ""]
    control = OrderedDict((k, v) for k, v in inst.control.items() if k != "default_path")
    if control:
        lines.append("<control>")
        lines += [f"{k}={v}" for k, v in control.items()]
        lines.append("")
    for curve in inst.curves:
        lines.append("<curve>")
        lines += [f"{k}={v}" for k, v in curve.items()]
        lines.append("")
    groups = OrderedDict()
    for r in inst.regions:
        groups.setdefault(group_key(r), []).append(r)
    for members in groups.values():
        # What every region of the group says alike goes on the <group>.
        common = OrderedDict((k, v) for k, v in members[0].items()
                             if k != "sample" and all(m.get(k) == v for m in members))
        lines.append("<group>")
        lines += [f"{k}={v}" for k, v in common.items()]
        for r in members:
            lines.append("<region>")
            for k, v in r.items():
                if k in common:
                    continue
                if k == "sample" and not v.startswith("*"):
                    v = sample_name(Path(v), root)
                elif k == "sample" and silent:
                    v = SILENCE
                lines.append(f"{k}={v}")
        lines.append("")
    path.write_text("\n".join(lines), encoding="utf-8")


# --- audio -----------------------------------------------------------------

def probe(path: Path):
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries",
         "stream=channels,sample_rate", "-of", "json", str(path)],
        check=True, capture_output=True).stdout
    stream = json.loads(out)["streams"][0]
    return int(stream["channels"]), int(stream["sample_rate"])


def last_loud_frame(samples, channels, threshold):
    block = 4096 * channels
    i = len(samples)
    while i > 0:
        start = max(0, i - block)
        chunk = samples[start:i]
        if max(chunk) > threshold or -min(chunk) > threshold:
            for j in range(i - 1, start - 1, -1):
                if abs(samples[j]) > threshold:
                    return j // channels + 1
        i = start
    return 0


def write_silence(dest: Path):
    dest.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", "44100", "-ac", "1", "-i", "-",
                    "-c:a", "flac", str(dest)], input=bytes(2 * 441), check=True)


def headroom(path: Path):
    """How far below full scale the sample's peak is, in dB."""
    log = subprocess.run(["ffmpeg", "-hide_banner", "-nostats", "-i", str(path), "-af", "volumedetect", "-f", "null", "-"],
                         check=True, capture_output=True, text=True).stderr
    return -float(re.search(r"max_volume: (-?[\d.]+) dB", log).group(1))


def bake_volumes(inst: Instrument, jobs):
    """{sample: dB} of the volumes taken off the regions."""
    volumes = {}
    for r in inst.regions:
        if volumes.setdefault(r["sample"], num(r, "volume", 0)) != num(r, "volume", 0):
            sys.exit(f"{r['sample']}: played at more than one volume")
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        rooms = dict(zip(volumes, pool.map(lambda s: headroom(Path(s)), volumes)))
    # Whole tenths, and one of them short of full scale.
    gains = {s: min(v, int(rooms[s] * 10 - 1) / 10) for s, v in volumes.items()}
    for r in inst.regions:
        rest = num(r, "volume", 0) - gains[r["sample"]]
        r.pop("volume", None)
        if abs(rest) > 0.01:
            r["volume"] = f"{rest:g}"
    return gains


def convert(source: Path, dest: Path, spec, trim: bool, high_pass=None, gain=0):
    channels, rate = probe(source)
    rate = spec.get("sampleRate", rate)
    decode = ["ffmpeg", "-v", "error", "-i", str(source),
              "-af", (f"highpass=f={high_pass:g}:p=2," if high_pass else "") + (f"volume={gain}dB," if gain else "")
              + f"aresample={rate}:osf=s16:dither_method=triangular",
              "-f", "s16le", "-acodec", "pcm_s16le", "-"]
    raw = subprocess.run(decode, check=True, capture_output=True).stdout
    samples = array.array("h")
    samples.frombytes(raw)
    if sys.byteorder == "big":
        samples.byteswap()
    frames = len(samples) // channels
    fade = int(rate * spec.get("fadeSeconds", 0.05))
    end = frames
    if trim and "trimDb" in spec:
        threshold = int(32767 * 10 ** (spec["trimDb"] / 20))
        end = min(frames, last_loud_frame(samples, channels, threshold) + fade)
    if spec.get("maxSeconds") and (trim or not spec.get("loops")):
        end = min(end, int(rate * spec["maxSeconds"]))
    end = max(end, 1)
    if end < frames:
        del samples[end * channels:]
        n = min(fade, end)
        for f in range(n):
            gain = (n - f) / n
            base = (end - n + f) * channels
            for c in range(channels):
                samples[base + c] = int(samples[base + c] * gain)
    if sys.byteorder == "big":
        samples.byteswap()
    dest.parent.mkdir(parents=True, exist_ok=True)
    encode = ["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(rate), "-ac", str(channels),
              "-i", "-", "-c:a", "flac", "-compression_level", "8", str(dest)]
    subprocess.run(encode, input=samples.tobytes(), check=True)
    return end


def build(item, root: Path, out: Path, jobs: int, dry_run: bool):
    spec = item["lite"]
    source_sfz = root / item["sfz"]
    inst = parse(source_sfz, spec.get("defaultPath"))
    if spec.get("articulations"):
        add_articulations(inst, source_sfz.parent, spec)
    inst = thin(inst, spec)
    silent = bool(spec.get("silence")) and any(r["sample"] == "*silence" for r in inst.regions)
    for r in inst.regions:
        if silent and r["sample"] == "*silence":
            r["loop_mode"] = "one_shot"
    if spec.get("loops"):
        write_loops_out(inst)
    gains = bake_volumes(inst, jobs) if spec.get("bakeVolume") and not dry_run else {}
    high_passes = bake_filters(inst) if spec.get("bakeFilter") else {}
    samples = OrderedDict()
    for r in inst.regions:
        if r.get("sample", "").startswith("*"):
            continue
        looped = any(k in r for k in LOOP) or r.get("loop_mode") in ("loop_continuous", "loop_sustain")
        samples[r["sample"]] = samples.get(r["sample"], True) and not looped
    missing = [s for s in samples if not Path(s).is_file()]
    if missing:
        sys.exit(f"{item['id']}: {len(missing)} samples missing, e.g. {missing[0]}")
    src_bytes = sum(Path(s).stat().st_size for s in samples)
    print(f"{item['id']}: {len(inst.regions)} regions, {len(samples)} samples "
          f"({src_bytes / 1e6:.1f} MB in the source)")
    if dry_run:
        return 0
    dest = out / item["id"]
    if dest.exists():
        shutil.rmtree(dest)  # a sample dropped since the last run must not stay
    dest.mkdir(parents=True)
    at = sample_root(inst)
    rate = spec.get("sampleRate")

    def one(s):
        return s, convert(Path(s), dest / sample_name(Path(s), at), spec, samples[s], high_passes.get(s), gains.get(s, 0))

    lengths = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for s, frames in pool.map(one, samples):
            lengths[s] = frames
    # end= and offset= count frames: at the new rate, and never past a
    # trimmed sample's new end.
    for r in inst.regions:
        s = r.get("sample")
        if s not in lengths:
            continue
        for k in ("end", "offset"):
            if k in r and rate:
                r[k] = str(int(num(r, k, 0) * rate / probe(Path(s))[1]))
        if "end" in r:
            r["end"] = str(min(int(num(r, "end", 0)), lengths[s] - 1))
    write_sfz(inst, dest / f"{item['id']}.sfz", at, f"{item['name']} (light)", silent)
    if silent:
        write_silence(dest / SILENCE)
    write_readme(item, dest)
    if (root / "LICENSE").is_file():
        shutil.copyfile(root / "LICENSE", dest / "LICENSE.txt")
    for theirs, ours in spec.get("copy", {}).items():
        shutil.copyfile(root / theirs, dest / ours)
    total = sum(p.stat().st_size for p in dest.rglob("*") if p.is_file())
    print(f"{item['id']}: {total / 1e6:.1f} MB written to {dest}")
    return total


def write_readme(item, dest: Path):
    spec = item["lite"]
    lines = [
        f"{item['name']} (light)",
        "",
        f"Author:   {item['author']}",
        f"Official: {item['homepage']}",
        f"License:  {item['license']}",
        "",
        "A smaller copy made for Carve DAW by scripts/make-lite-sfz.py from the",
        f"author's mapping {item['sfz']}. What was changed:",
        "",
    ]
    if spec.get("velocityLayers"):
        lines.append(f"- at most {spec['velocityLayers']} velocity layers")
    if spec.get("roundRobins"):
        lines.append(f"- at most {spec['roundRobins']} round robins")
    if spec.get("keyStep"):
        lines.append(f"- sampled pitches at least {spec['keyStep']} semitones apart")
    if spec.get("drop") or spec.get("strip"):
        lines.append("- " + spec.get("dropNote", "some articulations left out"))
    if spec.get("volume"):
        lines.append(f"- {spec['volume']:+g} dB")
    if spec.get("trimDb") is not None:
        lines.append(f"- silent tails (below {spec['trimDb']} dBFS) cut")
    if spec.get("maxSeconds"):
        lines.append(f"- samples cut to at most {spec['maxSeconds']} seconds")
    if spec.get("sampleRate"):
        lines.append(f"- resampled to {spec['sampleRate']} Hz")
    lines += ["- 16-bit FLAC", "", item.get("credit", ""), ""]
    (dest / "README.txt").write_text("\n".join(lines), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, default=ROOT / "build-sfz-lite")
    parser.add_argument("--only", action="append", help="instrument id; may repeat")
    parser.add_argument("--source", action="append", default=[], metavar="ID=DIR",
                        help="where an instrument's source is unpacked (overrides sfz-lite.json)")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()

    config = json.loads(CONFIG.read_text(encoding="utf-8"))
    sources = dict(s.split("=", 1) for s in args.source)
    total = 0
    for item in config["instruments"]:
        if args.only and item["id"] not in args.only:
            continue
        root = Path(os.path.expanduser(sources.get(item["id"], item["source"]))).resolve()
        if not root.is_dir():
            sys.exit(f"{item['id']}: no source at {root}. Clone {item['repository']} there, "
                     f"or pass --source {item['id']}=DIR.")
        total += build(item, root, args.out, args.jobs, args.dry_run)
    if not args.dry_run:
        print(f"total: {total / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
