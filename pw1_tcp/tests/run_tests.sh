#!/usr/bin/env bash
# Build and exercise an isolated copy; preserve the authored PW1 files.
set -euo pipefail
export LC_ALL=C
project=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
mode=${1:-}
if [[ -n "$mode" && "$mode" != --demo ]]; then
    printf 'Usage: bash tests/run_tests.sh [--demo]\n' >&2
    exit 1
fi
for command in make gcc python3 md5sum stdbuf; do
    command -v "$command" >/dev/null || {
        printf 'Missing prerequisite: %s\n' "$command" >&2
        exit 1
    }
done
mkdir -p "$project/.test-runs"
run=$(mktemp -d "$project/.test-runs/run-XXXXXX")
server_pid=
cleanup() {
    result=$?
    trap - EXIT
    if [[ -n "$server_pid" ]]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    if [[ -f "$run/build/Makefile" ]]; then
        make -C "$run/build" clean || result=1
    fi
    printf 'Test artifacts: %s\n' "$run"
    exit "$result"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

mkdir -p "$run/build" "$run/client_dir" "$run/server_dir"
for source in Makefile protocol.h server.c client.c; do
    cp -- "$project/$source" "$run/build/$source"
done
make -C "$run/build" clean && make -C "$run/build"
port=$(python3 - <<'PYTHON'
import socket
with socket.socket() as stream:
    stream.bind(("127.0.0.1", 0))
    print(stream.getsockname()[1])
PYTHON
)
(cd "$run" && exec stdbuf -oL "$run/build/server" "$port" server_dir) >"$run/server.log" 2>&1 &
server_pid=$!
arguments=(--run-dir "$run" --port "$port")
if [[ "$mode" == --demo ]]; then
    arguments+=(--demo)
fi
python3 "$project/tests/test_tcp.py" "${arguments[@]}"
