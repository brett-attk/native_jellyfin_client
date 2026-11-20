#!/usr/bin/env bash
# Build and run unit + UI (+ optional live integration) tests.
# Integration credentials come from the environment or a local gitignored .env
# (see .env.example). Never commit passwords or tokens.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

if [[ -f "$ROOT/.env" ]]; then
  # shellcheck disable=SC1091
  set -a
  source "$ROOT/.env"
  set +a
fi

: "${JELLYFIN_TEST_URL:=}"
: "${JELLYFIN_TEST_USER:=}"
: "${JELLYFIN_TEST_PASSWORD:=}"
export JELLYFIN_TEST_URL JELLYFIN_TEST_USER JELLYFIN_TEST_PASSWORD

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

if [[ -z "${JELLYFIN_TEST_URL}" || -z "${JELLYFIN_TEST_USER}" || -z "${JELLYFIN_TEST_PASSWORD}" ]]; then
  echo "== Integration tests skipped (set JELLYFIN_TEST_* or create .env from .env.example) =="
  exit 0
fi

echo "== Integration tests (@ ${JELLYFIN_TEST_URL} as ${JELLYFIN_TEST_USER}) =="
ctest --test-dir build -L integration --output-on-failure
