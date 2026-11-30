#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

for command in gcc make rpcgen rpcinfo python3 md5sum; do
    if ! command -v "$command" >/dev/null 2>&1; then
        printf 'Missing prerequisite: %s\n' "$command" >&2
        exit 1
    fi
done
if ! rpcinfo -p localhost >/dev/null 2>&1; then
    printf 'rpcbind is unavailable. Start it with: sudo service rpcbind start\n' >&2
    exit 1
fi

make clean
if [[ "${PW2_SANITIZE:-0}" == 1 ]]; then
    # The installed libtirpc leaks one byte when clnt_create fails.
    # Limit suppression to its constructor; application XDR leaks remain visible.
    export LSAN_OPTIONS="suppressions=$PWD/tests/lsan.supp:print_suppressions=1"
    make -j4 CFLAGS='-O1 -g -std=c11 -Wall -Wextra -fsanitize=address,undefined -fno-omit-frame-pointer' \
        LDFLAGS='-fsanitize=address,undefined'
else
    make -j4
fi
python3 tests/test_rpc.py
