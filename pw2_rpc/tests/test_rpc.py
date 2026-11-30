#!/usr/bin/env python3
"""End-to-end CLI tests and independent XDR probes against the real TCP server."""

import hashlib
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
PROGRAM = 0x20000001
VERSION = 2
CHUNK = 32768
OK, INVALID, IO_ERROR, NOT_FOUND = range(4)
TEST_ROOT = ROOT / ".test-runs"


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def mappings():
    output = subprocess.check_output(["rpcinfo", "-p", "localhost"], text=True)
    return [line.split() for line in output.splitlines()[1:] if line.strip()]


def service_rows():
    return [row for row in mappings()
            if int(row[0]) == PROGRAM and int(row[1]) == VERSION]


def opaque(value):
    return struct.pack("!I", len(value)) + value + bytes((-len(value)) % 4)


def receive_exact(connection, size):
    result = bytearray()
    while len(result) < size:
        block = connection.recv(size - len(result))
        if not block:
            raise RuntimeError("RPC connection closed before the reply was complete.")
        result.extend(block)
    return bytes(result)


class RpcProbe:
    """Encode RPC calls independently of rpcgen to test server validation."""

    def __init__(self, port):
        self.port = port
        self.transaction = 100

    def call(self, procedure, arguments):
        self.transaction += 1
        header = struct.pack("!10I", self.transaction, 0, 2, PROGRAM, VERSION,
                             procedure, 0, 0, 0, 0)
        payload = header + arguments
        with socket.create_connection(("127.0.0.1", self.port), timeout=5) as stream:
            stream.sendall(struct.pack("!I", 0x80000000 | len(payload)) + payload)
            reply = bytearray()
            while True:
                marker, = struct.unpack("!I", receive_exact(stream, 4))
                reply.extend(receive_exact(stream, marker & 0x7fffffff))
                if marker & 0x80000000:
                    break
        transaction, direction, accepted = struct.unpack_from("!3I", reply)
        require((transaction, direction, accepted) == (self.transaction, 1, 0),
                "Invalid RPC reply header.")
        verifier_length, = struct.unpack_from("!I", reply, 16)
        position = 20 + ((verifier_length + 3) & ~3)
        status, = struct.unpack_from("!I", reply, position)
        return status, bytes(reply[position + 4:])

    @staticmethod
    def status_result(payload):
        code, length = struct.unpack_from("!2I", payload)
        message = payload[8:8 + length].decode("ascii")
        return code, message, 8 + ((length + 3) & ~3)

    def upload(self, name, offset=0, data=b"", last=True):
        arguments = opaque(name.encode("ascii")) + struct.pack("!q", offset)
        arguments += opaque(data) + struct.pack("!I", last)
        accepted, payload = self.call(1, arguments)
        require(accepted == 0, "UPLOAD_CHUNK RPC was rejected unexpectedly.")
        code, message, _ = self.status_result(payload)
        return code, message

    def download(self, name, offset=0, size=CHUNK):
        arguments = opaque(name.encode("ascii")) + struct.pack("!qI", offset, size)
        accepted, payload = self.call(2, arguments)
        require(accepted == 0, "DOWNLOAD_CHUNK RPC was rejected unexpectedly.")
        code, message, position = self.status_result(payload)
        length, = struct.unpack_from("!I", payload, position)
        data = payload[position + 4:position + 4 + length]
        eof_position = position + 4 + ((length + 3) & ~3)
        eof, = struct.unpack_from("!I", payload, eof_position)
        return code, message, data, eof


def main():
    require(not service_rows(),
            "RPC service version 2 is already registered. Stop that instance first.")
    TEST_ROOT.mkdir(exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="run-", dir=TEST_ROOT))
    server_node = run / "server-node"
    client_node = run / "client-node"
    server_node.mkdir()
    client_node.mkdir()
    server_files = server_node / "server_dir"
    client_files = client_node / "client_dir"
    log_path = run / "server.log"
    client_log = run / "client.log"
    server_log = log_path.open("w")
    server = subprocess.Popen([str(ROOT / "rpc_server")], cwd=server_node,
                              stdout=server_log, stderr=subprocess.STDOUT)
    registered = False
    session_number = 0
    passed = 0

    def passed_test(label):
        nonlocal passed
        passed += 1
        print(f"[PASS] {label}", flush=True)

    def client(commands, expected=0, contains=(), environment=None):
        nonlocal session_number
        session_number += 1
        completed = subprocess.run([str(ROOT / "rpc_client"), "localhost"],
                                   cwd=client_node, input=commands, text=True, env=environment,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   timeout=30)
        with client_log.open("a") as transcript:
            transcript.write(f"Session {session_number}:\n{completed.stdout}\n")
        require(completed.returncode == expected,
                f"Unexpected client exit code {completed.returncode}:\n{completed.stdout}")
        for message in contains:
            require(message in completed.stdout,
                    f"Expected message {message!r}:\n{completed.stdout}")
        require("AddressSanitizer" not in completed.stdout and
                "runtime error:" not in completed.stdout,
                f"A sanitizer reported a client error:\n{completed.stdout}")
        return completed.stdout

    try:
        for _ in range(100):
            require(server.poll() is None, "Server stopped during registration.")
            rows = service_rows()
            if rows:
                registered = True
                break
            time.sleep(0.05)
        require(registered, "Server did not register within five seconds.")
        require(all(row[2] == "tcp" for row in rows),
                "The service must register only TCP transport.")
        probe = RpcProbe(int(rows[0][3]))
        passed_test("TCP-only RPC registration")

        client("RETR non_existent.pdf\nQUIT\n", expected=1,
               contains=("File not found on the server.", "Goodbye."))
        require(server_files.is_dir() and client_files.is_dir(),
                "Missing storage directories were not created.")
        require(not list(client_files.iterdir()), "Failed download left temporary files.")
        passed_test("Missing file, automatic directories, and graceful QUIT")

        samples = {
            "empty.bin": b"",
            "text.txt": b"Distributed Systems PW2: RPC file transfer.\n",
            "exact_chunk.bin": os.urandom(CHUNK),
            "exact_two_chunks.bin": os.urandom(CHUNK * 2),
            "multiple_chunks.bin": os.urandom(262267),
            "file with spaces.txt": b"Filenames may contain spaces.\n",
        }
        expected_hashes = {}
        for name, contents in samples.items():
            path = client_files / name
            path.write_bytes(contents)
            expected_hashes[name] = hashlib.md5(contents).digest()
            client(f"STOR {name}\nQUIT\n",
                   contains=(f"Upload complete: '{name}' ({len(contents)} bytes).",))
            require((server_files / name).read_bytes() == contents,
                    f"Upload integrity failure: {name}")
            passed_test(f"STOR {name}: {len(contents)} bytes")

        for name, contents in samples.items():
            # Removing the original proves that RETR actually reconstructs the file.
            (client_files / name).unlink()
            client(f"RETR {name}\nQUIT\n",
                   contains=(f"Download complete: '{name}' ({len(contents)} bytes).",))
            require(hashlib.md5((client_files / name).read_bytes()).digest() ==
                    expected_hashes[name], f"Download integrity failure: {name}")
            print(subprocess.check_output(
                ["md5sum", str(client_files / name), str(server_files / name)],
                text=True), end="")
            passed_test(f"RETR {name}: matching md5sum")

        # Restore the single terminal session behavior and aliases from PW1.
        client("HELP\n?\nPUT text.txt\nGET text.txt\nEXIT\n",
               contains=("Available commands:", "Upload complete:", "Download complete:",
                         "Goodbye."))
        external = run / "explicit_source.txt"
        external.write_text("An explicit local source path.\n", encoding="ascii")
        client(f"STOR {external}\nQUIT\n", contains=("Upload complete:",))
        require((server_files / external.name).read_bytes() == external.read_bytes(),
                "The explicit local upload path was not preserved.")
        passed_test("Interactive session, HELP, PUT/GET/EXIT aliases, and local paths")

        for contents in (b"replacement\n", b"", os.urandom(CHUNK)):
            (client_files / "multiple_chunks.bin").write_bytes(contents)
            client("STOR multiple_chunks.bin\nQUIT\n")
            require((server_files / "multiple_chunks.bin").read_bytes() == contents,
                    "An overwrite retained trailing old data.")
            (client_files / "multiple_chunks.bin").write_bytes(b"old local data" * 100)
            client("RETR multiple_chunks.bin\nQUIT\n")
            require((client_files / "multiple_chunks.bin").read_bytes() == contents,
                    "A downloaded overwrite retained old data.")
        passed_test("Overwrite with smaller, empty, and exact-chunk files")

        secret = server_node / "secret.txt"
        secret.write_bytes(b"Do not change this file.\n")
        for name in ("../secret.txt", "/secret.txt", "folder/file.txt",
                     "folder\\file.txt", "a..b", ".", "", ".rpc-upload-secret.txt"):
            require(probe.upload(name, data=b"bad")[0] == INVALID,
                    f"Server accepted an unsafe upload filename: {name!r}")
            require(probe.download(name)[0] == INVALID,
                    f"Server accepted an unsafe download filename: {name!r}")
        client("RETR ../secret.txt\nRETR folder\\file.txt\nQUIT\n",
               expected=1, contains=("Invalid download filename.", "Goodbye."))
        require(secret.read_bytes() == b"Do not change this file.\n",
                "Path validation allowed an outside write.")
        passed_test("Server-side traversal validation, bypassing client validation")

        require(probe.upload("negative.bin", offset=-1)[0] == INVALID,
                "Negative upload offset was accepted.")
        require(probe.upload("overflow.bin", offset=2**63 - 1, data=b"x")[0] == INVALID,
                "Upload offset overflow was accepted.")
        require(probe.upload("zero_progress.bin", last=False)[0] == INVALID,
                "An empty non-final upload chunk was accepted.")
        require(probe.upload("missing_stage.bin", offset=1)[0] == IO_ERROR,
                "A continuation without a staging file was accepted.")
        for offset, size in ((-1, CHUNK), (0, 0), (0, CHUNK + 1), (100000, CHUNK)):
            require(probe.download("text.txt", offset, size)[0] == INVALID,
                    "Invalid download parameters were accepted.")
        require(probe.download("non_existent.pdf")[0] == NOT_FOUND,
                "Missing file status is incorrect.")
        passed_test("Signed offsets, overflow, zero progress, chunk bounds, and missing stages")

        # Verify the old completed file remains visible until the last chunk.
        completed = server_files / "atomic.txt"
        completed.write_bytes(b"old completed version")
        require(probe.upload("atomic.txt", data=b"new ", last=False)[0] == OK,
                "First staged upload failed.")
        require(completed.read_bytes() == b"old completed version",
                "An incomplete upload changed the completed file.")
        require(probe.upload("atomic.txt", offset=9, data=b"gap")[0] == INVALID,
                "An out-of-order chunk was accepted.")
        require(probe.upload("atomic.txt", offset=4, data=b"version")[0] == OK,
                "Final staged upload failed.")
        require(completed.read_bytes() == b"new version",
                "Staged upload did not replace the old version.")
        require(probe.upload("atomic.txt", data=b"abandoned", last=False)[0] == OK,
                "Interrupted upload setup failed.")
        require(probe.upload("atomic.txt", data=b"restart")[0] == OK,
                "Offset-zero restart failed.")
        require(completed.read_bytes() == b"restart", "Restart did not truncate staging.")
        passed_test("Atomic publication, sequential offsets, and interrupted upload restart")

        (server_files / "linked.txt").symlink_to(secret)
        require(probe.download("linked.txt")[0] == IO_ERROR,
                "Server followed a download symlink.")
        (server_files / ".rpc-upload-safe.txt").symlink_to(secret)
        require(probe.upload("safe.txt", data=b"safe")[0] == OK,
                "Server could not safely replace an old staging symlink.")
        os.mkfifo(server_files / "fifo.bin")
        require(probe.download("fifo.bin")[0] == IO_ERROR, "Server accepted a FIFO.")
        (client_files / "linked.txt").symlink_to(secret)
        os.mkfifo(client_files / "fifo.bin")
        client("STOR linked.txt\nSTOR fifo.bin\nQUIT\n", expected=1,
               contains=("Cannot open local file", "Goodbye."))
        require(secret.read_bytes() == b"Do not change this file.\n",
                "A symlink attack modified its target.")
        passed_test("Symlink protection and nonblocking rejection of nonregular files")

        (server_files / "blocked.txt").mkdir()
        require(probe.upload("blocked.txt", data=b"cannot commit")[0] == IO_ERROR,
                "Server failed to report a rename error.")
        (client_files / "text.txt").unlink()
        (client_files / "text.txt").mkdir()
        client("RETR text.txt\nQUIT\n", expected=1,
               contains=("Cannot publish the downloaded file", "Goodbye."))
        require(not list(client_files.glob(".rpc-download-*")),
                "Failed download publication left temporary files.")
        passed_test("Rename failures preserve destination entries and clean temporary downloads")

        if os.geteuid() != 0:
            server_files.chmod(0o555)
            try:
                require(probe.upload("read_only.txt", data=b"x")[0] == IO_ERROR,
                        "Server did not report an unwritable directory.")
            finally:
                server_files.chmod(0o755)
            client_files.chmod(0o555)
            try:
                client("RETR empty.bin\nQUIT\n", expected=1,
                       contains=("Cannot create a download staging file", "Goodbye."))
            finally:
                client_files.chmod(0o755)
            passed_test("Unwritable storage directories")

        # XDR names larger than MAX_NAME are rejected before reaching the handler.
        accepted, _ = probe.call(2, opaque(b"x" * 241) + struct.pack("!qI", 0, CHUNK))
        require(accepted == 4, "Oversized XDR filename was not rejected.")
        accepted, _ = probe.call(1, opaque(b"oversized.bin") + struct.pack("!q", 0) +
                                 opaque(b"x" * (CHUNK + 1)) + struct.pack("!I", 1))
        require(accepted == 4, "Oversized XDR chunk was not rejected.")
        require(probe.call(99, b"")[0] == 3, "Unknown RPC procedure was not rejected.")
        require(probe.call(2, b"")[0] == 4, "Truncated arguments were not rejected.")
        require(probe.download("empty.bin")[0] == OK,
                "Malformed calls prevented later valid requests.")
        passed_test("Oversized/truncated XDR arguments and unknown RPC procedures")

        client("STOR non_existent.pdf\nUNKNOWN\nSTOR\nQUIT extra\n" +
               "X" * 5000 + "\nHELP\nQUIT\n", expected=1,
               contains=("Cannot open local file", "Invalid command.",
                         "Command line is too long.", "Available commands:", "Goodbye."))
        client("", contains=("Goodbye.",))
        passed_test("Missing local file, malformed commands, overlong input, and stdin EOF")

        client(("RETR empty.bin\n" * 150) + "QUIT\n")
        require(server.poll() is None, "Server stopped after repeated transfers.")
        passed_test("Repeated transfers and RPC reply cleanup")

        fault_library = run / "io_faults.so"
        subprocess.run(["gcc", "-shared", "-fPIC", "-std=c11", "-Wall", "-Wextra",
                        "-Werror", "-o", str(fault_library),
                        str(ROOT / "tests/io_faults.c"), "-ldl"], check=True)

        def fault_environment(operation, match):
            environment = os.environ.copy()
            preload = str(fault_library)
            if os.environ.get("PW2_SANITIZE") == "1":
                sanitizer = subprocess.check_output(
                    ["gcc", "-print-file-name=libasan.so"], text=True).strip()
                preload = sanitizer + ":" + preload
            environment.update(LD_PRELOAD=preload, PW2_IO_OPERATION=operation,
                               PW2_IO_MATCH=match)
            return environment

        source = client_files / "read_failure.bin"
        source.write_bytes(b"new client bytes")
        destination = server_files / "read_failure.bin"
        destination.write_bytes(b"old server bytes")
        for operation, message in (("read", "Cannot read the upload source safely."),
                                   ("close", "Cannot close the upload input file.")):
            client("STOR read_failure.bin\nQUIT\n", expected=1, contains=(message,),
                   environment=fault_environment(operation, "read_failure.bin"))
            require(destination.read_bytes() == b"old server bytes",
                    "A failed local read or close published an upload.")
        passed_test("Injected client read and input-close failures preserve the server file")

        for operation, message in (("write", "Cannot write the download chunk."),
                                   ("close", "Cannot flush or close the downloaded file.")):
            client("RETR read_failure.bin\nQUIT\n", expected=1, contains=(message,),
                   environment=fault_environment(operation, ".rpc-download-"))
            require(source.read_bytes() == b"new client bytes",
                    "A failed local write or close replaced the old download.")
            require(not list(client_files.glob(".rpc-download-*")),
                    "Injected I/O failure left download staging files.")
        passed_test("Injected client write and output-close failures preserve the local file")

        # Establish the RPC handle before killing the server.
        active_client = subprocess.Popen([str(ROOT / "rpc_client"), "localhost"],
                                         cwd=client_node, stdin=subprocess.PIPE,
                                         stdout=subprocess.PIPE,
                                         stderr=subprocess.STDOUT, text=True)
        require("Connected to RPC server" in active_client.stdout.readline(),
                "Could not establish the interruption test client.")
        server.terminate()
        server.wait(timeout=5)
        interruption_log, _ = active_client.communicate("RETR empty.bin\nQUIT\n", timeout=30)
        with client_log.open("a") as transcript:
            transcript.write("Established connection failure:\n" + interruption_log + "\n")
        require(active_client.returncode == 1 and
                "RPC DOWNLOAD_CHUNK failed" in interruption_log and
                "Goodbye." in interruption_log and
                "AddressSanitizer" not in interruption_log and
                not list(client_files.glob(".rpc-download-*")),
                "Established RPC failure did not cleanly release the client result.")
        passed_test("RPC failure after handle creation cleans the download and exits gracefully")

        server_log.flush()
        require("AddressSanitizer" not in log_path.read_text() and
                "runtime error:" not in log_path.read_text(),
                "A sanitizer reported a server error.")

        # Restart only our version-2 server with targeted I/O failures.
        for operation, match in (("write", ".rpc-upload-"),
                                 ("close", ".rpc-upload-"),
                                 ("read", "read_failure.bin"),
                                 ("close", "read_failure.bin")):
            subprocess.run(["rpcinfo", "-d", str(PROGRAM), str(VERSION)], check=False)
            destination.write_bytes(b"old server bytes")
            fault_log_path = run / f"server-{operation}-{match.strip('.')}.log"
            with fault_log_path.open("w") as fault_log:
                server = subprocess.Popen(
                    [str(ROOT / "rpc_server")], cwd=server_node,
                    stdout=fault_log, stderr=subprocess.STDOUT,
                    env=fault_environment(operation, match))
                for _ in range(100):
                    require(server.poll() is None, "Fault injection server stopped.")
                    rows = service_rows()
                    if rows:
                        break
                    time.sleep(0.05)
                require(rows, "Fault injection server did not register.")
                fault_probe = RpcProbe(int(rows[0][3]))
                if match == ".rpc-upload-":
                    code, _ = fault_probe.upload("read_failure.bin", data=b"new bytes")
                else:
                    code, _, data, _ = fault_probe.download("read_failure.bin")
                    require(not data, "A failed server read returned file data.")
                require(code == IO_ERROR and destination.read_bytes() == b"old server bytes",
                        "Injected server I/O failure was reported as success.")
                require(not list(server_files.glob(".rpc-upload-*")),
                        "Injected server write failure left a staging file.")
                server.terminate()
                server.wait(timeout=5)
            require("AddressSanitizer" not in fault_log_path.read_text() and
                    "runtime error:" not in fault_log_path.read_text(),
                    "A sanitizer reported an injected server error.")
        passed_test("Injected server read, write, and close failures preserve completed files")

        client("QUIT\n", expected=1, contains=("RPC:",))
        passed_test("Unavailable server produces a clear connection failure")

        print(f"All {passed} test groups passed.")
        print(f"English transcripts and test files: {run}")
    finally:
        if server.poll() is None:
            server.terminate()
            try:
                server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=5)
        server_log.close()
        # Remove only the mapping created by this test; version 1 stays untouched.
        if registered:
            subprocess.run(["rpcinfo", "-d", str(PROGRAM), str(VERSION)], check=False)


if __name__ == "__main__":
    main()
