#!/usr/bin/env python3
"""End-to-end MPI transfer checks with digest validation and bounded execution."""
import hashlib
import os
from pathlib import Path
import signal
import subprocess
import sys

ROOT = Path(sys.argv[1]).resolve()
BINARY = ROOT / "build/mpi_ft"
ENV = dict(os.environ, OMPI_ALLOW_RUN_AS_ROOT="1", OMPI_ALLOW_RUN_AS_ROOT_CONFIRM="1")
passed = 0


def launch(directory, *arguments, ranks=2, success=True, fault=None, binary=BINARY):
    env = ENV.copy()
    if fault:
        env.update(LD_PRELOAD=str(ROOT / "io_faults.so"), PW3_FAULT=fault)
    command = ["mpirun", "--oversubscribe", "--mca", "btl", "self,tcp",
               "--mca", "btl_tcp_if_include", "lo", "--mca", "btl_tcp_eager_limit", "1024",
               "-np", str(ranks), str(binary), *arguments]
    # A process group lets timeout cleanup terminate the launcher and all ranks.
    with subprocess.Popen(command, cwd=directory, env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, start_new_session=True) as process:
        try:
            output, _ = process.communicate(timeout=30)
        except BaseException:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate()
            raise
        assert (process.returncode == 0) == success, (command, process.returncode, output)
    assert not list(directory.rglob("*.part")), "Orphaned staging file"
    return output


def case(name):
    directory = ROOT / name
    (directory / "client_dir").mkdir(parents=True)
    (directory / "server_dir").mkdir()
    return directory


def digest(path):
    # Explicitly use md5sum to match the course's verification procedure.
    return subprocess.check_output(["md5sum", str(path)], text=True).split()[0]


def check_file(path, expected):
    assert path.stat().st_size == len(expected), path
    assert digest(path) == hashlib.md5(expected).hexdigest(), path


def report(name):
    global passed
    passed += 1
    print(f"PASS {passed:02d}: {name}", flush=True)


payloads = [b"", b"MPI file transfer: ASCII text.\n",
            os.urandom(32768), os.urandom(32768 * 8 + 123)]
for index, payload in enumerate(payloads):
    directory = case(f"boundary-{index}")
    client = directory / "client_dir/payload.bin"
    server = directory / "server_dir/payload.bin"
    client.write_bytes(payload)
    launch(directory, "STOR", client.name)
    check_file(server, payload)
    client.write_bytes(b"stale bytes" * 50000)
    launch(directory, "RETR", client.name)
    check_file(client, payload)
    report(f"STOR/RETR round trip, {len(payload)} bytes, MD5 verified")

directory = case("aliases-overwrite")
client = directory / "client_dir/payload.bin"
server = directory / "server_dir/payload.bin"
client.write_bytes(b"short\n")
server.write_bytes(os.urandom(100000))
launch(directory, "PUT", client.name)
check_file(server, b"short\n")
client.write_bytes(os.urandom(100000))
launch(directory, "GET", client.name)
check_file(client, b"short\n")
report("PUT/GET aliases and smaller-file overwrite in both directions")

for ranks in (2, 3, 4):
    directory = case(f"demo-{ranks}")
    output = launch(directory, ranks=ranks)
    for rank in range(1, ranks):
        for index, size in enumerate((0, 49, 32768, 32768 * 8 + 123)):
            name = f"demo_rank_{rank}_case_{index}.bin"
            client = directory / "client_dir" / name
            server = directory / "server_dir" / name
            expected = bytes((j + rank + index) % 256 for j in range(32768))
            expected = (expected * ((size + 32767) // 32768))[:size]
            check_file(client, expected)
            check_file(server, expected)
        assert f"[CLIENT {rank}] Download complete" in output
    report(f"Self-contained default demo, {ranks - 1} active clients")

for operation in ("STOR", "RETR"):
    directory = case(f"shared-{operation}")
    payload = os.urandom(32768 * 10 + 17)
    source = directory / ("client_dir" if operation == "STOR" else "server_dir") / "shared.bin"
    target = directory / ("server_dir" if operation == "STOR" else "client_dir") / "shared.bin"
    source.write_bytes(payload)
    launch(directory, operation, source.name, ranks=4)
    check_file(target, payload)
    report(f"Three clients {operation} the same filename safely")

directory = case("negative")
for arguments in (("RETR", "missing.bin"), ("STOR", "missing.bin"),
                  ("INVALID", "file.bin"), ("STOR",), ("RETR", "x", "extra")):
    launch(directory, *arguments, success=False, ranks=4)
    report(f"Rejected invalid CLI or missing file: {' '.join(arguments)}")
for operation in ("STOR", "RETR"):
    for name in ("../secret.txt", "nested/file.bin", "/secret.txt", "nested\\file.bin",
                 "..", ".", "", "x" * 256):
        launch(directory, operation, name, success=False)
    report(f"{operation} rejects traversal, separators, and invalid basenames")
launch(directory, ranks=1, success=False)
report("Single-rank launch rejected")

for operation, side in (("RETR", "client"), ("STOR", "server")):
    for failure in ("open", "write", "close", "rename"):
        directory = case(f"fault-{side}-{failure}")
        client = directory / "client_dir/payload.bin"
        server = directory / "server_dir/payload.bin"
        source, target = (server, client) if operation == "RETR" else (client, server)
        source.write_bytes(os.urandom(32768 * 4 + 9))
        target.write_bytes(b"preserve original destination")
        launch(directory, operation, source.name, fault=f"{side}-{failure}", success=False)
        check_file(target, b"preserve original destination")
        report(f"{operation} {failure} failure: terminates, preserves destination, removes staging")

directory = case("server-validation")
launch(directory, binary=ROOT / "protocol_peer")
report("Independent peer: server rejects traversal and malformed request framing")

for operation, side in (("STOR", "client"), ("RETR", "server")):
    directory = case(f"fault-{side}-read")
    client = directory / "client_dir/payload.bin"
    server = directory / "server_dir/payload.bin"
    source, target = (client, server) if operation == "STOR" else (server, client)
    source.write_bytes(os.urandom(32768 * 4 + 9))
    target.write_bytes(b"preserve original destination")
    launch(directory, operation, source.name, fault=f"{side}-read", success=False)
    check_file(target, b"preserve original destination")
    report(f"{operation} source read failure is propagated; partial file discarded")

print(f"All {passed} regression checks passed (100%).", flush=True)
