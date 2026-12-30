#!/bin/bash
# Regenerates docs/*.png and docs/*.gif.  usage: tools/make_media.sh Inter.ttf
set -e
cd "$(dirname "$0")/.."
W=$(mktemp -d); LIB="$W/dev_hdd0/music"; mkdir -p docs "$LIB" "$W/out"
python3 tools/make_demo_library.py "$1" "$LIB"
gcc -O3 -w -o "$W/demo" host/demo.c source/{lib,player,ui,recap,thumbs,lyrics,https,sock,jpg,gfx,impl,font}.c source/bearssl/*.c -Isource/bearssl -lm
(cd "$W" && ./demo dev_hdd0/music out)
for f in "$W"/out/*.raw; do
  ffmpeg -y -v error -f rawvideo -pix_fmt bgr0 -s 1920x1080 -i "$f" -pix_fmt rgb24 -frames:v 1 "docs/$(basename "${f%.raw}").png"
done
for f in "$W"/out/*.vid; do
  n=$(basename "${f%.vid}")
  in=(-f rawvideo -pix_fmt bgr0 -s 1280x720 -r 25 -i "$f")
  ffmpeg -y -v error "${in[@]}" -vf \
    "fps=14.286,scale=720:-1:flags=lanczos,split[a][b];[a]palettegen=max_colors=256:stats_mode=full[p];[b][p]paletteuse=dither=bayer:bayer_scale=4:diff_mode=rectangle" "docs/$n.gif"
  ffmpeg -y -v error "${in[@]}" -c:v libx264 -crf 18 -preset slow -pix_fmt yuv420p -movflags +faststart "docs/$n.mp4"
done
rm -rf "$W"; ls -l docs
