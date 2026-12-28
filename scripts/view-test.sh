#!/usr/bin/env bash
# Host only. A dedicated folder with no games or server credentials.
set -euo pipefail
if [[ $# != 2 || ! -d "$2/PSP/GAME" ]]; then
  echo "Usage: $0 install|results <Memory Stick root>" >&2
  exit 1
fi
root="$(cd "$2" && pwd -P)"
dest="$root/PSP/GAME/SkiffViewTiming"
cd "$(dirname "$0")/../build/psp-release/pbp/skiff_view_test"
for folder in "$root/PSP" "$root/PSP/GAME" "$dest"; do
  if [[ -L "$folder" ]]; then
    echo "Refusing symbolic link $folder" >&2
    exit 1
  fi
done
case "$1" in
  results)
    cat "$dest/result.txt"
    grep -E 'config write:|slow frame:|stats:' "$dest/skiff.log"
    exit 0 ;;
  install) ;;
  *) echo "Use install or results" >&2; exit 1 ;;
esac
shasum -a 256 -c verified.sha256
mkdir "$dest"
set -C
for file in EBOOT.PBP config.ini; do
  cat "$file" >"$dest/$file"
  cmp "$file" "$dest/$file"
done
echo "Verified Skiff View Timing. Eject before leaving USB mode."
