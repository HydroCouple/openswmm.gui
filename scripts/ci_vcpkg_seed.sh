#!/usr/bin/env bash
# Run a project's CMake configure only as far as vcpkg's manifest install (the seed-vcpkg CI job).
#
# vcpkg's toolchain installs the manifest while CMake reads the toolchain file, and stops the
# configure itself when the install fails, both before CMAKE_PROJECT_TOP_LEVEL_INCLUDES runs.
# The include below therefore runs only after a finished install: it records the triplet and
# stops the configure, whose remaining steps need what a seed run does not provide (Qt, the
# engine install). The command is the project's own `cmake --preset` call, so the preset's
# environment and vcpkg features are the build's, and the archives get the build's ABI hashes.
set -euo pipefail

if (( $# < 2 )); then
  echo "Usage: bash ci_vcpkg_seed.sh TRIPLET cmake --preset=NAME [arguments...]" >&2
  exit 2
fi
expected=$1
shift

dir=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/vcpkg-seed.XXXXXX")
trap 'rm -rf "$dir"' EXIT
# CMake on Windows takes forward-slash paths; Git Bash's mktemp may return backslashes.
if command -v cygpath >/dev/null 2>&1; then dir=$(cygpath -m "$dir"); fi
cat > "$dir/stop.cmake" <<'CMAKE'
file(WRITE "$ENV{VCPKG_SEED_MARKER}" "${VCPKG_TARGET_TRIPLET}")
message(FATAL_ERROR "vcpkg seed: the manifest is installed; stopping the configure here.")
CMAKE

# An attempt succeeds when the marker exists, so the deliberate stop is not mistaken for a
# failure. Otherwise ci_configure_retry.sh retries only transient download failures.
export VCPKG_SEED_MARKER="$dir/triplet"
attempt='rm -f "$VCPKG_SEED_MARKER"; "$@"; test -s "$VCPKG_SEED_MARKER"'
status=0
bash "$(dirname "$0")/ci_configure_retry.sh" bash -c "$attempt" seed "$@" \
  "-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=$dir/stop.cmake" || status=$?

installed=$(cat "$VCPKG_SEED_MARKER" 2>/dev/null || true)
if (( status != 0 )) || [[ "$installed" != "$expected" ]]; then
  echo "::error::vcpkg did not install the manifest for $expected (installed for: ${installed:-nothing})"
  exit 1
fi
echo "vcpkg installed the manifest for $installed"
