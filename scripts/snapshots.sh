#!/usr/bin/env bash
# Build the test EBOOT, run PPSSPP and refresh only the current UI examples.
# The historical baseline and the native emulator window are separate references.
set -euo pipefail
cd "$(dirname "$0")/.."

usage() {
  echo "Usage: scripts/snapshots.sh [--check]"
  echo "Requires Docker and ffmpeg. --check reports missing or changed images without updating docs."
}
case "$*" in
  "") mode=update ;;
  --check) mode=check ;;
  -h|--help) usage; exit 0 ;;
  *) usage >&2; exit 2 ;;
esac
for tool in docker ffmpeg; do
  command -v "$tool" >/dev/null || { echo "Install $tool to regenerate screenshots." >&2; exit 1; }
done

dest=docs/development/home
frames=(
  app-offline app-shortcut app-play app-play-es app-damaged-es app-save-wait-es
  app-welcome app-pair home systems favourites collections menu
  cards list detailed app-options details details-options-es downloads saves app-settings
  app-systems app-handhelds app-library app-menu app-cards-es app-list-es app-detailed-es app-settings-es
)
for layout in classic showcase compact; do
  for scenario in download installed offline long missing es; do
    frames+=("details-$layout-$scenario")
  done
done
# Never publish a stale frame from a previous build or a partial emulator run.
mkdir -p build
work="$(mktemp -d "$PWD/build/snapshots.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
SKIFF_GALLERY_DIR="$work" scripts/dev.sh gallery
for name in "${frames[@]}"; do
  if [[ ! -s "$work/skiff-$name.png" ]]; then
    echo "Missing PPSSPP capture: $name" >&2
    exit 1
  fi
done
generated=("$work"/skiff-*.png)
if (( ${#generated[@]} != ${#frames[@]} )); then
  echo "Unexpected gallery frame. Update the list in scripts/snapshots.sh." >&2
  exit 1
fi

# PNG compression and metadata may differ between versions of ffmpeg.
same_image() {
  [[ -f "$2" ]] || return 1
  cmp -s "$1" "$2" && return 0
  ffmpeg -v error -y -i "$1" -pix_fmt rgb24 -f framehash "$work/new.hash" || exit 1
  ffmpeg -v error -y -i "$2" -pix_fmt rgb24 -f framehash "$work/old.hash" || return 1
  cmp -s "$work/new.hash" "$work/old.hash"
}

changes=0
for name in "${frames[@]}"; do
  src="$work/skiff-$name.png"
  target="$dest/$name.png"
  if same_image "$src" "$target"; then
    continue
  fi
  changes=$((changes + 1))
  if [[ "$mode" == check ]]; then
    echo "Missing or changed: $target" >&2
  else
    mkdir -p "$dest"
    mv "$src" "$target"
    echo "Updated $target"
  fi
done
if [[ "$mode" == check && "$changes" != 0 ]]; then
  echo "Run scripts/snapshots.sh to refresh $changes screenshots." >&2
  exit 1
fi
printf 'Verified %d screenshots, %d updated.\n' "${#frames[@]}" "$changes"
