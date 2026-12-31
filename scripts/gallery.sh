#!/usr/bin/env bash
# Called by scripts/dev.sh gallery. Use an isolated Memory Stick and the
# app's own software-rendered 480 x 272 frames. No firmware or ROMs required.
set -euo pipefail
cd "$(dirname "$0")/.."
dest="${SKIFF_GALLERY_DIR:-$PWD/build/gallery}"
mkdir -p "$dest"
stick="$(mktemp -d "$dest/stick.XXXXXXXX")"
trap 'rm -rf "$stick"' EXIT
docker run --rm --shm-size=256m -v "$stick:/stick" \
  -v "$PWD/build/psp/pbp/skiff_gallery:/gallery:ro" skiff-ppsspp \
  bash -ec 'PPSSPPHeadless --graphics=software --timeout=90 --memstick=/stick \
    --nand="$SKIFF_PPSSPP_NAND" /gallery/EBOOT.PBP' | tee "$dest/gallery.log"
grep -q 'SKIFF GALLERY OK' "$dest/gallery.log"
for frame in "$stick"/skiff-*.rgba; do
  name="$(basename "$frame" .rgba)"
  if [[ ! -f "$frame" ]] || (( $(wc -c <"$frame") != 480 * 272 * 4 )); then
    echo "Missing or incomplete frame $name" >&2
    exit 1
  fi
  ffmpeg -loglevel error -y -f rawvideo -pixel_format rgba -video_size 480x272 \
    -i "$frame" -frames:v 1 -pix_fmt rgb24 "$dest/$name.png"
done
printf 'Frames in %s\n' "$dest"
