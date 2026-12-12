#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd -- "$ROOT_DIR"
export LC_ALL=C
trap 'make clean' EXIT
make clean
make
python3 tests/test_longest_path.py
