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
  strip            opcodes to remove everywhere, <control> included.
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


def parse(path: Path) -> Instrument:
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


def thin(inst: Instrument, spec):
    strip = set(spec.get("strip", []))
    for name in list(inst.control):
        if name in strip:
            del inst.control[name]
    regions = [r for r in inst.regions if not any(matches(r, rule) for rule in spec.get("drop", []))]
    regions = [OrderedDict((k, v) for k, v in r.items() if k not in strip) for r in regions]
    if spec.get("keyStep"):
        regions = thin_keys(regions, spec["keyStep"])
    groups = OrderedDict()
    for r in regions:
        groups.setdefault(group_key(r), []).append(r)
    inst.regions = []
    for members in groups.values():
        inst.regions += thin_group(members, spec)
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


def write_sfz(inst: Instrument, path: Path, root: Path, title: str):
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


def convert(source: Path, dest: Path, spec, trim: bool):
    channels, rate = probe(source)
    rate = spec.get("sampleRate", rate)
    decode = ["ffmpeg", "-v", "error", "-i", str(source),
              "-af", f"aresample={rate}:osf=s16:dither_method=triangular",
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
    if spec.get("maxSeconds"):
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
    inst = thin(parse(source_sfz), spec)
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
        return s, convert(Path(s), dest / sample_name(Path(s), at), spec, samples[s])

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
    write_sfz(inst, dest / f"{item['id']}.sfz", at, f"{item['name']} (light)")
    write_readme(item, dest)
    if (root / "LICENSE").is_file():
        shutil.copyfile(root / "LICENSE", dest / "LICENSE.txt")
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
