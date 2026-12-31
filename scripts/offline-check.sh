#!/usr/bin/env bash
# Called by scripts/dev.sh offline. Only the emulator stick gets the auto-exit marker.
set -euo pipefail
cd "$(dirname "$0")/.."
dest="$PWD/build/offline"
mkdir -p "$dest"
stick="$(mktemp -d "$dest/stick.XXXXXXXX")"
trap 'rm -rf "$stick"' EXIT
game="$stick/PSP/GAME/SkiffOffline"
mkdir -p "$game"
cp -R build/psp-release/pbp/skiff_offline/art "$game"
touch "$game/automated.txt"
retry_fixture() {
  docker run --rm -v "$stick:/stick" -v "$PWD/tests/hardware:/tests:ro" skiff-host \
    python3 /tests/offline_retry.py "$1"
}
for run in cold warm retry; do
  if [[ $run == retry ]]; then
    retry_fixture interrupt
  fi
  docker run --rm --shm-size=256m -v "$stick:/stick" \
    -v "$PWD/build/psp-release/pbp/skiff_offline:/offline:ro" skiff-ppsspp \
    bash -ec 'PPSSPPHeadless --graphics=software --timeout=240 --memstick=/stick \
      --nand="$SKIFF_PPSSPP_NAND" /offline/EBOOT.PBP' | tee "$dest/$run.log"
  cp "$game/skiff.log" "$dest/$run-app.log"
  grep -q 'SKIFF OFFLINE OK' "$dest/$run.log"
  grep -q 'Interactive Home OK' "$dest/$run.log"
  grep -Eq 'Interactive: .*suspends=0 resumes=0 power_slot=[0-9]+' "$dest/$run.log"
  grep -q 'Teardown OK' "$dest/$run.log"
  grep -Eq '^Cards draw \(us\): shelf=[1-9][0-9]* details=[1-9][0-9]* draws=[1-9][0-9]*/[1-9][0-9]* over33ms=[0-9]+/[0-9]+' "$dest/$run.log"
  # Test UI work separately from emulator presentation and host scheduling.
  awk -F 'update_max_us=' '
    /^(Startup|4\/4 .*): frames=/ {
      if (NF != 2 || $2 + 0 > 33000) { print "Slow UI update:", $0; exit 1 }
      phases++
    }
    # The seven operations include opening Collections, paging and applying
    # a filter. A synchronous log write took 12 ms in the pinned emulator.
    /^Mixed update peaks/ {
      steps = split($0, part, /[[:space:]][a-z]+=/)
      for (i = 2; i <= steps; i++) {
        if (part[i] + 0 <= 0 || part[i] + 0 > 8000) {
          print "Unexpected mixed collection timing:", $0
          exit 1
        }
      }
    }
    /^Interactive: frames=/ { idle = $1; sub(/^.*frames=/, "", idle) }
    /^Interactive: heap_peak/ { sub(/^.*draws=/, ""); reused = $0 + 0 < idle + 0 }
    END { if (phases != 2 || steps != 8 || !reused) exit 1 }
  ' "$dest/$run.log"
  if [[ $run == cold ]]; then
    grep -q 'Install record missing' "$dest/$run.log"
  else
    grep -q 'Install record found' "$dest/$run.log"
    if [[ $run == warm ]]; then
      test "$(grep -c 'offline: SKIFF OFFLINE OK' "$dest/$run-app.log")" -eq 2
    else
      grep -q 'Offline batch recovered' "$dest/$run.log"
      retry_fixture verify
    fi
  fi
  test "$(wc -c <"$game/stick/ISO/Offline 00001.iso")" -eq 262144
  test ! -e "$stick/ISO/Offline 00001.iso"
done
