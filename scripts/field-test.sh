#!/usr/bin/env bash
# Host only. Never refresh a previous run in place or touch the player's savedata.
set -euo pipefail
if [[ $# != 2 || ! -d "$2/PSP/GAME" ]]; then
  echo "Usage: $0 install|results <Memory Stick root>" >&2
  exit 1
fi
root="$(cd "$2" && pwd -P)"
cd "$(dirname "$0")/.."
app=PSP/GAME/SkiffField
view=PSP/GAME/SkiffView222
data=SkiffField
suite=build/field
probe=build/psp-release/pbp/skiff_view_222
for path in PSP PSP/GAME "$app" "$view" "$data"; do
  if [[ -L "$root/$path" ]]; then
    echo "Refusing symbolic link $path" >&2
    exit 1
  fi
done
case "$1" in
  results)
    if [[ -f "$root/$view/result.txt" ]]; then
      cat "$root/$view/result.txt"
      grep -E 'config write:|slow frame:|stats:' "$root/$view/skiff.log" || true
    fi
    if [[ -f "$root/$app/skiff.log" ]]; then
      grep -E ' (field:|launch:|validation:|stats:|slow frame:|config write:|shutdown:|cover:|queue ROM |suspend:)' \
        "$root/$app/skiff.log" || true
    fi
    python3 tests/hardware/field/results.py "$root"
    exit 0 ;;
  install) ;;
  *) echo "Use install or results" >&2; exit 1 ;;
esac
for path in "$app" "$view" "$data"; do
  if [[ -e "$root/$path" ]]; then
    echo "Refusing existing $path" >&2
    exit 1
  fi
done
shasum -a 256 -c "$suite/session.sha256"
(cd "$suite/card" && shasum -a 256 -c ../verified.sha256)
(cd "$probe" && shasum -a 256 -c verified.sha256)
python3 tests/hardware/field/check.py
mkdir "$root/$app" "$root/$view" "$root/$data"
mkdir -p "$root/$data/ISO" "$root/$data/ROMS/nes" "$root/$data/PSP/SAVEDATA/SKIF00002DATA00"
set -C
for file in "$app"/{config.ini,cacert.pem,installed.json} "$data"/ISO/Field\ {Recovery,Update,Invalid}.iso \
  "$data/ROMS/nes/Field Retro.nes" "$data/PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN"; do
  cat "$suite/card/$file" >"$root/$file"
done
for file in config.ini EBOOT.PBP; do
  cat "$probe/$file" >"$root/$view/$file"
done
cat "$suite/card/$app/EBOOT.PBP" >"$root/$app/EBOOT.PBP"
checks="$PWD/$suite/verified.sha256"
(cd "$root" && shasum -a 256 -c "$checks")
checks="$PWD/$probe/verified.sha256"
(cd "$root/$view" && shasum -a 256 -c "$checks")
echo "Verified Skiff Field Test and Skiff View 222. Eject before leaving USB mode."
