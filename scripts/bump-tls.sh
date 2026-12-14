#!/usr/bin/env bash
# Verifies the archive of a TLS library version bump and pins its SHA256 in
# docker/toolchain/build-tls.sh, then commits that one file. Renovate's "TLS libraries" PRs change
# only *_VERSION, so they fail the image build's checksum check until this runs on their branch.
#
# curl: the archive's detached signature must verify, and the signing key's fingerprint must be
# CURL_SIGNER_FINGERPRINT from build-tls.sh. The key file is downloaded; the fingerprint decides.
# Mbed TLS signs nothing: the archive, the release's sha256sum.txt and the SHA256 in its release
# notes must agree. All three come from the same GitHub release, so this catches a corrupt or
# mismatched upload, not a compromised release (docs/development/toolchain.md).
#
# Runs on the host (no Docker) and needs curl, git, gpg and gpgv. It never pushes. The SKIFF_BUMP_*
# variables point the downloads elsewhere for tests/tooling/bump-tls-test.sh; the trusted
# fingerprint always comes from build-tls.sh.
# Usage: scripts/bump-tls.sh [curl] [mbedtls]   (no argument: both)
set -euo pipefail

# git commands below must act on REPO_ROOT, even when an inherited GIT_DIR or GIT_INDEX_FILE (a git
# hook's environment) names another repository.
while read -r variable; do
  unset "$variable"
done < <(git rev-parse --local-env-vars)

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly REPO_ROOT
readonly BUILD_TLS_RELATIVE="docker/toolchain/build-tls.sh"
readonly BUILD_TLS="$REPO_ROOT/$BUILD_TLS_RELATIVE"
readonly USAGE="usage: scripts/bump-tls.sh [curl] [mbedtls]   (no argument: both)"
readonly EXIT_USAGE=2
readonly ALL_LIBRARIES=(curl mbedtls)
readonly REQUIRED_TOOLS=(curl git gpg gpgv)
readonly DOWNLOAD_RETRIES=3

readonly CURL_DOWNLOAD="${SKIFF_BUMP_CURL_DOWNLOAD:-https://curl.se/download}"
readonly CURL_SIGNER_KEY="${SKIFF_BUMP_CURL_SIGNER_KEY:-https://daniel.haxx.se/mykey.asc}"
readonly MBEDTLS_DOWNLOAD="${SKIFF_BUMP_MBEDTLS_DOWNLOAD:-https://github.com/Mbed-TLS/mbedtls/releases/download}"
readonly MBEDTLS_RELEASE_API="${SKIFF_BUMP_MBEDTLS_RELEASE_API:-https://api.github.com/repos/Mbed-TLS/mbedtls/releases/tags}"

WORK="$(mktemp -d)"
readonly WORK
readonly BUILD_TLS_BACKUP="$WORK/build-tls.sh.orig"

# Set by verify_curl and verify_mbedtls.
VERIFIED_SHA256=""
VERIFIED_DETAIL=""
# True from the first pin until the commit lands: any exit in between puts build-tls.sh back, so a
# failed run never leaves an uncommitted pin that the next run refuses to work over.
RESTORE_BUILD_TLS=false

on_exit() {
  if [[ "$RESTORE_BUILD_TLS" == true ]]; then
    cp -p "$BUILD_TLS_BACKUP" "$BUILD_TLS"
    echo "$BUILD_TLS_RELATIVE restored; nothing was committed" >&2
  fi
  rm -rf "$WORK"
}
trap on_exit EXIT

die() {
  echo "error: $*" >&2
  exit 1
}

usage_error() {
  echo "$USAGE" >&2
  exit "$EXIT_USAGE"
}

fetch() {
  curl --fail --silent --show-error --location --retry "$DOWNLOAD_RETRIES" --proto-redir =https \
    --output "$2" "$1" || die "$1: download failed"
}

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{ print $1 }'
  else
    shasum -a 256 "$1" | awk '{ print $1 }'
  fi
}

# pinned_value <NAME>: the value of the one NAME=... line in build-tls.sh.
pinned_value() {
  local values
  values="$(sed -n -E "s/^$1=([0-9A-Za-z.]+)\$/\\1/p" "$BUILD_TLS")"
  [[ -n "$values" && "$values" != *$'\n'* ]] ||
    die "$BUILD_TLS_RELATIVE: expected exactly one $1= line"
  echo "$values"
}

# pin_sha256 <PREFIX> <sha256>: rewrites PREFIX_SHA256 in build-tls.sh.
pin_sha256() {
  sed -i.bak -E "s/^$1_SHA256=[0-9a-f]{64}\$/$1_SHA256=$2/" "$BUILD_TLS"
  rm -f "$BUILD_TLS.bak"
  grep -qx "$1_SHA256=$2" "$BUILD_TLS" || die "$BUILD_TLS_RELATIVE: could not rewrite $1_SHA256"
}

verify_curl() {
  local version="$1"
  local archive="curl-$version.tar.bz2"
  local fingerprint status signers
  fingerprint="$(pinned_value CURL_SIGNER_FINGERPRINT)"
  fetch "$CURL_DOWNLOAD/$archive" "$WORK/$archive"
  fetch "$CURL_DOWNLOAD/$archive.asc" "$WORK/$archive.asc"
  fetch "$CURL_SIGNER_KEY" "$WORK/curl-signer.asc"

  mkdir -m 700 "$WORK/gnupg"
  gpg --homedir "$WORK/gnupg" --batch --quiet --dearmor --output "$WORK/curl-signer.gpg" \
    "$WORK/curl-signer.asc" 2>"$WORK/gpg.log" || {
    cat "$WORK/gpg.log" >&2
    die "$CURL_SIGNER_KEY: not an OpenPGP key file"
  }
  status="$(gpgv --homedir "$WORK/gnupg" --status-fd 1 --keyring "$WORK/curl-signer.gpg" \
    "$WORK/$archive.asc" "$WORK/$archive" 2>"$WORK/gpgv.log")" || {
    cat "$WORK/gpgv.log" >&2
    die "$archive: the signature does not verify"
  }
  # VALIDSIG's last field is the primary key's fingerprint, whichever subkey signed.
  signers="$(awk '$2 == "VALIDSIG" { print $NF }' <<<"$status")"
  grep -qxF "$fingerprint" <<<"$signers" ||
    die "$archive: signed by ${signers:-no key}, not by $fingerprint"

  VERIFIED_SHA256="$(sha256_of "$WORK/$archive")"
  VERIFIED_DETAIL="curl $version: $archive verified against its detached signature by $fingerprint."
}

verify_mbedtls() {
  local version="$1"
  local tag="mbedtls-$version"
  local archive="$tag.tar.bz2"
  local sum_file="$tag-sha256sum.txt"
  local actual listed noted
  fetch "$MBEDTLS_DOWNLOAD/$tag/$archive" "$WORK/$archive"
  fetch "$MBEDTLS_DOWNLOAD/$tag/$sum_file" "$WORK/$sum_file"
  fetch "$MBEDTLS_RELEASE_API/$tag" "$WORK/$tag.json"

  actual="$(sha256_of "$WORK/$archive")"
  listed="$(awk -v name="$archive" '$2 == name || $2 == "*" name { print $1 }' "$WORK/$sum_file" |
    sort -u)"
  noted="$(grep -oE "[0-9a-f]{64} [ *]${archive//./\\.}" "$WORK/$tag.json" | awk '{ print $1 }' |
    sort -u || true)"
  [[ -n "$listed" && "$listed" != *$'\n'* ]] ||
    die "$sum_file: expected exactly one SHA256 for $archive"
  [[ -n "$noted" && "$noted" != *$'\n'* ]] ||
    die "$tag release notes: expected exactly one SHA256 for $archive"
  [[ "$listed" == "$noted" ]] ||
    die "$archive: $sum_file says $listed, the release notes say $noted"
  [[ "$actual" == "$listed" ]] ||
    die "$archive: downloaded SHA256 $actual, published $listed"

  VERIFIED_SHA256="$actual"
  VERIFIED_DETAIL="Mbed TLS $version: $archive, $sum_file and the release notes agree (Mbed TLS publishes no signatures)."
}

main() {
  local libraries=() prefixes=() checksums=() pinned=() details=()
  local library prefix name version current subject tool index
  if (($# == 0)); then
    libraries=("${ALL_LIBRARIES[@]}")
  fi
  for library in "$@"; do
    case "$library" in
    curl | mbedtls) libraries+=("$library") ;;
    -h | --help)
      echo "$USAGE"
      exit 0
      ;;
    *) usage_error ;;
    esac
  done

  for tool in "${REQUIRED_TOOLS[@]}"; do
    command -v "$tool" >/dev/null 2>&1 || die "$tool is required"
  done
  [[ -f "$BUILD_TLS" ]] || die "$BUILD_TLS_RELATIVE not found"
  # Staged and working-tree edits both count: the path-specific commit below would replace either.
  if ! git -C "$REPO_ROOT" diff --quiet HEAD -- "$BUILD_TLS_RELATIVE" ||
    ! git -C "$REPO_ROOT" diff --cached --quiet -- "$BUILD_TLS_RELATIVE"; then
    die "$BUILD_TLS_RELATIVE has uncommitted changes; commit or discard them first"
  fi

  # Verify every library before touching build-tls.sh.
  for library in "${libraries[@]}"; do
    case "$library" in
    curl) prefix=CURL name=curl ;;
    mbedtls) prefix=MBEDTLS name="Mbed TLS" ;;
    esac
    version="$(pinned_value "${prefix}_VERSION")"
    current="$(pinned_value "${prefix}_SHA256")"
    "verify_$library" "$version"
    if [[ "$current" == "$VERIFIED_SHA256" ]]; then
      echo "$name $version: already pinned"
      continue
    fi
    echo "$name $version: verified $VERIFIED_SHA256"
    prefixes+=("$prefix")
    checksums+=("$VERIFIED_SHA256")
    pinned+=("$name $version")
    details+=("$VERIFIED_DETAIL")
  done

  if ((${#pinned[@]} == 0)); then
    return
  fi
  cp -p "$BUILD_TLS" "$BUILD_TLS_BACKUP"
  RESTORE_BUILD_TLS=true
  for index in "${!prefixes[@]}"; do
    pin_sha256 "${prefixes[$index]}" "${checksums[$index]}"
  done
  if ((${#pinned[@]} == 1)); then
    subject="build(docker): pin ${pinned[0]} archive checksum"
  else
    subject="build(docker): pin ${pinned[0]} and ${pinned[1]} archive checksums"
  fi
  git -C "$REPO_ROOT" commit --quiet -m "$subject" -m "$(printf '%s\n' "${details[@]}")" \
    -- "$BUILD_TLS_RELATIVE"
  RESTORE_BUILD_TLS=false
  echo "Committed \"$subject\". Push the branch; if GitHub shows it behind main, run" \
    "gh pr update-branch <number>."
}

main "$@"
