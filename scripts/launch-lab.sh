#!/usr/bin/env bash
# Host only. Never merge with an existing installation or touch savedata.
set -euo pipefail
if [[ $# != 2 || ! -d "$2/PSP/GAME" ]]; then
  echo "Usage: $0 install|results <Memory Stick root containing PSP/GAME>" >&2
  exit 1
fi
root="$(cd "$2" && pwd -P)"
lab=PSP/GAME/SkiffLaunchLab
ps1=PSP/GAME/SkiffLabPS1
case "$1" in
  results)
    for result in "$root/$lab"/{,ISO/,CSO/,ZSO/}result.txt; do
      if [[ -f "$result" ]]; then
        echo "--- $result"
        cat "$result"
      fi
    done
    exit 0 ;;
  install) ;;
  *) echo "Use install or results" >&2; exit 1 ;;
esac
source_dir="$(cd "$(dirname "$0")/.." && pwd)/build/lab/card"
images=(ISO/SkiffLabISO.iso ISO/SkiffLabCSO.cso ISO/SkiffLabZSO.zso)
files=("${images[@]}" "$ps1/EBOOT.PBP" "$lab/EBOOT.PBP")
for path in PSP PSP/GAME PSP/SAVEDATA ISO; do
  if [[ -L "$root/$path" ]]; then
    echo "Refusing symbolic link $path" >&2
    exit 1
  fi
done
for path in "$lab" "$ps1" "${images[@]}" PSP/SAVEDATA/SLUS98764; do
  if [[ -e "$root/$path" || -L "$root/$path" ]]; then
    echo "Already exists, leaving untouched: $root/$path" >&2
    exit 1
  fi
done
for file in "${files[@]}"; do
  if [[ ! -s "$source_dir/$file" ]]; then
    echo "Missing $file. Run scripts/dev.sh launch-lab first." >&2
    exit 1
  fi
done
# The build records the exact five artifacts only after all emulator checks pass.
(cd "$source_dir" && shasum -a 256 -c ../verified.sha256)
mkdir -p "$root/ISO"
mkdir "$root/$lab" "$root/$ps1"
mkdir "$root/$lab"/{ISO,CSO,ZSO}
set -C
for file in "${files[@]}"; do
  cat "$source_dir/$file" >"$root/$file"
  cmp "$source_dir/$file" "$root/$file"
done
echo "Verified five Launch Lab files. Eject before leaving USB mode."
