#!/usr/bin/env bash
# Build and run unit + UI (+ optional live integration) tests.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export JELLYFIN_TEST_URL="${JELLYFIN_TEST_URL:-http://192.168.1.26:8096}"
export JELLYFIN_TEST_USER="${JELLYFIN_TEST_USER:-phone}"
export JELLYFIN_TEST_PASSWORD="${JELLYFIN_TEST_PASSWORD:-phone}"

if [[ ! -d build ]]; then
  cmake -B build -DCMAKE_BUILD_TYPE=Debug
fi
cmake --build build -j"$(nproc)"

echo "== Unit tests =="
ctest --test-dir build -L unit --output-on-failure

echo "== UI tests =="
ctest --test-dir build -L ui --output-on-failure

if [[ "${JELLYFIN_SKIP_INTEGRATION:-}" == "1" ]]; then
  echo "== Integration tests skipped (JELLYFIN_SKIP_INTEGRATION=1) =="
  exit 0
fi

echo "== Integration tests (@ ${JELLYFIN_TEST_URL} as ${JELLYFIN_TEST_USER}) =="
ctest --test-dir build -L integration --output-on-failure
