#!/usr/bin/env python3
"""Byte-exact oracle and integration checks for Practical Work 5."""
from pathlib import Path
from functools import reduce
import os
import random
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "longestpath"
checks = 0
configs = [(1, 1), (2, 1), (4, 2), (8, 4), (16, 4), (32, 7)]


def execute(command, ok=True, env=None):
    global checks
    result = subprocess.run([str(x) for x in command], capture_output=True,
                            timeout=60, env=env)
    assert result.returncode >= 0, ("Process terminated by signal", command, result.stderr)
    assert (result.returncode == 0) == ok, (command, result.returncode, result.stderr)
    assert b"AddressSanitizer" not in result.stderr, result.stderr
    assert b"runtime error:" not in result.stderr, result.stderr
    assert b"ThreadSanitizer: data race" not in result.stderr, result.stderr
    checks += 1
    return result


def oracle(files):
    paths = []
    for file in files:
        # Strip exactly one CR only before an actual LF. Preserve other bytes.
        raw = file.read_bytes()
        for line in raw.replace(b"\r\n", b"\n").split(b"\n"):
            if line:
                paths.append(line)
    if not paths:
        return b""
    maximum = reduce(lambda longest, path: max(longest, len(path)), paths, 0)
    return b"".join(str(maximum).encode() + b"\t" + path + b"\n"
                    for path in sorted(set(p for p in paths if len(p) == maximum)))


def verify(name, files, base):
    expected = oracle(files)
    output = base / ("out-" + name)
    output.mkdir()
    (output / "keep.txt").write_bytes(b"preserve")
    for m, r in reversed(configs):
        execute([BIN, m, r, output, *files])
        parts = sorted(output.glob("part-r-*"))
        assert len(parts) == r
        # MAX has exactly one owner, so all winners must share a single file.
        nonempty = [part.read_bytes() for part in parts if part.stat().st_size]
        assert len(nonempty) == bool(expected), (name, "partition ownership")
        assert b"".join(nonempty) == expected, (name, m, r, nonempty, expected)
        assert (output / "keep.txt").read_bytes() == b"preserve"
    print(f"PASS: {name} (1x1, 2x1, 4x2, 8x4, 16x4, 32x7)")


def main():
    global checks
    with tempfile.TemporaryDirectory(prefix="pw5-tests-") as directory:
        base = Path(directory)
        fixtures = {
            "empty": [b"", b""],
            "blank": [b"\n\r\n\n"],
            "single": [b"/one_path_no_newline"],
            "separate-files": [b"/abc", b"/def", b""],
            "ties-dedup": [b"/small\n/alpha/long-path\r\n",
                           b"/alpha/long-path\n/bravo/long-path\n"],
            "special": [b'/space tab\tquote"end\n', b"/other\tquote'path\n"],
            "utf8": ["/???\n/abcdef\n/??\n".encode()],
            "utf8-ties": ["/??\n/???\n/abcdef\n".encode()],
            "crlf": [b"/alpha\r\n/bravo\n/alpha\r\n"],
            "preserve-cr": [b"/abc\r", b"/abc\r\r\n"],
            "long-line": [b"/" + b"x" * 100000 + b"\n/short"],
            "duplicate-heavy": [(b"/same-longest\n" * 10000) + b"/short\n"],
            "ascending": [b"".join(b"/" + b"a" * i + b"\n" for i in range(1, 1001))],
            "descending": [b"".join(b"/" + b"a" * i + b"\n" for i in range(1000, 0, -1))],
        }
        rng = random.Random(5)
        fixtures["randomized"] = [
            b"".join(("/" + "".join(rng.choices("abc?? \t", k=rng.randrange(1, 50)))).encode()
                     + rng.choice([b"\n", b"\r\n"]) for _ in range(300))
            for _ in range(3)]
        all_files = {}
        for name, contents in fixtures.items():
            files = []
            for index, content in enumerate(contents):
                file = base / f"{name}-{index}.txt"
                file.write_bytes(content)
                files.append(file)
            all_files[name] = files
            verify(name, files, base)
        real_input = ROOT / "input/laptop1.txt"
        assert real_input.exists(), "Required laptop sample is missing"
        verify("laptop1", [real_input], base)

        source = all_files["single"][0]
        output = base / "invalid"
        for bad in ["0", "-1", "", "2junk", "abc", "2147483648", "999999999999999999999"]:
            execute([BIN, bad, 2, output, source], ok=False)
            execute([BIN, 2, bad, output, source], ok=False)
        execute([BIN, 1, 1, output], ok=False)
        execute([BIN, 1, 1, output, base / "missing"], ok=False)
        execute([BIN, 1, 1, source, source], ok=False)
        execute([BIN, 1, 1, output, base], ok=False)
        nul = base / "nul"
        nul.write_bytes(b"/visible\0hidden\n")
        execute([BIN, 1, 1, output, nul], ok=False)
        unreadable = base / "unreadable"
        unreadable.write_bytes(b"/secret")
        unreadable.chmod(0)
        try:
            if os.geteuid():
                execute([BIN, 1, 1, output, unreadable], ok=False)
            else:
                print("SKIP: unreadable-file permissions (running as root)")
        finally:
            unreadable.chmod(0o600)

        # Support the same compiler/sanitizer flags as the application build.
        cc = shlex.split(os.environ.get("CC", "gcc"))
        cflags = shlex.split(os.environ.get("CFLAGS", "-std=c11 -Wall -Wextra -Werror -O2"))
        ldflags = shlex.split(os.environ.get("LDFLAGS", ""))
        harness = base / "repeated-runs"
        execute(cc + cflags + ["-pthread", ROOT / "tests/repeated_runs.c",
                ROOT / "src/mapreduce.c", "-Wl,--wrap=mr_emit", "-o", harness] + ldflags)
        execute([harness, "repeat", all_files["ascending"][0], source, base / "repeated"])
        assert b"".join(p.read_bytes() for p in sorted((base / "repeated").glob("part-r-*"))) == oracle([source])
        concurrent = base / "concurrent"
        execute([harness, "concurrent", all_files["ascending"][0], source, concurrent])
        for suffix, inputs in [("-a", all_files["ascending"]), ("-b", [source])]:
            parts = sorted(Path(str(concurrent) + suffix).glob("part-r-*"))
            assert b"".join(part.read_bytes() for part in parts) == oracle(inputs)
        for mode in ["zero", "null", "bad-mappers", "bad-reducers"]:
            execute([harness, mode, source, source, base / "bad-api"], ok=False)

        # Preloading allocation interceptors conflicts with sanitizer runtimes.
        if not any("sanitize" in flag for flag in cflags):
            library = base / "io-faults.so"
            execute(cc + ["-std=c11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC",
                    ROOT / "tests/io_faults.c", "-ldl", "-o", library])
            for fault in ["calloc", "realloc", "strdup", "pthread_create", "output-open", "close", "output-close", "reducer-create"]:
                env = dict(os.environ, LD_PRELOAD=str(library), PW5_FAULT=fault)
                execute([BIN, 1, 1, output, source], ok=False, env=env)
        else:
            print("SKIP: preload fault injection during sanitizer run")
        print("PASS: invalid CLI/API, I/O errors, repeated/concurrent runs, emission counts")
    print(f"All {checks} checks passed.")


if __name__ == "__main__":
    main()
