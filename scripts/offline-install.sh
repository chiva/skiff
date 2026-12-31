#!/usr/bin/env bash
# Host only. Never merge with existing test data or a live installation.
set -euo pipefail
if [[ $# != 1 || ! -d "$1/PSP/GAME" ]]; then
  echo "Usage: $0 <Memory Stick root containing PSP/GAME>" >&2
  exit 1
fi
src="$(cd "$(dirname "$0")/.." && pwd)/build/psp-release/pbp/skiff_offline"
dest="$1/PSP/GAME/SkiffOffline"
files=(art/{0..11}.png EBOOT.PBP)
for file in "${files[@]}"; do
  if [[ ! -s "$src/$file" ]]; then
    echo "Missing $file. Run scripts/dev.sh offline first." >&2
    exit 1
  fi
done
# Exclusive creation also rejects existing directories on case-insensitive sticks.
mkdir "$dest"
mkdir "$dest/art"
set -C
for file in "${files[@]}"; do
  cat "$src/$file" >"$dest/$file"
  cmp "$src/$file" "$dest/$file"
done
echo "Verified ${#files[@]} files in $dest"
