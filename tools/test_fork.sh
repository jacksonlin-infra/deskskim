#!/usr/bin/env bash
# Build the patched source and run unit tests without touching the user's desktop.
#   tools/test_fork.sh [ctest name regex]
# DESKSKIM_QT       Qt prefix (required), for example ~/Qt/6.9.3/macos
# DESKSKIM_OPENSSL  OpenSSL 3 prefix (optional)
# DESKSKIM_WORK     build directory, reused between runs (optional)
# DESKSKIM_JOBS     parallel compile jobs (optional)
set -euo pipefail
cd "$(dirname "$0")/.."
: "${DESKSKIM_QT:?Set DESKSKIM_QT to the Qt 6 prefix}"
work="${DESKSKIM_WORK:-${TMPDIR:-/tmp}/deskskim-$(basename "$PWD")}"
options=("-DCMAKE_PREFIX_PATH=$DESKSKIM_QT" "-DCMAKE_PROGRAM_PATH=$DESKSKIM_QT/bin")
[[ -z "${DESKSKIM_OPENSSL:-}" ]] || options+=("-DOPENSSL_ROOT_DIR=$DESKSKIM_OPENSSL")
jobs=()
[[ -z "${DESKSKIM_JOBS:-}" ]] || jobs=(--parallel "$DESKSKIM_JOBS")

log="$work.log"
if ! python3 tools/build_fork.py --work-dir "$work" ${jobs[@]+"${jobs[@]}"} -- "${options[@]}" >"$log" 2>&1; then
  grep -nE "error:|error |FAILED|patch|Error" "$log" | head -60 || true
  tail -20 "$log"
  echo "Build failed. Full log: $log" >&2
  exit 1
fi

home="$(mktemp -d "${TMPDIR:-/tmp}/deskskim-home.XXXXXX")"
trap 'rm -rf "$home"' EXIT
# These two suites write the live clipboard and post real key events.
env HOME="$home" CFFIXED_USER_HOME="$home" XDG_CONFIG_HOME="$home/config" XDG_DATA_HOME="$home/data" \
  QT_QPA_PLATFORM=offscreen ctest --test-dir "$work/build/src/unittests" --output-on-failure --no-tests=error \
  -R "${1:-.}" -E '^OSX(Clipboard|KeyState)Tests$'
