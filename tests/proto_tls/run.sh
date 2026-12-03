#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${TMPDIR:-/tmp}/altruist-proto-tls-host-test"

c++ -std=c++17 -Wall -Wextra -Werror \
	-I "${ROOT}/apis/helpers" \
	"${ROOT}/tests/proto_tls/test_host.cpp" \
	-o "${OUT}"

"${OUT}"
