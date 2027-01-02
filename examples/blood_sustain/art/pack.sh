#!/usr/bin/env bash
# Packs the renders in out/ into ../assets. See scene.py for how to make them.
#   base.jpg, g0..g2.jpg   the panel, and its grille with no, one and two speakers
#   bat.jpg                the standby switch thrown down
#   knobs.png              49 chicken-head knobs, -140 to +140 degrees, 7 x 7
#   knob-shadows.png       their soft shadows, same order, half the resolution
#   mic.png, treadle.png   the microphone and the wah's treadle
#   mic-shadows.png        the microphone's shadow, close to the cloth and far from it
#   led.png                a lit lamp with its glow
set -euo pipefail
cd "$(dirname "$0")"
to=../assets
mkdir -p "$to"
magick out/base.png -quality 88 "$to/base.jpg"
for i in 0 1 2; do magick "out/g$i.png" -quality 86 "$to/g$i.jpg"; done
magick out/bat.png -quality 92 "$to/bat.jpg"
cp out/mic.png out/treadle.png "$to/"

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
# $1/k00.png to k48.png as 7 rows of 7
sheet() {
  for r in 0 1 2 3 4 5 6; do
    row=(); for c in 0 1 2 3 4 5 6; do row+=("$1/k$(printf %02d $((r * 7 + c))).png"); done
    magick "${row[@]}" +append "$tmp/row$r.png"
  done
  magick "$tmp"/row?.png -append -strip "$2"
}
sheet out "$to/knobs.png"
# The mask of a render, with room for the blur around it, blurred and halved. $3 = sigma in render pixels.
shadow() { magick "$1" -alpha extract -bordercolor black -border "$4" -blur "0x$3" -resize 50% "$2"; }
for f in out/k??.png; do shadow "$f" "$tmp/$(basename "$f")" 8 32; done
sheet "$tmp" "$tmp/knobs.png"
shadow out/mic.png "$tmp/near.png" 6 80
shadow out/mic.png "$tmp/far.png" 34 80
magick "$tmp/near.png" "$tmp/far.png" +append "$tmp/mic.png"
# White, with the mask as alpha: the panel tints it.
for n in knob mic; do
  src="$tmp/$n.png"; [ "$n" = knob ] && src="$tmp/knobs.png"
  magick "$src" -colorspace gray \( +clone \) -alpha off -compose copy_opacity -composite \
    -channel RGB -evaluate set 100% +channel -define png:color-type=4 -strip "$to/$n-shadows.png"
done
python3 led.py | magick -size 88x88 -depth 8 rgba:- -strip "$to/led.png"
