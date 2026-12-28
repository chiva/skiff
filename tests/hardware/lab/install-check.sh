#!/usr/bin/env bash
# Host-side installer test. Operates only on fresh directories under the worktree.
set -euo pipefail
cd "$(dirname "$0")/../../.."
work="$(mktemp -d "$PWD/build/lab/sticks.XXXXXXXX")"
trap 'rm -rf "$work"' EXIT
card="$work/PSP 64"
mkdir -p "$card/PSP/GAME"/{Skiff,SkiffOffline}
echo keep > "$card/PSP/GAME/Skiff/config.ini"
echo keep > "$card/PSP/GAME/SkiffOffline/result.txt"
scripts/launch-lab.sh install "$card"
if scripts/launch-lab.sh install "$card"; then exit 1; fi
grep -qx keep "$card/PSP/GAME/Skiff/config.ini"
grep -qx keep "$card/PSP/GAME/SkiffOffline/result.txt"
(cd "$card" && shasum -a 256 -c "$work/../verified.sha256")
if [[ -f build/psp-release/pbp/skiff_launcher_test/verified.sha256 ]]; then
  scripts/launcher-test.sh install "$card"
  if scripts/launcher-test.sh install "$card"; then exit 1; fi
  cmp "$card/PSP/GAME/SkiffLauncherTest/installed.json" build/psp-release/pbp/skiff_launcher_test/installed.json
  grep -qx keep "$card/PSP/GAME/Skiff/config.ini"
  grep -qx keep "$card/PSP/GAME/SkiffOffline/result.txt"
  mv "$card/PSP/GAME/SkiffLauncherTest" "$work/first"
  echo changed >> "$card/ISO/SkiffLabISO.iso"
  if scripts/launcher-test.sh install "$card"; then exit 1; fi
  test ! -e "$card/PSP/GAME/SkiffLauncherTest"
fi
for collision in PSP/SAVEDATA/SLUS98764 ISO/SkiffLabCSO.cso PSP/GAME/SkiffLabPS1; do
  card="$(mktemp -d "$work/check.XXXXXXXX")"
  mkdir -p "$card/PSP/GAME" "$card/$(dirname "$collision")"
  echo keep > "$card/$collision"
  if scripts/launch-lab.sh install "$card"; then exit 1; fi
  grep -qx keep "$card/$collision"
  test ! -e "$card/PSP/GAME/SkiffLaunchLab"
  test ! -e "$card/ISO/SkiffLabISO.iso"
done
echo "Launch Lab installer checks passed"
