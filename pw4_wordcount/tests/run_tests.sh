#!/usr/bin/env bash
# Practical Work 4: Word Count (MapReduce), pw4_wordcount/.
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
trap 'make clean' EXIT
export LC_ALL=C
make clean
make
python3 tests/test_wordcount.py
