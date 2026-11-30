#!/usr/bin/env bash
# Reuse the isolated build and server lifecycle for a compact demonstration.
set -euo pipefail
directory=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
exec bash "$directory/run_tests.sh" --demo
