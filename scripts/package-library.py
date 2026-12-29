#!/usr/bin/env python3
"""Package Carve DAW's downloadable sound library and (optionally) upload it.

Reads library-server/packs.json. For each pack it writes, under --out:

  v1/packs/<id>/<version>/<id>-<version>.zip   the pack itself
  v1/packs/<id>/<version>/README.txt           its credits and terms, UTF-8

and then the lists the app reads, each pack's category, version, download
size, installed size, URL and SHA-256:

  v2/library.json   every pack: what the app reads from the SFZ Player on
  v1/library.json   the kinds apps from before it know (voicebank, soundfont):
                    they read any other kind as a voicebank, so an SFZ pack
                    there would be a singer that never loads

The zip holds README-Carve.txt at its root and the author's distribution,
unchanged, in one folder beside it. Timestamps and order are fixed, so the
same sources always make the same bytes and the same hash.

  scripts/package-library.py                      # build into build-library/
  scripts/package-library.py --upload             # build, then put into R2
  scripts/package-library.py --upload --only adachi-rei
  scripts/package-library.py --keep-published     # packs with no source here
                                                  # stay as they are published
"""

import argparse
import datetime
import hashlib
import json
import os
import subprocess
import sys
import unicodedata
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PACKS = ROOT / "library-server" / "packs.json"
DEFAULT_BASE_URL = "https://carve-library.hashrock.workers.dev"
BUCKET = "carve-library"
SKIP = {".DS_Store", "__MACOSX", "Thumbs.db", "desktop.ini"}
FIXED_TIME = (2026, 1, 1, 0, 0, 0)
KINDS = ("voicebank", "soundfont", "sfz")
# What apps from before v2 know (and read every other kind as).
V1_KINDS = ("voicebank", "soundfont")
# src/app/SoundLibraryPack.h's LibraryCategory, by name.
CATEGORIES = ("voice", "keys", "guitar", "bass", "drums", "multi", "other")


def decode(data: bytes) -> str:
    if data.startswith(b"\xff\xfe") or data.startswith(b"\xfe\xff"):
        return data.decode("utf-16")
    if data.startswith(b"\xef\xbb\xbf"):
        return data[3:].decode("utf-8")
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return data.decode("cp932", errors="replace")


def collect(source: Path, include):
    roots = [source / name for name in include] if include else [source]
    files = []
    for root in roots:
        if not root.exists():
            sys.exit(f"missing: {root}")
        if root.is_file():
            files.append(root)
            continue
        for path in root.rglob("*"):
            if path.is_file() and not any(part in SKIP for part in path.relative_to(source).parts):
                files.append(path)
    # In the order of the names as the zip spells them (NFC, see write_zip),
    # not as the disk does: a copy unpacked again on a Mac comes back in NFD,
    # where ヴ sorts before ガ, and the same files made a zip with another hash.
    return sorted(files, key=lambda p: unicodedata.normalize("NFC", p.relative_to(source).as_posix()))


def readme_for(pack, source: Path) -> str:
    lines = [
        f"{pack['nameEn']} / {pack['name']}  version {pack['version']}",
        "",
        f"Author:   {pack['author']}",
        f"Official: {pack['homepage']}",
    ]
    # Terms the author keeps on the web rather than in the distribution.
    if pack.get("termsUrl"):
        lines.append(f"Terms:    {pack['termsUrl']}")
    lines += [
        "",
        pack["description"],
        "",
        "This copy is redistributed by Carve DAW's sound library",
        # Where the public terms forbid it and the author said yes to Carve
        # alone, the README must not tell others that the terms allow it.
        "(https://github.com/hashrock/carve-daw) "
        + (pack.get("permission") or "as the author's terms allow") + ".",
    ]
    # A lightened copy (make-lite-sfz.py) must not pass for the author's own.
    if pack.get("modified"):
        lines += [
            "The files in the folder beside this one are NOT the author's original",
            "distribution: they are a smaller copy, changed as the README.txt in that",
            "folder says. The original is at the address above.",
        ]
    else:
        lines += [
            "The files in the folder beside this one are the author's distribution,",
            "unmodified. Only system files (.DS_Store, Thumbs.db, desktop.ini) were",
            "left out.",
        ]
    # Files the author's tools leave behind (an editor's project or cache),
    # taken out when the source was prepared.
    if pack.get("omitted"):
        lines.append("Also left out: " + ", ".join(pack["omitted"]) + ".")
    lines += [
        "",
        "Credit:",
        "  " + pack["credit"],
        "",
        "In short (the author's own terms " + ("at the address above" if pack.get("termsUrl") else "below")
        + " are what applies):",
        "  " + pack["licenseSummary"],
        "",
    ]
    for name in pack.get("terms", []):
        text = decode((source / name).read_bytes()).replace("\r\n", "\n").replace("\r", "\n")
        lines += ["=" * 40, name, "=" * 40, "", text.rstrip(), ""]
    return "\n".join(lines) + "\n"


def write_zip(path: Path, pack, source: Path, files, readme: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    folder = pack["folder"]
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        def add(name, data):
            # NFC, as the oto.ini files spell them. A distribution kept on a
            # Mac has its names in NFD (が as か + ゛), which macOS opens under
            # either spelling but Linux and Windows do not: there every
            # recording with a dakuten or handakuten in its name -- a third
            # of a Japanese bank -- could not be found.
            name = unicodedata.normalize("NFC", name)
            info = zipfile.ZipInfo(name, FIXED_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            z.writestr(info, data)

        add("README-Carve.txt", readme.encode("utf-8"))
        for f in files:
            add(f"{folder}/{f.relative_to(source).as_posix()}", f.read_bytes())


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def put(key: str, file: Path, content_type: str, cache: str):
    print(f"  upload {key}")
    subprocess.run(["wrangler", "r2", "object", "put", f"{BUCKET}/{key}", "--remote",
                    "--file", str(file), "--content-type", content_type, "--cache-control", cache],
                   check=True, cwd=ROOT / "library-server")


def published_packs():
    """The packs in the list the apps read now, by id."""
    # Cloudflare refuses urllib's own User-Agent.
    request = urllib.request.Request(f"{DEFAULT_BASE_URL}/v2/library.json",
                                     headers={"User-Agent": "package-library"})
    with urllib.request.urlopen(request, timeout=30) as response:
        return {p["id"]: p for p in json.load(response)["packs"]}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", default=str(ROOT / "build-library"))
    parser.add_argument("--base-url", default=DEFAULT_BASE_URL)
    parser.add_argument("--upload", action="store_true")
    parser.add_argument("--only", action="append", help="pack ids to upload (all are still listed)")
    parser.add_argument("--keep-published", action="store_true",
                        help="list a pack whose source is not on this machine as it is published now")
    args = parser.parse_args()

    # The app drops any pack whose url or readmeUrl is not https, except
    # plain http to this machine for testing (src/app/SoundLibraryPack.h).
    # A list it would show empty is better refused here.
    base = urllib.parse.urlsplit(args.base_url)
    local = base.hostname in ("localhost", "127.0.0.1", "::1")
    if base.scheme != "https" and not (base.scheme == "http" and local):
        sys.exit(f"--base-url must be https (or http://localhost for testing): {args.base_url}")
    if args.upload and base.scheme != "https":
        sys.exit("--upload publishes the list, which must point at https")

    out = Path(args.out)
    spec = json.loads(PACKS.read_text(encoding="utf-8"))
    listed = []
    uploads = []
    published = published_packs() if args.keep_published else {}

    for pack in spec["packs"]:
        # The kinds the app knows (src/app/SoundLibraryPack.cpp); it drops an
        # entry of any other, so a typo would publish a pack nobody sees.
        if pack["kind"] not in KINDS:
            sys.exit(f"{pack['id']}: kind must be one of {', '.join(KINDS)}, not {pack['kind']!r}")
        # The window groups the list by it; an unknown one would land in the
        # kind's default there, not where it was meant to be.
        if pack.get("category") not in CATEGORIES:
            sys.exit(f"{pack['id']}: category must be one of {', '.join(CATEGORIES)}, not {pack.get('category')!r}")
        # A relative one is in the repository: what make-lite-sfz.py built.
        source = ROOT / os.path.expanduser(pack["source"])
        # Its files are in the bucket already, under a path that never changes,
        # so its entry stays true. Only for the version packs.json names: a
        # newer one has to be built.
        if args.keep_published and not source.exists():
            kept = published.get(pack["id"])
            if kept is None or kept["version"] != pack["version"]:
                sys.exit(f"{pack['id']} {pack['version']}: no source at {source}, and that version is not published")
            if args.only and pack["id"] in args.only:
                sys.exit(f"{pack['id']}: asked to upload it, but there is no source at {source}")
            print(f"{pack['id']} {pack['version']}: as published")
            listed.append(kept)
            continue

        files = collect(source, pack.get("include"))
        readme = readme_for(pack, source)
        base = f"v1/packs/{pack['id']}/{pack['version']}"
        zip_key = f"{base}/{pack['id']}-{pack['version']}.zip"
        readme_key = f"{base}/README.txt"
        zip_path, readme_path = out / zip_key, out / readme_key

        print(f"{pack['id']} {pack['version']}: {len(files)} files")
        write_zip(zip_path, pack, source, files, readme)
        readme_path.write_text(readme, encoding="utf-8")

        entry = pack["folder"] + ("/" + pack["entry"] if pack.get("entry") else "")
        listed.append({
            "id": pack["id"],
            "kind": pack["kind"],
            "category": pack["category"],
            "name": pack["name"],
            "nameEn": pack["nameEn"],
            "version": pack["version"],
            "author": pack["author"],
            "homepage": pack["homepage"],
            "description": pack["description"],
            "licenseSummary": pack["licenseSummary"],
            "credit": pack["credit"],
            "entry": entry,
            "url": f"{args.base_url}/{zip_key}",
            "size": zip_path.stat().st_size,
            "sha256": sha256(zip_path),
            "installedSize": sum(f.stat().st_size for f in files) + len(readme.encode("utf-8")),
            "readmeUrl": f"{args.base_url}/{readme_key}",
        })

        if args.upload and (not args.only or pack["id"] in args.only):
            uploads.append((zip_key, zip_path, "application/zip"))
            uploads.append((readme_key, readme_path, "text/plain; charset=utf-8"))

    updated = datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0).isoformat()
    manifests = []
    for version, packs in (("v2", listed), ("v1", [p for p in listed if p["kind"] in V1_KINDS])):
        manifest = {"schema": 1, "updated": updated, "packs": packs}
        path = out / version / "library.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"wrote {path}: {len(packs)} packs")
        manifests.append((f"{version}/library.json", path))

    if args.upload:
        immutable = "public, max-age=31536000, immutable"
        for key, path, content_type in uploads:
            put(key, path, content_type, immutable)
        # Last, so a list never names a file that is not there yet.
        for key, path in manifests:
            put(key, path, "application/json; charset=utf-8", "public, max-age=300")


if __name__ == "__main__":
    main()
