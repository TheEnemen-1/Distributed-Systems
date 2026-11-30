#!/usr/bin/env bash
# A compact, isolated transcript suitable for report screenshots.
set -euo pipefail
export LC_ALL=C
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
project=$PWD
make
if ! rpcinfo -p localhost >/dev/null 2>&1; then
    printf 'Start rpcbind first: sudo service rpcbind start\n' >&2
    exit 1
fi
if rpcinfo -p localhost | awk '$1 == 536870913 && $2 == 2 {found=1} END {exit !found}'; then
    printf 'Stop the existing version-2 RPC server before running this demo.\n' >&2
    exit 1
fi
mkdir -p .test-runs
run=$(mktemp -d "$project/.test-runs/demo-XXXXXX")
mkdir -p "$run/server-node" "$run/client-node/client_dir"
server_pid=
registered=0
cleanup() {
    if [[ -n "$server_pid" ]]; then
        kill "$server_pid" 2>/dev/null || true
        wait "$server_pid" 2>/dev/null || true
    fi
    if [[ "$registered" == 1 ]]; then
        rpcinfo -d 536870913 2 || true
    fi
}
trap cleanup EXIT
(cd "$run/server-node" && exec "$project/rpc_server") >"$run/server.log" 2>&1 &
server_pid=$!
for ((attempt=0; attempt<100; ++attempt)); do
    if rpcinfo -p localhost | awk '$1 == 536870913 && $2 == 2 && $3 == "tcp" {found=1} END {exit !found}'; then
        registered=1
        break
    fi
    if ! kill -0 "$server_pid" 2>/dev/null; then
        cat "$run/server.log"
        exit 1
    fi
    sleep 0.05
done
if [[ "$registered" != 1 ]]; then
    printf 'The RPC server did not register within five seconds.\n' >&2
    exit 1
fi
cd "$run/client-node"
: >client_dir/empty.bin
printf 'Distributed Systems PW2: RPC file transfer.\n' >client_dir/text.txt
dd if=/dev/urandom of=client_dir/exact_chunk.bin bs=32768 count=1 status=none
dd if=/dev/urandom of=client_dir/multiple_chunks.bin bs=1 count=262267 status=none

printf '\nUpload session\n'
"$project/rpc_client" localhost <<'COMMANDS'
STOR empty.bin
STOR text.txt
STOR exact_chunk.bin
STOR multiple_chunks.bin
QUIT
COMMANDS
for name in empty.bin text.txt exact_chunk.bin multiple_chunks.bin; do
    md5sum "client_dir/$name" "../server-node/server_dir/$name"
    # All files removed here were created inside this isolated demo directory.
    rm -- "client_dir/$name"
done

printf '\nDownload session (the original client copies have been removed)\n'
"$project/rpc_client" localhost <<'COMMANDS'
RETR empty.bin
RETR text.txt
RETR exact_chunk.bin
RETR multiple_chunks.bin
QUIT
COMMANDS
for name in empty.bin text.txt exact_chunk.bin multiple_chunks.bin; do
    md5sum "client_dir/$name" "../server-node/server_dir/$name"
done

printf '\nNegative tests (client exit status 1 is expected)\n'
if "$project/rpc_client" localhost <<'COMMANDS'
RETR non_existent.pdf
RETR ../secret.txt
QUIT
COMMANDS
then
    printf 'Negative tests unexpectedly succeeded.\n' >&2
    exit 1
fi
printf '\nServer transcript\n'
cat "$run/server.log"
printf '\nDemo files and server transcript: %s\n' "$run"
