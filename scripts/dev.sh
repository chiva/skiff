#!/usr/bin/env bash
# One entry point for every local build and check. Everything runs in containers, so Docker is the
# only prerequisite and results match CI. Run `scripts/dev.sh help` for the command list.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly REPO_ROOT
readonly TOOLCHAIN_IMAGE="skiff-toolchain"
readonly HOST_IMAGE="skiff-host"
readonly PPSSPP_IMAGE="skiff-ppsspp"
# PPSSPP backs the emulated PSP's memory with a file in /dev/shm, more than Docker's default 64 MB
# for a 64 MB model (tests/emulator/run_eboot.sh checks the size). CI passes the same value.
readonly PPSSPP_SHM_SIZE="256m"
# The UI prototype draws a full screen for 10 emulated seconds in the software renderer, which can
# outlast the emulator's default 30 s on a slow host (tests/emulator/run_eboot.sh). CI passes the same
# value in its UI prototype step.
readonly UI_PROTO_TIMEOUT_SECONDS=90
# The app smoke test draws its first screen for 60 frames in the same software renderer, after
# reading its files; CI passes the same value in its app step.
readonly APP_SMOKE_TIMEOUT_SECONDS=90
# The launch check (tests/hardware/launch_check.c): its build folder and the disc images
# launch-disc writes there (tests/hardware/make_launch_disc.py).
readonly LAUNCH_CHECK_DIR="build/psp/pbp/skiff_launch_check"
readonly LAUNCH_DISC_IMAGES=("Skiff Launch Check.iso" "Skiff Launch Check.cso")
readonly COVERAGE_FLOOR=85
# CI runs `test` and `asan` through this script, so this list is the compiler matrix everywhere.
readonly HOST_COMPILERS=(gcc clang)
# The integration RomM (tests/integration/): generated certificates, secrets and seed results.
readonly INTEGRATION_DIR="build/integration"
readonly COMPOSE_FILE="$REPO_ROOT/tests/integration/compose.yaml"
readonly COMPOSE_PROJECT="skiff-romm"
readonly COMPOSE_NETWORK="${COMPOSE_PROJECT}_default"
readonly ROMM_ADMIN_USER="skiff"
# The PSP platform's folder in the RomM container (tests/integration/seed.py, LIBRARY_DIR).
readonly ROMM_PLATFORM_DIR="/romm/library/roms/psp"
# Where RomM keeps the downloads it converted (its CACHE_BASE_PATH, then converts/).
readonly ROMM_CONVERSION_CACHE_DIR="/tmp/romm/cache/converts"
# The fake transport's recorded RomM responses (tests/support/fake_transport.h), and the size of the
# synthetic file seeded while recording them, kept small so the fixture stays small.
readonly FIXTURES_DIR="tests/fixtures/romm"
readonly FIXTURE_PAYLOAD_BYTES=4096
# The sigil cross-check (tests/sigil/check.sh): sigil's source, its driver's build and Skiff's tool.
readonly SIGIL_CHECK_DIR="build/sigil-check"

# The app's build target, and the CA bundle the toolchain image holds in $SKIFF_CA_BUNDLE_DIR
# (docker/ca-bundle/fetch-ca-bundle.sh). PSP builds copy it next to the app's EBOOT: the app reads
# it from its own folder (SKIFF_APP_DEFAULT_CA_FILE), and scripts/memstick.sh and package take it
# from there.
readonly APP_TARGET="skiff"
readonly CA_BUNDLE_NAME="cacert.pem"

# Bind mounts for every container. In a git worktree, .git is a file pointing at the main
# repository's .git directory by absolute host path; mounting that directory read-only at the same
# path lets git (lint.sh's file list) work inside the containers as it does in a normal checkout.
SOURCE_MOUNTS=(-v "$REPO_ROOT":/src)
GIT_COMMON_DIR="$(git -C "$REPO_ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)"
if [[ -n "$GIT_COMMON_DIR" && "$GIT_COMMON_DIR" != "$REPO_ROOT/.git" ]]; then
  SOURCE_MOUNTS+=(-v "$GIT_COMMON_DIR":"$GIT_COMMON_DIR":ro)
fi
readonly SOURCE_MOUNTS

usage() {
  cat <<'EOF'
Usage: scripts/dev.sh <command> [<command>...]

Commands run in the order given and stop at the first failure.

  psp          Build the debug EBOOTs        -> build/psp/pbp/ (the app's with cacert.pem)
  psp-release  Build the release EBOOTs      -> build/psp-release/pbp/
  offline      Build and test the standalone hardware demo with synthetic data in PPSSPP
  ui-hardware  Package optimized Skiff and a separate build with diagnostic logging enabled
  gallery      Build the gallery and capture 480x272 frames in build/gallery (needs ffmpeg)
  snapshots    Refresh the README and guide images with scripts/snapshots.sh
  package      Build release and zip it      -> dist/skiff-<version>.zip (checks its contents)
  test         Host unit tests, gcc and clang  -> build/host-{gcc,clang}/
  asan         Host unit tests under ASan + UBSan, gcc and clang
  coverage     Host unit tests with coverage (fails under 85% line coverage)
  lint         clang-tidy and cppcheck over first-party sources
  sigil-check  Cross-check save units with argosy-sigil (fetched at a pinned commit, built in the
               host image): the same unit and hash from one synthetic memory stick, each
               restoring the other's (tests/sigil/)
  selftest     Run the self-test EBOOT in PPSSPPHeadless (needs `psp` first)
  tls-probe    Run the TLS toolchain probe in PPSSPPHeadless (needs `psp` first)
  kirk-probe   Run the KIRK probe in PPSSPPHeadless, which has no ARK: TLS must refuse to start
               (needs `psp` first; the measurements need a real PSP)
  net-probe    Run the network probe in PPSSPPHeadless, which has no ARK: the network modules must
               load and unload, and TLS must refuse (needs `psp` first; the requests need a PSP)
  ui-proto     Run the UI prototype in PPSSPPHeadless: with no input it renders, checks its fonts
               and exits on its own (needs `psp` first; the dialogs need a real PSP)
  bench        Run the benchmark in PPSSPPHeadless, which has no ARK: TLS must refuse, the CRC-32
               and Memory Stick code runs on small sizes (needs `psp` first; numbers need a PSP)
  resume-probe Run the resume probe in PPSSPPHeadless, which has no ARK: the PSP storage (sceIo)
               the downloads write through must work, and TLS must refuse (needs `psp` first; the
               interruptions need a real PSP)
  jobs-probe   Run the jobs probe in PPSSPPHeadless, which has no ARK: a queued job must fail on
               the worker thread before any network I/O, and the queue file and log must say so
               (needs `psp` first; the downloads and interruptions need a real PSP)
  app-smoke    Run the app's smoke test in PPSSPPHeadless, which has no ARK and no config.ini: the
               app must start, reach the screen asking for the server address, draw it, and tear
               down (needs `psp` first; pairing, browsing and downloads need a real PSP)
  field-seed   Add homebrew to this checkout's disposable romm-lan (once, after launch-lab)
  field-test   Build and verify the isolated online hardware test (after field-seed)
  view-222     Verify the fixed View test at 222 MHz in a separate XMB folder
  view-test    Compare browsing, cancelling and saving View in the isolated PSP timing probe
  launcher-test Build isolated Skiff Launcher Test and run its offline smoke test (needs launch-lab)
  launch-lab   Build and verify the isolated ARK launch probe and four homebrew fixtures
  launch-disc  Pack the launch check as a UMD disc image, .iso and .cso (needs `psp` first); romm-up
               and romm-lan then seed both, for the hardware tier's XMB launch (A1)
  launch-check Boot both launch check images in PPSSPPHeadless: each must read its whole pattern
               file back from the disc (needs `launch-disc` first)
  romm-up      Start a fresh test RomM behind a TLS proxy on 127.0.0.1 (tests/integration/)
  romm-lan     The same, reachable from a PSP on the LAN (IP detected, or set SKIFF_LAN_IP);
               SKIFF_LIBRARY_ROMS=<n> seeds the app's hardware library (A1, tests/integration/seed.py)
  romm-check   Check the running test RomM: TLS, client certificates, token, ranged download
  romm-test    Run the host build's transport and resumable downloads against the running test
               RomM, including Home navigation, mixed installs and save sync
  romm-record  Start a fresh test RomM with a small seeded file, record the fake transport's
               fixtures into tests/fixtures/romm/, and stop it
  romm-down    Stop the test RomM and delete its data
  icons        Render the icon PNGs from the SVG masters in assets/brand/
  clean        Remove build/ and dist/
EOF
}

# Builds an image silently. `docker build --quiet` would also hide a failing step's output, leaving
# only BuildKit's "did not complete successfully" in CI logs, so BuildKit's plain log is kept and
# printed only when the build fails.
build_image() {
  local log
  if ! log="$(docker build --progress=plain "$@" 2>&1 >/dev/null)"; then
    printf '%s\n' "$log" >&2
    return 1
  fi
}

ensure_toolchain_image() {
  # pspdev publishes amd64 images only; Apple Silicon runs them under emulation. The first build
  # compiles mbedtls and curl and takes minutes there; later runs are cached until the Dockerfile
  # changes.
  echo "toolchain image: building if docker/toolchain.Dockerfile changed..." >&2
  build_image --platform linux/amd64 -t "$TOOLCHAIN_IMAGE" \
    -f "$REPO_ROOT/docker/toolchain.Dockerfile" "$REPO_ROOT/docker"
}

# The toolchain command that builds a PSP preset and puts the CA bundle next to the app's EBOOT.
psp_build_command() {
  local preset="$1"
  printf '%s' "cmake --preset $preset >/dev/null && cmake --build --preset $preset && install -m 644 \
    \"\$SKIFF_CA_BUNDLE_DIR/$CA_BUNDLE_NAME\" build/$preset/pbp/$APP_TARGET/$CA_BUNDLE_NAME"
}

run_toolchain() {
  ensure_toolchain_image
  docker run --rm --platform linux/amd64 "${SOURCE_MOUNTS[@]}" -w /src "$TOOLCHAIN_IMAGE" bash -c "$1"
}

# The third argument, when given, is the emulator's timeout in seconds (tests/emulator/run_eboot.sh).
run_emulator() {
  local eboot="$1" name="$2"
  ensure_ppsspp_image
  docker run --rm --shm-size="$PPSSPP_SHM_SIZE" "${SOURCE_MOUNTS[@]}" -w /src "$PPSSPP_IMAGE" \
    tests/emulator/run_eboot.sh "$eboot" \
    "$name" "${@:3}"
}

ensure_host_image() {
  build_image -t "$HOST_IMAGE" -f "$REPO_ROOT/docker/host.Dockerfile" "$REPO_ROOT/docker"
}

ensure_ppsspp_image() {
  build_image -t "$PPSSPP_IMAGE" -f "$REPO_ROOT/docker/ppsspp.Dockerfile" "$REPO_ROOT/docker"
}

run_host() {
  ensure_host_image
  docker run --rm "${SOURCE_MOUNTS[@]}" -w /src "$HOST_IMAGE" bash -c "$1"
}

# The ports are global, so there is one test RomM per Docker host. Its containers record the
# checkout that started it; empty when none is running.
romm_owner() {
  docker ps -a --filter "label=com.docker.compose.project=$COMPOSE_PROJECT" \
    --format '{{.Label "com.docker.compose.project.working_dir"}}' | head -n 1
}

# Refuses to act on a test RomM another checkout (a parallel worktree) started.
require_own_romm() {
  local owner
  owner="$(romm_owner)"
  if [[ -n "$owner" && "$owner" != "$(dirname "$COMPOSE_FILE")" ]]; then
    echo "error: the test RomM running now was started from ${owner%/tests/integration};" \
      "run scripts/dev.sh romm-down there first" >&2
    exit 1
  fi
}

run_host_in_romm_network() {
  if [[ -z "$(romm_owner)" ]]; then
    echo "error: the test RomM is not running; start it with scripts/dev.sh romm-up" >&2
    exit 1
  fi
  require_own_romm
  ensure_host_image
  docker run --rm --network "$COMPOSE_NETWORK" "${SOURCE_MOUNTS[@]}" -w /src "$HOST_IMAGE" bash -c "$1"
}

# SKIFF_REGISTRY_MIRROR (CI sets mirror.gcr.io): the test RomM's Docker Hub images are pulled from
# that mirror instead, same tags and digests, through an override file made from compose.yaml.
# Compose's pulls ignore the daemon's registry-mirrors, and Docker Hub limits anonymous pulls.
readonly MIRROR_OVERRIDE="$INTEGRATION_DIR/compose.mirror.yaml"

compose() {
  local files=(-f "$COMPOSE_FILE")
  local env_file="$REPO_ROOT/$INTEGRATION_DIR/romm.env"
  if [[ -n "${SKIFF_REGISTRY_MIRROR:-}" ]]; then
    # JSON is YAML: each service's image with the mirror in front of its Docker Hub name.
    docker compose -f "$COMPOSE_FILE" --env-file "$env_file" config --format json |
      jq --arg mirror "$SKIFF_REGISTRY_MIRROR" '{services: (.services | map_values(
        select(.image != null) | {image: (.image | if test("^[^/]+[.:][^/]*/") then .
          elif test("/") then "\($mirror)/\(.)" else "\($mirror)/library/\(.)" end)}))}' \
        >"$REPO_ROOT/$MIRROR_OVERRIDE"
    files+=(-f "$REPO_ROOT/$MIRROR_OVERRIDE")
  fi
  docker compose --progress quiet "${files[@]}" --env-file "$env_file" "$@"
}

random_hex() {
  od -An -tx1 -N32 /dev/urandom | tr -d ' \n'
}

# The address a PSP on the same network can reach this machine at.
lan_ip() {
  if [[ -n "${SKIFF_LAN_IP:-}" ]]; then
    echo "$SKIFF_LAN_IP"
    return
  fi
  case "$(uname -s)" in
  Darwin) ipconfig getifaddr "$(route -n get default | awk '/interface:/ {print $2}')" ;;
  *) ip -4 route get 1.1.1.1 | awk '{for (i = 1; i < NF; i++) if ($i == "src") print $(i + 1)}' ;;
  esac
}

# The A1 library (SKIFF_LIBRARY_ROMS, tests/integration/seed.py) includes the launch check's disc
# images when launch-disc has made them: copied into the platform's folder before the seed scans it.
seed_launch_disc() {
  local image found=0
  compose exec -T romm mkdir -p "$ROMM_PLATFORM_DIR"
  for image in "${LAUNCH_DISC_IMAGES[@]}"; do
    if [[ -f "$REPO_ROOT/$LAUNCH_CHECK_DIR/$image" ]]; then
      compose cp "$REPO_ROOT/$LAUNCH_CHECK_DIR/$image" "romm:$ROMM_PLATFORM_DIR/$image"
      found=1
    fi
  done
  if [[ "$found" == 0 ]]; then
    echo "note: no launch check disc images; run scripts/dev.sh psp launch-disc first to seed them" >&2
  fi
}

# romm_up <bind-address> [<lan-ip>]: always a fresh server (empty volumes, new secrets), so every run
# starts from the same state. Plain HTTP is published on the LAN only with SKIFF_LAN_PLAIN_HTTP=1.
romm_up() {
  local bind_address="$1" lan_ip="${2:-}" dir="$REPO_ROOT/$INTEGRATION_DIR" admin_password host
  local plain_bind_address="127.0.0.1" plain_host
  if [[ -n "$lan_ip" && "${SKIFF_LAN_PLAIN_HTTP:-0}" == 1 ]]; then
    plain_bind_address="$bind_address"
  fi
  require_own_romm
  mkdir -p "$dir"
  # As the invoking user, so on a Linux host the keys to copy to a PSP are readable by that user.
  ensure_host_image
  docker run --rm --user "$(id -u):$(id -g)" "${SOURCE_MOUNTS[@]}" -w /src "$HOST_IMAGE" \
    tests/integration/gen-certs.sh "$INTEGRATION_DIR/certs" "$lan_ip"
  admin_password="$(random_hex)"
  (
    umask 077
    printf '%s\n' "ROMM_DB_PASSWORD=$(random_hex)" "ROMM_AUTH_SECRET_KEY=$(random_hex)" \
      "ROMM_BIND_ADDRESS=$bind_address" "ROMM_PLAIN_BIND_ADDRESS=$plain_bind_address" \
      "SKIFF_CERTS_DIR=$dir/certs" \
      "SKIFF_ADMIN_USER=$ROMM_ADMIN_USER" "SKIFF_ADMIN_PASSWORD=$admin_password" >"$dir/romm.env"
  )
  echo "test RomM: starting from empty volumes (about a minute)..." >&2
  compose down --volumes --remove-orphans
  compose up --detach --wait
  if [[ -n "${SKIFF_LIBRARY_ROMS:-}" ]]; then
    seed_launch_disc
  fi
  (
    umask 077
    compose exec -T -e SKIFF_ADMIN_USER="$ROMM_ADMIN_USER" -e SKIFF_ADMIN_PASSWORD="$admin_password" \
      ${SKIFF_PAYLOAD_BYTES:+-e SKIFF_PAYLOAD_BYTES="$SKIFF_PAYLOAD_BYTES"} \
      ${SKIFF_LIBRARY_ROMS:+-e SKIFF_LIBRARY_ROMS="$SKIFF_LIBRARY_ROMS"} \
      ${SKIFF_SAVE_DISC:+-e SKIFF_SAVE_DISC="$SKIFF_SAVE_DISC"} \
      ${SKIFF_FOREIGN_ROM:+-e SKIFF_FOREIGN_ROM="$SKIFF_FOREIGN_ROM"} \
      ${SKIFF_CONVERT_DISCS:+-e SKIFF_CONVERT_DISCS="$SKIFF_CONVERT_DISCS"} \
      romm python3 /seed.py >"$dir/romm.json"
  )
  host="${lan_ip:-localhost}"
  plain_host="localhost"
  if [[ "$plain_bind_address" != 127.0.0.1 ]]; then
    plain_host="$host"
  fi
  cat <<EOF
Test RomM is up (web UI login: $ROMM_ADMIN_USER, password in $INTEGRATION_DIR/romm.env):
  http://$plain_host:8080   plain HTTP, for comparison only
  https://$host:8443  TLS, trusted through $INTEGRATION_DIR/certs/ca.crt
  https://$host:8444  TLS + client certificate ($INTEGRATION_DIR/certs/client-{ecdsa,rsa}.{crt,key})
Seeded file, its hashes and an API token: $INTEGRATION_DIR/romm.json
EOF
}

# Adds the discs RomM converts on download to a seeded server (tests/integration/seed.py), into
# romm-convert.json: romm-record records the other fixtures without them first.
seed_convert_discs() {
  local dir="$REPO_ROOT/$INTEGRATION_DIR" admin_password
  admin_password="$(sed -n 's/^SKIFF_ADMIN_PASSWORD=//p' "$dir/romm.env")"
  (
    umask 077
    compose exec -T -e SKIFF_ADMIN_USER="$ROMM_ADMIN_USER" -e SKIFF_ADMIN_PASSWORD="$admin_password" \
      romm python3 /seed.py convert-discs >"$dir/romm-convert.json"
  )
}

# Both integration suites expect HTTP 202 on the first request for a slow conversion.
# Drop previous conversions on this checkout's disposable server before each suite.
clear_conversion_cache() {
  require_own_romm
  compose exec -T romm rm -rf "$ROMM_CONVERSION_CACHE_DIR"
}

# By project name, so it works even when build/integration/ is gone.
romm_down() {
  require_own_romm
  docker compose --progress quiet -p "$COMPOSE_PROJECT" down --volumes --remove-orphans
}

host_tests() {
  local preset="$1" compiler
  for compiler in "${HOST_COMPILERS[@]}"; do
    run_host "scripts/host-tests.sh $preset $compiler"
  done
}

run_command() {
  local cmd="$1"
  case "$cmd" in
  psp | psp-release)
    run_toolchain "$(psp_build_command "$cmd")"
    ;;
  snapshots)
    "$REPO_ROOT/scripts/snapshots.sh"
    ;;
  gallery)
    run_toolchain "cmake --preset psp >/dev/null && cmake --build --preset psp --target skiff_gallery"
    ensure_ppsspp_image
    "$REPO_ROOT/scripts/gallery.sh"
    ;;
  offline)
    run_toolchain "cmake --preset psp-release >/dev/null && cmake --build --preset psp-release --target skiff_offline"
    run_host "python3 tests/hardware/offline_art.py build/psp-release/pbp/skiff_offline/art"
    ensure_ppsspp_image
    "$REPO_ROOT/scripts/offline-check.sh"
    ;;
  ui-hardware)
    local target
    run_toolchain "cmake --preset psp-release >/dev/null \
      && cmake --build --preset psp-release --target skiff skiff_diagnostics \
      && install -m 644 \"\$SKIFF_CA_BUNDLE_DIR/$CA_BUNDLE_NAME\" build/psp-release/pbp/skiff/$CA_BUNDLE_NAME \
      && scripts/collect-licenses.sh build/psp-release/licenses >/dev/null"
    for target in skiff skiff_diagnostics; do
      "$REPO_ROOT/scripts/package.sh" "$REPO_ROOT/build/psp-release/pbp/$target/EBOOT.PBP" \
        "$REPO_ROOT/build/psp-release/pbp/skiff/$CA_BUNDLE_NAME" \
        "$REPO_ROOT/build/psp-release/licenses/third-party-licenses"
    done
    ;;
  package)
    run_toolchain "$(psp_build_command psp-release) \
      && scripts/collect-licenses.sh build/psp-release/licenses >/dev/null"
    "$REPO_ROOT/scripts/package.sh" "$REPO_ROOT/build/psp-release/pbp/$APP_TARGET/EBOOT.PBP" \
      "$REPO_ROOT/build/psp-release/pbp/$APP_TARGET/$CA_BUNDLE_NAME" \
      "$REPO_ROOT/build/psp-release/licenses/third-party-licenses"
    ;;
  test)
    host_tests host
    ;;
  asan)
    host_tests host-asan
    ;;
  coverage)
    run_host "cmake --preset host-coverage >/dev/null && cmake --build --preset host-coverage \
      && ctest --preset host-coverage"
    run_host "gcovr build/host-coverage --root . --filter src/ --exclude src/platform/ --fail-under-line $COVERAGE_FLOOR \
      --print-summary --txt --xml build/host-coverage/coverage.xml"
    ;;
  lint)
    run_host "cmake --preset host >/dev/null && scripts/lint.sh build/host"
    ;;
  sigil-check)
    run_host "cmake --preset host -B $SIGIL_CHECK_DIR/skiff >/dev/null \
      && cmake --build $SIGIL_CHECK_DIR/skiff --target skiff_unit_tool >/dev/null \
      && tests/sigil/fetch-sigil.sh $SIGIL_CHECK_DIR \
      && cmake -S tests/sigil -B $SIGIL_CHECK_DIR/driver \
        -DSIGIL_SOURCE_DIR=/src/$SIGIL_CHECK_DIR/argosy-sigil >/dev/null \
      && cmake --build $SIGIL_CHECK_DIR/driver --target sigil_driver >/dev/null \
      && tests/sigil/check.sh $SIGIL_CHECK_DIR $SIGIL_CHECK_DIR/skiff/tests/skiff_unit_tool \
        $SIGIL_CHECK_DIR/driver/sigil_driver"
    ;;
  selftest)
    run_emulator build/psp/pbp/skiff_selftest/EBOOT.PBP SELFTEST
    ;;
  tls-probe)
    run_emulator build/psp/pbp/skiff_tls_probe/EBOOT.PBP "TLS PROBE"
    ;;
  kirk-probe)
    run_emulator build/psp/pbp/skiff_kirk_probe/EBOOT.PBP "KIRK PROBE NO ARK"
    ;;
  net-probe)
    run_emulator build/psp/pbp/skiff_net_probe/EBOOT.PBP "NET PROBE NO ARK"
    ;;
  ui-proto)
    run_emulator build/psp/pbp/skiff_ui_proto/EBOOT.PBP "UI PROTO HEADLESS" "$UI_PROTO_TIMEOUT_SECONDS"
    ;;
  bench)
    run_emulator build/psp/pbp/skiff_bench/EBOOT.PBP "BENCH NO ARK"
    ;;
  resume-probe)
    run_emulator build/psp/pbp/skiff_resume_probe/EBOOT.PBP "RESUME PROBE NO ARK"
    ;;
  jobs-probe)
    run_emulator build/psp/pbp/skiff_jobs_probe/EBOOT.PBP "JOBS PROBE NO ARK"
    ;;
  app-smoke)
    run_emulator build/psp/pbp/skiff_app_smoke/EBOOT.PBP "APP SMOKE" "$APP_SMOKE_TIMEOUT_SECONDS"
    ;;
  field-seed)
    require_own_romm
    test -n "$(romm_owner)"
    (cd build/lab/card && shasum -a 256 -c ../verified.sha256)
    mkdir -p build/field
    compose exec -T romm mkdir -p /tmp/skiff-field
    local kind ext
    for kind in ISO CSO ZSO; do
      ext="$(echo "$kind" | tr '[:upper:]' '[:lower:]')"
      compose cp "build/lab/card/ISO/SkiffLab$kind.$ext" "romm:/tmp/skiff-field/$ext"
    done
    compose cp build/lab/card/PSP/GAME/SkiffLabPS1/EBOOT.PBP romm:/tmp/skiff-field/pbp
    compose exec -T -e SKIFF_ADMIN_USER="$ROMM_ADMIN_USER" \
      -e SKIFF_ADMIN_PASSWORD="$(sed -n 's/^SKIFF_ADMIN_PASSWORD=//p' "$INTEGRATION_DIR/romm.env")" \
      romm python3 - <tests/hardware/field/seed.py >build/field/seed.json
    shasum -a 256 build/integration/certs/{ca.crt,server.san} build/integration/romm.env \
      build/lab/verified.sha256 build/field/seed.json \
      >build/field/session.sha256
    ;;
  field-test)
    local suite=build/field pbp=build/psp-release/pbp
    shasum -a 256 -c "$suite/session.sha256"
    (cd build/lab/card && shasum -a 256 -c ../verified.sha256)
    run_host "python3 tests/hardware/field/stage.py"
    run_toolchain "cmake --preset psp-release >/dev/null \
      && cmake --build --preset psp-release --target skiff_field_test skiff_field_smoke"
    mkdir -p "$suite/results"
    cp "$pbp/skiff_field_test/EBOOT.PBP" "$suite/card/PSP/GAME/SkiffField/"
    ensure_ppsspp_image
    docker run --rm --shm-size="$PPSSPP_SHM_SIZE" -v "$REPO_ROOT/$suite/card:/fixtures:ro" \
      -v "$REPO_ROOT/$suite/restore.zip:/restore.zip:ro" \
      -v "$REPO_ROOT/$pbp/skiff_field_smoke:/probe:ro" -v "$REPO_ROOT/$suite/results:/results" \
      "$PPSSPP_IMAGE" bash -ec '
        cp -R /fixtures /tmp/card
        save=SkiffField/PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN
        mv /tmp/card/$save /tmp/original.bin
        rmdir /tmp/card/${save%/*}
        cp /restore.zip /tmp/card/PSP/GAME/SkiffField/restore.zip
        PPSSPPHeadless --graphics=software --timeout=90 --memstick=/tmp/card \
          --nand="$SKIFF_PPSSPP_NAND" /probe/EBOOT.PBP
        cmp /tmp/original.bin /tmp/card/$save
        test ! -e /tmp/card/${save%/*}/._DATA.BIN
        test ! -e /tmp/card/${save%/*}/._DA
        capture=/tmp/card/PSP/GAME/SkiffField/warning.rgba
        test "$(wc -c <"$capture")" -eq $((480 * 24 * 4 * 3))
        for band in 0 1 2; do
          dd if="$capture" of="/tmp/band-$band" bs=46080 skip="$band" count=1 status=none
        done
        cmp /tmp/band-0 /tmp/band-1
        cmp /tmp/band-1 /tmp/band-2
        cp "$capture" /results/' | tee "$suite/smoke.log"
    grep -qx "SKIFF FIELD SMOKE OK" "$suite/smoke.log"
    (cd "$suite/card" && shasum -a 256 PSP/GAME/SkiffField/{EBOOT.PBP,cacert.pem,config.ini,installed.json} \
      SkiffField/ISO/Field\ {Recovery,Update,Invalid}.iso "SkiffField/ROMS/nes/Field Retro.nes" \
      SkiffField/PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN >../verified.sha256)
    ;;
  view-test | view-222)
    local target=skiff_view_test folder=SkiffViewTiming
    if [[ "$1" == view-222 ]]; then
      target=skiff_view_222
      folder=SkiffView222
    fi
    local probe="build/psp-release/pbp/$target"
    run_toolchain "cmake --preset psp-release >/dev/null \
      && cmake --build --preset psp-release --target $target"
    mkdir -p "$probe/results"
    printf '[ui]\nstart_offline = on\nlibrary_view = cards\n' > "$probe/config.ini"
    ensure_ppsspp_image
    docker run --rm --shm-size="$PPSSPP_SHM_SIZE" -v "$REPO_ROOT/$probe:/probe:ro" \
      -v "$REPO_ROOT/$probe/results:/results" -e TEST_FOLDER="$folder" "$PPSSPP_IMAGE" bash -ec '
        folder="/tmp/card/PSP/GAME/$TEST_FOLDER"
        mkdir -p "$folder"
        cp /probe/config.ini "$folder/"
        PPSSPPHeadless --graphics=software --timeout=90 --memstick=/tmp/card \
          --nand="$SKIFF_PPSSPP_NAND" /probe/EBOOT.PBP
        grep -E "config write:|slow frame:" "$folder/skiff.log"
        grep -qx "library_view = cards" "$folder/config.ini"
        if [[ "$TEST_FOLDER" == SkiffView222 ]]; then
          test "$(wc -c <"$folder/font.rgba")" -eq $((480 * 272 * 4))
          # Compare the body rows with the explicit half-pixel and integer controls.
          for baseline in 20 188 209 257; do
            dd if="$folder/font.rgba" of="/tmp/row-$baseline" bs=1920 \
              skip=$((baseline - 12)) count=15 status=none
          done
          cmp /tmp/row-20 /tmp/row-209
          cmp /tmp/row-20 /tmp/row-257
          if cmp -s /tmp/row-20 /tmp/row-188; then
            echo "Missing font baseline difference" >&2
            exit 1
          fi
          cp "$folder/font.rgba" /results/
        fi' | tee "$probe/verify.log"
    grep -qx "SKIFF VIEW TEST OK" "$probe/verify.log"
    # Includes the completion frames so a delayed synchronous write also fails the test.
    grep -q '^change frames=[0-9][0-9]* slow=0 ' "$probe/verify.log"
    test "$(grep -c 'config write: caller .*result 0' "$probe/verify.log")" -eq 6
    (cd "$probe" && shasum -a 256 EBOOT.PBP config.ini > verified.sha256)
    ;;
  launcher-test)
    local test_dir=build/psp-release/pbp/skiff_launcher_test
    (cd build/lab/card && shasum -a 256 -c ../verified.sha256)
    run_toolchain "cmake --preset psp-release >/dev/null \
      && cmake --build --preset psp-release --target skiff_launcher_test skiff_launcher_smoke"
    run_host "python3 tests/hardware/lab/manifest.py"
    ensure_ppsspp_image
    docker run --rm --shm-size="$PPSSPP_SHM_SIZE" -v "$REPO_ROOT/build/lab/card:/fixtures:ro" \
      -v "$REPO_ROOT/build/psp-release/pbp:/pbp:ro" "$PPSSPP_IMAGE" bash -ec '
        cp -R /fixtures /tmp/card
        cp -R /pbp/skiff_launcher_test /tmp/card/PSP/GAME/SkiffLauncherTest
        PPSSPPHeadless --graphics=software --timeout=90 --memstick=/tmp/card \
          --nand="$SKIFF_PPSSPP_NAND" /pbp/skiff_launcher_smoke/EBOOT.PBP' \
      | tee build/lab/launcher.log
    grep -qx "SKIFF LAUNCHER SMOKE OK" build/lab/launcher.log
    (cd "$test_dir" && shasum -a 256 EBOOT.PBP installed.json config.ini > verified.sha256)
    ;;
  launch-lab)
    run_toolchain "bash tests/hardware/lab/build.sh && cmake --preset psp >/dev/null \
      && cmake --build --preset psp --target skiff_lab_discs"
    run_host "PYTHONPATH=tests/hardware python3 -B tests/hardware/lab/pack.py"
    run_toolchain "cmake --build --preset psp --target skiff_launch_lab"
    local lab=build/lab
    local game="$lab/card/PSP/GAME/SkiffLaunchLab"
    mkdir -p "$game"
    cp build/psp/pbp/skiff_launch_lab/EBOOT.PBP "$game/"
    run_emulator build/psp/pbp/skiff_launch_lab/EBOOT.PBP "LAUNCH LAB NO ARK"
    # Use a private emulated stick. Verify all images from PSP storage without running them.
    docker run --rm --shm-size="$PPSSPP_SHM_SIZE" -v "$REPO_ROOT/$lab/card:/fixtures:ro" \
      "$PPSSPP_IMAGE" bash -ec 'cp -R /fixtures /tmp/card
        cp /tmp/card/PSP/GAME/SkiffLaunchLab/EBOOT.PBP /tmp/EBOOT.PBP
        PPSSPPHeadless --graphics=software --timeout=45 --memstick=/tmp/card \
          --nand="$SKIFF_PPSSPP_NAND" /tmp/EBOOT.PBP' \
      | tee "$lab/verify.log"
    grep -qx "SKIFF LAB FIXTURES OK" "$lab/verify.log"
    grep -qx "SKIFF LAUNCH LAB NO ARK OK" "$lab/verify.log"
    run_emulator "$lab/card/ISO/SkiffLabISO.iso" "LAUNCH CHECK"
    run_emulator "$lab/card/ISO/SkiffLabCSO.cso" "LAUNCH CHECK"
    # Headless 2.0 rejects ZISO. Boot the verified LZ4 round trip.
    run_emulator "$lab/unpacked.iso" "LAUNCH CHECK"
    (cd "$lab/card" && shasum -a 256 ISO/SkiffLabISO.iso ISO/SkiffLabCSO.cso ISO/SkiffLabZSO.zso \
      PSP/GAME/{SkiffLabPS1,SkiffLaunchLab}/EBOOT.PBP > ../verified.sha256)
    ;;
  launch-disc)
    run_host "python3 tests/hardware/make_launch_disc.py $LAUNCH_CHECK_DIR"
    ;;
  launch-check)
    local image
    for image in "${LAUNCH_DISC_IMAGES[@]}"; do
      run_emulator "$LAUNCH_CHECK_DIR/$image" "LAUNCH CHECK"
    done
    ;;
  romm-up)
    romm_up 127.0.0.1
    ;;
  romm-lan)
    local ip
    ip="$(lan_ip)"
    if [[ -z "$ip" ]]; then
      echo "error: no LAN address found; set SKIFF_LAN_IP to this machine's address" >&2
      exit 1
    fi
    romm_up 0.0.0.0 "$ip"
    ;;
  romm-check)
    clear_conversion_cache
    run_host_in_romm_network "tests/integration/check.sh $INTEGRATION_DIR"
    ;;
  romm-test)
    clear_conversion_cache
    run_host_in_romm_network "tests/integration/transport-test.sh $INTEGRATION_DIR"
    ;;
  romm-record)
    # The server exists only for the recording: stop it even when starting or recording fails.
    trap romm_down EXIT
    # Never the A1 library nor the save disc: the fixtures record the two seeded ROMs. The game of
    # another platform is the install fixtures' refused send. The discs RomM converts come after
    # those fixtures, for their own.
    SKIFF_LIBRARY_ROMS="" SKIFF_SAVE_DISC=0 SKIFF_FOREIGN_ROM=1 SKIFF_CONVERT_DISCS=0 \
      SKIFF_PAYLOAD_BYTES="$FIXTURE_PAYLOAD_BYTES" romm_up 127.0.0.1
    run_host_in_romm_network "tests/integration/record-fixtures.sh $INTEGRATION_DIR $FIXTURES_DIR"
    seed_convert_discs
    run_host_in_romm_network \
      "tests/integration/record-conversion-fixtures.sh $INTEGRATION_DIR $FIXTURES_DIR"
    trap - EXIT
    romm_down
    ;;
  romm-down)
    romm_down
    ;;
  icons)
    run_host scripts/render-icons.sh
    ;;
  clean)
    # Stop this checkout's test RomM first: its secrets live in build/.
    if [[ "$(romm_owner)" == "$(dirname "$COMPOSE_FILE")" ]]; then
      romm_down
    fi
    rm -rf "$REPO_ROOT/build" "$REPO_ROOT/dist"
    ;;
  help | -h | --help)
    usage
    ;;
  *)
    usage >&2
    exit 2
    ;;
  esac
}

if [[ $# -eq 0 ]]; then
  usage
  exit 0
fi
for cmd in "$@"; do
  run_command "$cmd"
done
