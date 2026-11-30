#!/usr/bin/env python3
"""Test the unmodified PW1 executables; run through tests/run_tests.sh.

The shell runner owns the background server and always cleans the copied build.
PW1 sanitizes path arguments to basenames rather than rejecting all separators.
These checks cover that behavior, not symlink isolation or authentication.
"""

import argparse
import hashlib
import os
from pathlib import Path
import socket
import struct
import subprocess
import time

MAGIC = 0x46545031
HEADER = struct.Struct("!IIQ256s64s")
CHUNK = 65536


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def receive_exact(stream, count):
    result = bytearray()
    while len(result) < count:
        block = stream.recv(count - len(result))
        if not block:
            raise AssertionError("Connection closed before the expected data arrived.")
        result.extend(block)
    return bytes(result)


def send_header(stream, command, name="", size=0):
    stream.sendall(HEADER.pack(MAGIC, command, size, name.encode("ascii"), b""))


def receive_header(stream, expected):
    magic, code, size, name, message = HEADER.unpack(receive_exact(stream, HEADER.size))
    require(magic == MAGIC, "Incorrect reply magic.")
    require(code == expected, f"Expected reply {expected}, received {code}: {message!r}")
    return size, name.split(b"\0", 1)[0], message.split(b"\0", 1)[0]


class Suite:
    def __init__(self, run, port, demo):
        self.run = run
        self.port = port
        self.demo = demo
        self.count = 0
        self.client_dir = run / "client_dir"
        self.server_dir = run / "server_dir"

    def passed(self, name):
        self.count += 1
        print(f"[PASS] {name}", flush=True)

    def connect(self):
        return socket.create_connection(("127.0.0.1", self.port), timeout=5)

    def wait_ready(self):
        for _ in range(100):
            log = (self.run / "server.log").read_text()
            if f"server listening on port {self.port}" in log:
                with self.connect():
                    return
            if "bind:" in log:
                raise RuntimeError("The selected port became busy before server startup.")
            time.sleep(0.05)
        raise RuntimeError("Server did not become ready within five seconds.")

    def client(self, commands, expected=()):
        result = subprocess.run(
            [str(self.run / "build/client"), "localhost", str(self.port)],
            cwd=self.client_dir, input=commands, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=20)
        with (self.run / "client.log").open("a") as log:
            log.write(f"Commands:\n{commands}Output:\n{result.stdout}\n")
        require(result.returncode == 0, f"Client process failed:\n{result.stdout}")
        for text in expected:
            require(text in result.stdout, f"Missing {text!r}:\n{result.stdout}")
        if self.demo:
            print(result.stdout, end="", flush=True)
        return result.stdout

    def integrity(self, left, right):
        # Use the requested external md5sum tool, then independently compare bytes.
        output = subprocess.check_output(["md5sum", str(left), str(right)], text=True)
        digests = [line.split()[0] for line in output.splitlines()]
        require(len(digests) == 2 and digests[0] == digests[1], "MD5 mismatch.")
        require(left.read_bytes() == right.read_bytes(), "Byte-for-byte mismatch.")
        require(digests[0] == hashlib.md5(left.read_bytes()).hexdigest(),
                "Unexpected md5sum output.")
        with (self.run / "md5.log").open("a") as log:
            log.write(output)
        print(output, end="", flush=True)

    def transfer(self, name, contents, upload_command="STOR", download_command="RETR"):
        local = self.client_dir / name
        remote = self.server_dir / name
        local.write_bytes(contents)
        self.client(f"{upload_command} {name}\nQUIT\n",
                    ("< 226 Transfer complete", "< 221 Goodbye"))
        self.integrity(local, remote)
        self.passed(f"{upload_command} {name}: {len(contents)} bytes")
        # Ensure downloading reconstructs a missing client copy.
        local.unlink()
        self.client(f"{download_command} {name}\nQUIT\n",
                    ("< 226 Transfer complete", "< 221 Goodbye"))
        self.integrity(remote, local)
        self.passed(f"{download_command} {name}: {len(contents)} bytes")

    def protocol_paths(self):
        outside = self.run / "secret.txt"
        outside.write_bytes(b"Private outside storage.\n")
        inside = self.server_dir / "secret.txt"
        inside.write_bytes(b"Public inside storage.\n")
        # Bypass client sanitization and verify the server independently strips paths.
        with self.connect() as stream:
            for name in ("../secret.txt", "/secret.txt", "..\\secret.txt"):
                send_header(stream, 2, name)
                size, _, _ = receive_header(stream, 150)
                require(receive_exact(stream, size) == inside.read_bytes(),
                        "A remote path read escaped server storage.")
                receive_header(stream, 226)
            send_header(stream, 3)
            receive_header(stream, 221)
        self.passed("Direct traversal downloads resolve only inside server storage")

        with self.connect() as stream:
            for name in ("../secret.txt", "/secret.txt", "..\\secret.txt"):
                data = b"Safe basename replacement.\n"
                send_header(stream, 1, name, len(data))
                receive_header(stream, 150)
                stream.sendall(data)
                receive_header(stream, 226)
                require(inside.read_bytes() == data, "Basename upload was not published.")
                require(outside.read_bytes() == b"Private outside storage.\n",
                        "A remote path write escaped server storage.")
            send_header(stream, 3)
            receive_header(stream, 221)
        self.passed("Direct traversal uploads preserve the outside file")

        with self.connect() as stream:
            for command in (1, 2):
                for name in ("..", "../", "/", "."):
                    send_header(stream, command, name)
                    receive_header(stream, 553)
            send_header(stream, 99)
            receive_header(stream, 502)
            send_header(stream, 3)
            receive_header(stream, 221)
        self.passed("Invalid basenames return 553; unknown wire commands return 502")

    def execute(self):
        self.wait_ready()
        self.passed("Server startup and client connection on a free TCP port")
        output = self.client("HELP\n?\nQUIT\n",
                             ("< 221 Goodbye", "[-] Disconnected."))
        require(output.count("Available commands:") == 3,
                "Startup help, HELP, or ? did not print the command list.")
        self.passed("HELP, ?, and graceful QUIT")
        self.client("EXIT\n", ("< 221 Goodbye", "[-] Disconnected."))
        self.passed("EXIT alias closes the session")

        self.transfer("empty.bin", b"")
        self.transfer("text.txt", b"Distributed Systems PW1: automated TCP tests.\n")
        self.transfer("exact_chunk.bin", os.urandom(CHUNK))
        self.transfer("exact_two_chunks.bin", os.urandom(CHUNK * 2))
        self.transfer("multiple_chunks.bin", os.urandom(262267), "PUT", "GET")

        # Both destinations start with longer content before the smaller replacement.
        local = self.client_dir / "overwrite.txt"
        remote = self.server_dir / "overwrite.txt"
        remote.write_bytes(b"old server bytes" * 1000)
        local.write_bytes(b"small\n")
        self.client("STOR overwrite.txt\nQUIT\n", ("< 226 Transfer complete",))
        self.integrity(local, remote)
        local.write_bytes(b"old client bytes" * 1000)
        self.client("RETR overwrite.txt\nQUIT\n", ("< 226 Transfer complete",))
        self.integrity(remote, local)
        require(local.stat().st_size == remote.stat().st_size == 6,
                "An overwrite retained stale trailing bytes.")
        self.passed("Smaller uploads and downloads replace old contents completely")

        self.client("RETR missing.txt\nSTOR missing_local.txt\nUNKNOWN\nSTOR\n"
                    "RETR\nRETR ../\nRETR /\nHELP\nQUIT\n",
                    ("< 550 File not found or access error", "Cannot open",
                     'Unknown command "UNKNOWN"', "Usage: STOR", "Usage: RETR",
                     "Invalid remote file name", "< 221 Goodbye"))
        require(not (self.client_dir / "missing.txt").exists(),
                "A missing remote file created local output.")
        self.passed("Missing files, invalid CLI commands, and invalid remote paths")

        self.protocol_paths()
        self.client("RETR text.txt\nQUIT\n",
                    ("< 226 Transfer complete", "< 221 Goodbye"))
        require(not list(self.run.rglob("*.part")), "Unexpected leftover staging files.")
        self.passed("Server remains operational after negative tests; staging is clean")
        print(f"All {self.count} test groups passed.", flush=True)

    def demonstration(self):
        self.wait_ready()
        (self.client_dir / "sample_note.txt").write_bytes(
            b"Distributed Systems PW1: demonstration upload.\n")
        (self.server_dir / "sample_binary.bin").write_bytes(os.urandom(262144))
        print("Upload, download, missing-file handling, and QUIT", flush=True)
        self.client("STOR sample_note.txt\nRETR sample_binary.bin\n"
                    "RETR missing.txt\nQUIT\n",
                    ("< 226 Transfer complete", "< 550 File not found or access error",
                     "< 221 Goodbye"))
        self.integrity(self.client_dir / "sample_note.txt",
                       self.server_dir / "sample_note.txt")
        self.integrity(self.server_dir / "sample_binary.bin",
                       self.client_dir / "sample_binary.bin")
        self.client("QUIT\n", ("< 221 Goodbye",))
        print("[PASS] Demonstration transfers and checksum verification", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run-dir", required=True, type=Path)
    parser.add_argument("--port", required=True, type=int)
    parser.add_argument("--demo", action="store_true")
    arguments = parser.parse_args()
    suite = Suite(arguments.run_dir.resolve(), arguments.port, arguments.demo)
    if arguments.demo:
        suite.demonstration()
    else:
        suite.execute()


if __name__ == "__main__":
    main()
