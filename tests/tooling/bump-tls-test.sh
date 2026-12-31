#!/usr/bin/env bash
# Tests scripts/bump-tls.sh offline: fake curl and Mbed TLS releases served from file:// URLs, curl
# archives signed by throwaway GPG keys, and each case in a scratch git repository holding a copy of
# the script and a minimal docker/toolchain/build-tls.sh. Run by pre-commit (and so by CI's hygiene
# job) whenever the script, this test or build-tls.sh changes. Needs bash, curl, git, gpg and gpgv.
set -euo pipefail

# Under a git hook (pre-commit runs this test) git exports GIT_DIR, GIT_INDEX_FILE and the like,
# which would point every git command below at the repository being committed to.
while read -r variable; do
  unset "$variable"
done < <(git rev-parse --local-env-vars)

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
readonly REPO_ROOT
readonly BUMP_SCRIPT="$REPO_ROOT/scripts/bump-tls.sh"
readonly BUILD_TLS_RELATIVE="docker/toolchain/build-tls.sh"
readonly CURL_VERSION="8.99.0"
readonly MBEDTLS_VERSION="4.1.99"
readonly STALE_SHA256="0000000000000000000000000000000000000000000000000000000000000000"
readonly ARCHIVE_BYTES=4096
readonly EXIT_USAGE=2

WORK="$(mktemp -d)"
readonly WORK
readonly SITE="$WORK/site"
export GNUPGHOME="$WORK/gnupg"

cleanup() {
  gpgconf --kill all >/dev/null 2>&1 || true
  rm -rf "$WORK"
}
trap cleanup EXIT

mkdir -m 700 "$GNUPGHOME"
mkdir -p "$SITE/curl" "$SITE/mbedtls" "$SITE/api"

# Every case runs git init and commits in a scratch directory. If git resolves an empty one to a
# repository already, those commands would write to that repository: stop before any of them.
mkdir "$WORK/probe"
if git -C "$WORK/probe" rev-parse --git-dir >/dev/null 2>&1; then
  echo "error: git resolves $WORK/probe to $(git -C "$WORK/probe" rev-parse --absolute-git-dir);" \
    "not running" >&2
  exit 1
fi

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{ print $1 }'
  else
    shasum -a 256 "$1" | awk '{ print $1 }'
  fi
}

# make_key <name>: a passphrase-less signing key; prints its fingerprint.
make_key() {
  gpg --batch --quiet --passphrase '' --quick-gen-key "Skiff test $1 <$1@example.invalid>" \
    ed25519 sign never 2>/dev/null
  gpg --batch --with-colons --list-keys "$1@example.invalid" 2>/dev/null |
    awk -F: '$1 == "fpr" { print $10; exit }'
}

SIGNER="$(make_key signer)"
IMPOSTER="$(make_key imposter)"
readonly SIGNER IMPOSTER
# The key file a compromised download could serve holds both keys; only the pinned one may count.
gpg --batch --armor --export "$SIGNER" "$IMPOSTER" >"$SITE/curl/signer.asc"

# publish_curl <signing key>: a fresh archive and its detached signature.
publish_curl() {
  local archive="$SITE/curl/curl-$CURL_VERSION.tar.bz2"
  head -c "$ARCHIVE_BYTES" /dev/urandom >"$archive"
  gpg --batch --yes --quiet --local-user "$1" --armor --detach-sign --output "$archive.asc" "$archive"
}

# publish_mbedtls <sum file SHA256|actual> <release notes SHA256|actual>: a fresh archive and the
# two places a release publishes its SHA256.
publish_mbedtls() {
  local tag="mbedtls-$MBEDTLS_VERSION"
  local archive="$tag.tar.bz2"
  local actual listed noted
  mkdir -p "$SITE/mbedtls/$tag"
  head -c "$ARCHIVE_BYTES" /dev/urandom >"$SITE/mbedtls/$tag/$archive"
  actual="$(sha256_of "$SITE/mbedtls/$tag/$archive")"
  listed="${1/actual/$actual}"
  noted="${2/actual/$actual}"
  printf '%s  %s\n' "$listed" "$archive" >"$SITE/mbedtls/$tag/$tag-sha256sum.txt"
  printf '{"tag_name":"%s","body":"## Changes\\r\\n\\r\\nThe SHA256 hashes for the archives are:\\r\\n\\r\\n%s  %s\\r\\n"}\n' \
    "$tag" "$noted" "$archive" >"$SITE/api/$tag"
}

# new_repo <name>: a scratch repository with the script and a build-tls.sh whose versions are
# bumped and whose checksums are stale, as on a Renovate branch. Prints its path.
new_repo() {
  local repo="$WORK/repos/$1"
  mkdir -p "$repo/scripts" "$repo/docker/toolchain"
  cp "$BUMP_SCRIPT" "$repo/scripts/bump-tls.sh"
  cat >"$repo/$BUILD_TLS_RELATIVE" <<EOF
#!/bin/sh
MBEDTLS_VERSION=$MBEDTLS_VERSION
MBEDTLS_SHA256=$STALE_SHA256
CURL_VERSION=$CURL_VERSION
CURL_SHA256=$STALE_SHA256
CURL_SIGNER_FINGERPRINT=$SIGNER
EOF
  chmod 755 "$repo/$BUILD_TLS_RELATIVE"
  git -C "$repo" init --quiet
  git -C "$repo" config user.name "Skiff test"
  git -C "$repo" config user.email "test@example.invalid"
  git -C "$repo" config commit.gpgsign false
  git -C "$repo" config core.hooksPath "$repo/.git/no-hooks"
  git -C "$repo" add .
  git -C "$repo" commit --quiet -m "chore: bump TLS library versions"
  echo "$repo"
}

# bump <repo> [args...]: runs the copy of the script in <repo> against the fake releases. Leaves
# its output in $repo.out and $repo.err and returns its exit status.
bump() {
  local repo="$1"
  shift
  SKIFF_BUMP_CURL_DOWNLOAD="file://$SITE/curl" \
    SKIFF_BUMP_CURL_SIGNER_KEY="file://$SITE/curl/signer.asc" \
    SKIFF_BUMP_MBEDTLS_DOWNLOAD="file://$SITE/mbedtls" \
    SKIFF_BUMP_MBEDTLS_RELEASE_API="file://$SITE/api" \
    "$repo/scripts/bump-tls.sh" "$@" >"$repo.out" 2>"$repo.err"
}

pinned() {
  sed -n -E "s/^$2=//p" "$1/$BUILD_TLS_RELATIVE"
}

commits() {
  git -C "$1" rev-list --count HEAD
}

last_subject() {
  git -C "$1" log -1 --format=%s
}

expect() {
  if [[ "$2" != "$3" ]]; then
    echo "    $1: expected '$3', got '$2'" >&2
    return 1
  fi
}

expect_refused() {
  local repo="$1" status="$2" message="$3"
  expect "exit status" "$status" 1 &&
    expect "CURL_SHA256" "$(pinned "$repo" CURL_SHA256)" "$STALE_SHA256" &&
    expect "MBEDTLS_SHA256" "$(pinned "$repo" MBEDTLS_SHA256)" "$STALE_SHA256" &&
    expect "commits" "$(commits "$repo")" 1 &&
    expect "error mentions '$message'" "$(grep -c -F -- "$message" "$repo.err")" 1
}

test_curl_good_signature_is_pinned_and_committed() {
  publish_curl "$SIGNER"
  local repo status=0
  repo="$(new_repo curl-good)"
  bump "$repo" curl || status=$?
  expect "exit status" "$status" 0 &&
    expect "CURL_SHA256" "$(pinned "$repo" CURL_SHA256)" \
      "$(sha256_of "$SITE/curl/curl-$CURL_VERSION.tar.bz2")" &&
    expect "MBEDTLS_SHA256" "$(pinned "$repo" MBEDTLS_SHA256)" "$STALE_SHA256" &&
    expect "build-tls.sh executable" "$([[ -x "$repo/$BUILD_TLS_RELATIVE" ]] && echo yes)" yes &&
    expect "commits" "$(commits "$repo")" 2 &&
    expect "subject" "$(last_subject "$repo")" "build(docker): pin curl $CURL_VERSION archive checksum" &&
    expect "body names the signer" "$(git -C "$repo" log -1 --format=%b | grep -c -F "$SIGNER")" 1 &&
    expect "working tree clean" "$(git -C "$repo" status --porcelain)" ""
}

test_curl_second_run_finds_it_already_pinned() {
  publish_curl "$SIGNER"
  local repo status=0
  repo="$(new_repo curl-twice)"
  bump "$repo" curl
  bump "$repo" curl || status=$?
  expect "exit status" "$status" 0 &&
    expect "commits" "$(commits "$repo")" 2 &&
    expect "output" "$(cat "$repo.out")" "curl $CURL_VERSION: already pinned"
}

test_curl_signature_by_another_key_is_refused() {
  publish_curl "$IMPOSTER"
  local repo status=0
  repo="$(new_repo curl-imposter)"
  bump "$repo" curl || status=$?
  expect_refused "$repo" "$status" "signed by $IMPOSTER, not by $SIGNER"
}

test_curl_tampered_archive_is_refused() {
  publish_curl "$SIGNER"
  head -c "$ARCHIVE_BYTES" /dev/urandom >"$SITE/curl/curl-$CURL_VERSION.tar.bz2"
  local repo status=0
  repo="$(new_repo curl-tampered)"
  bump "$repo" curl || status=$?
  expect_refused "$repo" "$status" "the signature does not verify"
}

test_curl_missing_signature_is_refused() {
  publish_curl "$SIGNER"
  rm "$SITE/curl/curl-$CURL_VERSION.tar.bz2.asc"
  local repo status=0
  repo="$(new_repo curl-unsigned)"
  bump "$repo" curl || status=$?
  expect_refused "$repo" "$status" "download failed"
}

test_mbedtls_agreeing_release_is_pinned() {
  publish_mbedtls actual actual
  local repo status=0
  repo="$(new_repo mbedtls-good)"
  bump "$repo" mbedtls || status=$?
  expect "exit status" "$status" 0 &&
    expect "MBEDTLS_SHA256" "$(pinned "$repo" MBEDTLS_SHA256)" \
      "$(sha256_of "$SITE/mbedtls/mbedtls-$MBEDTLS_VERSION/mbedtls-$MBEDTLS_VERSION.tar.bz2")" &&
    expect "CURL_SHA256" "$(pinned "$repo" CURL_SHA256)" "$STALE_SHA256" &&
    expect "subject" "$(last_subject "$repo")" \
      "build(docker): pin Mbed TLS $MBEDTLS_VERSION archive checksum"
}

test_mbedtls_release_notes_that_disagree_are_refused() {
  publish_mbedtls actual "$STALE_SHA256"
  local repo status=0
  repo="$(new_repo mbedtls-notes)"
  bump "$repo" mbedtls || status=$?
  expect_refused "$repo" "$status" "the release notes say $STALE_SHA256"
}

test_mbedtls_archive_matching_no_published_sum_is_refused() {
  publish_mbedtls "$STALE_SHA256" "$STALE_SHA256"
  local repo status=0
  repo="$(new_repo mbedtls-archive)"
  bump "$repo" mbedtls || status=$?
  expect_refused "$repo" "$status" "published $STALE_SHA256"
}

test_no_argument_pins_both_in_one_commit() {
  publish_curl "$SIGNER"
  publish_mbedtls actual actual
  local repo status=0
  repo="$(new_repo both)"
  bump "$repo" || status=$?
  expect "exit status" "$status" 0 &&
    expect "commits" "$(commits "$repo")" 2 &&
    expect "subject" "$(last_subject "$repo")" \
      "build(docker): pin curl $CURL_VERSION and Mbed TLS $MBEDTLS_VERSION archive checksums" &&
    expect "body lines" "$(git -C "$repo" log -1 --format=%b | grep -c .)" 2
}

test_a_failure_after_a_verified_library_leaves_nothing_to_clean_up() {
  publish_curl "$SIGNER"
  publish_mbedtls actual "$STALE_SHA256"
  local repo status=0 retry=0
  repo="$(new_repo partial)"
  bump "$repo" || status=$?
  expect_refused "$repo" "$status" "the release notes say $STALE_SHA256" &&
    expect "working tree clean" "$(git -C "$repo" status --porcelain)" "" || return 1
  publish_mbedtls actual actual
  bump "$repo" || retry=$?
  expect "retry exit status" "$retry" 0 &&
    expect "commits after retry" "$(commits "$repo")" 2
}

test_a_failed_commit_restores_build_tls() {
  publish_curl "$SIGNER"
  local repo status=0 retry=0
  repo="$(new_repo commit-fails)"
  mkdir -p "$repo/.git/no-hooks"
  printf '#!/bin/sh\necho "hook refuses" >&2\nexit 1\n' >"$repo/.git/no-hooks/pre-commit"
  chmod 755 "$repo/.git/no-hooks/pre-commit"
  bump "$repo" curl || status=$?
  expect_refused "$repo" "$status" "restored; nothing was committed" &&
    expect "working tree clean" "$(git -C "$repo" status --porcelain)" "" || return 1
  rm "$repo/.git/no-hooks/pre-commit"
  bump "$repo" curl || retry=$?
  expect "retry exit status" "$retry" 0 &&
    expect "commits after retry" "$(commits "$repo")" 2
}

test_staged_build_tls_changes_are_refused_and_kept() {
  publish_curl "$SIGNER"
  local repo status=0
  repo="$(new_repo staged)"
  echo "# staged edit" >>"$repo/$BUILD_TLS_RELATIVE"
  git -C "$repo" add "$BUILD_TLS_RELATIVE"
  git -C "$repo" checkout -- "$BUILD_TLS_RELATIVE"
  bump "$repo" curl || status=$?
  expect "exit status" "$status" 1 &&
    expect "commits" "$(commits "$repo")" 1 &&
    expect "error" "$(grep -c -F "has uncommitted changes" "$repo.err")" 1 &&
    expect "staged edit kept" \
      "$(git -C "$repo" show ":$BUILD_TLS_RELATIVE" | grep -c -F "# staged edit")" 1
}

test_unknown_library_is_a_usage_error() {
  local repo status=0
  repo="$(new_repo usage)"
  bump "$repo" openssl || status=$?
  expect "exit status" "$status" "$EXIT_USAGE" &&
    expect "commits" "$(commits "$repo")" 1
}

test_uncommitted_build_tls_changes_are_refused() {
  publish_curl "$SIGNER"
  local repo status=0
  repo="$(new_repo dirty)"
  echo "# local edit" >>"$repo/$BUILD_TLS_RELATIVE"
  bump "$repo" curl || status=$?
  expect "exit status" "$status" 1 &&
    expect "CURL_SHA256" "$(pinned "$repo" CURL_SHA256)" "$STALE_SHA256" &&
    expect "commits" "$(commits "$repo")" 1 &&
    expect "error" "$(grep -c -F "has uncommitted changes" "$repo.err")" 1
}

failures=0
tests=0
for test_case in $(declare -F | awk '$3 ~ /^test_/ { print $3 }'); do
  tests=$((tests + 1))
  if "$test_case"; then
    echo "PASS  $test_case"
  else
    failures=$((failures + 1))
    echo "FAIL  $test_case" >&2
    for log in "$WORK"/repos/*.out "$WORK"/repos/*.err; do
      [[ -s "$log" ]] && sed "s|^|    ${log##*/}: |" "$log" >&2
    done
  fi
  rm -rf "$WORK/repos"
done

echo "bump-tls: $((tests - failures)) of $tests passed"
((failures == 0))
