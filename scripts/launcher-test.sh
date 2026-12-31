#!/usr/bin/env bash
# Host only. Read existing lab files. Never merge, replace or copy game content.
set -euo pipefail
if [[ $# != 2 || ! -d "$2/PSP/GAME" ]]; then
  echo "Usage: $0 install|results <Memory Stick root containing PSP/GAME>" >&2
  exit 1
fi
root="$(cd "$2" && pwd -P)"
dest="$root/PSP/GAME/SkiffLauncherTest"
cd "$(dirname "$0")/.."
for path in PSP PSP/GAME PSP/GAME/SkiffLauncherTest ISO PSP/GAME/SkiffLabPS1 PSP/GAME/SkiffLaunchLab; do
  if [[ -L "$root/$path" ]]; then
    echo "Refusing symbolic link $path" >&2
    exit 1
  fi
done
case "$1" in
  results)
    grep -E 'launch:|frame|heap|suspend|shutdown' "$dest/skiff.log" || true
    scripts/launch-lab.sh results "$root"
    exit 0 ;;
  install) ;;
  *) echo "Use install or results" >&2; exit 1 ;;
esac
test_dir=build/psp-release/pbp/skiff_launcher_test
checks="$PWD/build/lab/verified.sha256"
(cd "$root" && shasum -a 256 -c "$checks")
(cd "$test_dir" && shasum -a 256 -c verified.sha256)
mkdir "$dest"
set -C
for file in EBOOT.PBP installed.json config.ini; do
  cat "$test_dir/$file" >"$dest/$file"
  cmp "$test_dir/$file" "$dest/$file"
done
echo "Verified Skiff Launcher Test. Eject before leaving USB mode."
