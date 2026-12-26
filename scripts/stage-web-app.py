#!/usr/bin/env python3
"""Lay out the web version of Carve (web/README.md) as the site serves it.

    python3 scripts/stage-web-app.py website/app

pages.yml runs this for https://hashrock.github.io/carve-daw/app/. It puts
together what web/serve.py serves from several folders on localhost: the page
with its wasm (scripts/web-app.sh --once first), what draws the plugins'
editors, the sample songs, and the English dictionary with its licence.

GitHub Pages lets a browser keep each file for ten minutes, so just after a
deploy a page could run one version's code with another's wasm. Every file is
therefore asked for as name?v=<hash of them all>. A name that is asked for and
is not there stops the deploy.
"""

import hashlib
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PAGE = ROOT / "web/www"
PLAY = ROOT / "carve-core/web/www"
# Of PLAY, only what generator.js reads and what those import: the rest is the
# help pages' own.
PLAY_FILES = ["audio.js", "controls.js", "effects.js", "generators.json", "layout.js", "values.js"]

JS_NAME = re.compile(r'((?:\bfrom |\bimport\(|\bnew Worker\(|\.addModule\(|\bfetch\()")((?:\./)?[\w./-]+\.\w+)(")')
HTML_NAME = re.compile(r'(\b(?:href|src)=")([\w./-]+\.\w+)(")')


def fail(message):
    print("stage-web-app: " + message, file=sys.stderr)
    sys.exit(1)


def main():
    if len(sys.argv) != 2:
        fail("usage: python3 scripts/stage-web-app.py <new folder>")
    out = Path(sys.argv[1])
    if out.exists():
        fail(f"{out} is already there")
    if not (PAGE / "carve_web_app.wasm").is_file():
        fail("no wasm: run scripts/web-app.sh --once")

    shutil.copytree(PAGE, out, ignore=shutil.ignore_patterns(".*"))
    (out / "play").mkdir()
    for name in PLAY_FILES:
        shutil.copy(PLAY / name, out / "play" / name)
    shutil.copytree(ROOT / "assets/songs", out / "songs", ignore=shutil.ignore_patterns(".*"))
    for name in ("en-dict.txt", "en-dict.LICENSE.txt"):
        shutil.copy(ROOT / "assets/voice" / name, out / name)
    shutil.copy(ROOT / "website/img/favicon.png", out / "icon.png")

    files = sorted(p for p in out.rglob("*") if p.is_file())
    digest = hashlib.sha256()
    for path in files:
        digest.update(path.relative_to(out).as_posix().encode() + b"\0" + path.read_bytes())
    version = digest.hexdigest()[:10]

    for path in files:
        pattern = {".js": JS_NAME, ".html": HTML_NAME}.get(path.suffix)
        if pattern is None:
            continue

        def stamp(match):
            name = match.group(2)
            # An import is found from its own file, all else from the page. The
            # workers and the worklet, beside the page, fetch nothing.
            base = path.parent if name.startswith("./") else out
            if not (base / name).is_file():
                fail(f"{path.relative_to(out)} asks for {name}, which is not published")
            return f"{match.group(1)}{name}?v={version}{match.group(3)}"

        path.write_text(pattern.sub(stamp, path.read_text(encoding="utf-8")), encoding="utf-8")

    samples = re.findall(r'\["([\w-]+\.carve)"', (out / "app.js").read_text(encoding="utf-8"))
    if not samples:
        fail("no sample songs found in app.js (SAMPLES)")
    for song in samples:
        if not (out / "songs" / song).is_file():
            fail(f"the sample {song} is not in assets/songs")
    size = sum(p.stat().st_size for p in files)
    print(f"{out}: {len(files)} files, {size / 1e6:.1f} MB, version {version}")


if __name__ == "__main__":
    main()
