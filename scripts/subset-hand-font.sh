#!/usr/bin/env bash
# Makes website/font/hand.woff2, the handwriting on the landing page's mock:
# Yomogi (SIL OFL) with only kana, ASCII and the kanji in website/i18n.json's
# "n..." notes. Run it when a note gains a kanji.
#
#   pip install fonttools brotli
#   scripts/subset-hand-font.sh
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/website/font
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

base=https://raw.githubusercontent.com/google/fonts/main/ofl/yomogi
mkdir -p "$out"
curl -fsSL -o "$tmp/yomogi.ttf" "$base/Yomogi-Regular.ttf"
curl -fsSL -o "$out/OFL.txt" "$base/OFL.txt"

python3 - "$root/website/i18n.json" > "$tmp/text.txt" <<'PY'
import json, re, sys
copy = json.load(open(sys.argv[1], encoding="utf-8"))
print("".join(v for lang in copy.values() for k, v in lang.items() if re.match(r"n[A-Z]", k)))
PY

pyftsubset "$tmp/yomogi.ttf" --text-file="$tmp/text.txt" \
    --unicodes="U+0020-007E,U+3000-3002,U+300C,U+300D,U+3040-30FF,U+FF01,U+FF1F" \
    --flavor=woff2 --output-file="$out/hand.woff2"
ls -l "$out/hand.woff2"
