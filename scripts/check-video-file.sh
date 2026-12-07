#!/usr/bin/env bash
#
# Check a video written by `carve-render --check-video` (tests/VideoExportCheck.cpp)
# with ffprobe and ffmpeg: one video and one audio stream of the expected
# codecs, about two seconds long, of the expected size, and the test card the
# right way up -- red at the top left, blue at the bottom left.
#
# Usage:
#   ./scripts/check-video-file.sh <video> [video codec] [audio codec] [size]
#
# The codecs default to h264 and aac, the size to 1280x720 (720x1280 for the
# -portrait file the check writes beside it). Exits non-zero, saying why, on the
# first thing that is wrong.

set -euo pipefail

FILE="$1"
VIDEO_CODEC="${2:-h264}"
AUDIO_CODEC="${3:-aac}"
SIZE="${4:-1280x720}"

fail() { echo "check-video-file: $*" >&2; exit 1; }

probe() {
    ffprobe -v error -select_streams "$1" -show_entries "$2" -of default=noprint_wrappers=1:nokey=1 "$FILE"
}

[[ -s "$FILE" ]] || fail "$FILE is missing or empty"

video="$(probe v:0 stream=codec_name)"
audio="$(probe a:0 stream=codec_name)"
size="$(probe v:0 stream=width,height | paste -sd x -)"
pix="$(probe v:0 stream=pix_fmt)"
duration="$(ffprobe -v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 "$FILE")"

echo "video=$video audio=$audio size=$size pix_fmt=$pix duration=$duration"

[[ "$video" == "$VIDEO_CODEC" ]] || fail "video codec is '$video', expected $VIDEO_CODEC"
[[ "$audio" == "$AUDIO_CODEC" ]] || fail "audio codec is '$audio', expected $AUDIO_CODEC"
[[ "$size" == "$SIZE" ]] || fail "size is $size, expected $SIZE"
[[ "$pix" == yuv420p* || "$pix" == yuvj420p ]] || fail "pixel format is $pix, expected 4:2:0"
awk -v d="$duration" 'BEGIN { exit !(d > 1.8 && d < 2.3) }' || fail "duration is $duration, expected about 2 s"

# One pixel of the frame at one second, as R G B (a 2x2 crop: 4:2:0 has
# nothing smaller).
pixel() {
    ffmpeg -v error -ss 1 -i "$FILE" -frames:v 1 -vf "crop=2:2:$1:$2" -f rawvideo -pix_fmt rgb24 - \
        | head -c 3 | od -An -tu1 | tr -s ' ' | sed 's/^ //'
}

# Within reach of the colour, allowing for 4:2:0 and limited range.
near() {
    read -r r g b <<< "$1"
    read -r er eg eb <<< "$2"
    awk -v r="$r" -v g="$g" -v b="$b" -v er="$er" -v eg="$eg" -v eb="$eb" \
        'function d(x, y) { return x > y ? x - y : y - x }
         BEGIN { exit !(d(r, er) < 40 && d(g, eg) < 40 && d(b, eb) < 40) }'
}

top="$(pixel 20 20)"
bottom="$(pixel 20 $(( ${SIZE#*x} - 20 )))"
echo "top-left=$top bottom-left=$bottom"

near "$top" "255 0 0" || fail "top left is ($top), expected red: the picture is upside down or its colours swapped"
near "$bottom" "0 0 255" || fail "bottom left is ($bottom), expected blue: the picture is upside down or its colours swapped"

echo "check-video-file: OK"
