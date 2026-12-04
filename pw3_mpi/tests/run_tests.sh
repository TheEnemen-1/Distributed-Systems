#!/usr/bin/env bash
# Build and run in an isolated directory; remove all generated files on exit.
set -euo pipefail
export LC_ALL=C
project=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
for command in make mpicc mpirun python3 md5sum; do
    command -v "$command" >/dev/null || {
        printf 'Missing prerequisite: %s\n' "$command" >&2
        exit 1
    }
done
mkdir -p "$project/.test-runs"
run=$(mktemp -d "$project/.test-runs/run-XXXXXX")
cleanup() {
    result=$?
    trap - EXIT
    rm -rf -- "$run"
    rmdir -- "$project/.test-runs" 2>/dev/null || true
    exit "$result"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP
mkdir -p "$run/build"
cp -- "$project/Makefile" "$project/mpi_file_transfer.c" "$run/build/"
make -C "$run/build" CFLAGS='-std=c11 -Wall -Wextra -Werror -O2'
mpicc -std=c11 -Wall -Wextra -Werror -O2 -shared -fPIC \
    -o "$run/io_faults.so" "$project/tests/io_faults.c" -ldl
mpicc -std=c11 -Wall -Wextra -Werror -O2 -o "$run/protocol_peer" "$project/tests/protocol_peer.c"
python3 "$project/tests/test_mpi.py" "$run"
