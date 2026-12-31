#!/usr/bin/env bash
# Exercise the installer against an otherwise populated, disposable stick.
set -euo pipefail
cd "$(dirname "$0")/../../.."
card="$(mktemp -d "$PWD/build/field/card-test.XXXXXXXX")"
trap 'rm -rf "$card"' EXIT
mkdir -p "$card/PSP/GAME/Skiff" "$card/PSP/SAVEDATA/SKIF00002DATA00" "$card/ISO"
for path in PSP/GAME/Skiff/config.ini PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN "ISO/Field Update.iso"; do
  echo keep >"$card/$path"
done
for path in SkiffField PSP/GAME/SkiffField PSP/GAME/SkiffView222; do
  ln -s "$card/PSP/GAME/Skiff" "$card/$path"
  if scripts/field-test.sh install "$card"; then exit 1; fi
  unlink "$card/$path"
done
scripts/field-test.sh install "$card"
if scripts/field-test.sh install "$card"; then exit 1; fi
for path in PSP/GAME/Skiff/config.ini PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN "ISO/Field Update.iso"; do
  grep -qx keep "$card/$path"
done
test ! -e "$card/SkiffField/ISO/Field Missing.zso"
test ! -e "$card/PSP/GAME/SkiffField/queue.json"
if grep -Eiq 'token|password|authorization' "$card/PSP/GAME/SkiffField/config.ini"; then exit 1; fi
echo 'SKIFF FIELD INSTALL OK'
