#!/usr/bin/env bash
# Host tests for the Urban noise meter: A-weighted levels and the raw-frame signal check.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${TMPDIR:-/tmp}/altruist-noise-meter-test"
DRV="${ROOT}/sensors/drivers/noise_meter"

python3 "${ROOT}/tools/gen_a_weighting.py" 48000 | diff -u "${DRV}/a_weighting.h" - \
	|| { echo "a_weighting.h is stale: regenerate with tools/gen_a_weighting.py" >&2; exit 1; }

c++ -std=c++17 -Wall -Wextra -Werror -I "${DRV}" \
	"${ROOT}/tests/noise_meter/test_levels.cpp" \
	-o "${OUT}"
"${OUT}"
