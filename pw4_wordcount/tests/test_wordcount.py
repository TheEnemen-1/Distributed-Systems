"""Practical Work 4 regression tests."""
from pathlib import Path
from collections import Counter
import random
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
checks = 0

def run(source, output, m=4, r=2, ok=True):
    p = subprocess.run([str(ROOT / "wordcount"), str(source), str(output), str(m), str(r)],
                       capture_output=True, text=True, timeout=30)
    assert "AddressSanitizer" not in p.stderr and "runtime error:" not in p.stderr, p.stderr
    assert (p.returncode == 0) == ok, (p.returncode, p.stderr)

with tempfile.TemporaryDirectory(prefix="pw4-wordcount-") as directory:
    base = Path(directory)
    cases = [
        ("sample1", ROOT / "input/sample1.txt",
         dict(three=2, witches=1, watch=2, swatch=2, watches=2, which=2, witch=1)),
        ("sample2", ROOT / "input/sample2.txt",
         dict(three=2, swiss=5, witch=4, bitches=2, which=4, wished=1, to=3,
              be=2, switched=2, watch=4, swatch=2, switches=1, bitch=2, wishes=2, a=1, switch=1))]
    fixtures = {
        "empty": ("", {}),
        "single-no-newline": ("Word", {"word": 1}),
        "tiny": ("a b", {"a": 1, "b": 1}),
        "whitespace": (" \t\r\n ", {}),
        "punctuation-case": ("SWISS,Swiss! witch-bitch WATCH.watch 42",
                             dict(swiss=2, witch=1, bitch=1, watch=2, **{"42": 1})),
        "long-words": ("A" * 4096 + "-" + "a" * 4096, {"a" * 4096: 2}),
        "long-line": (("Alpha beta,gamma-delta " * 2000).rstrip(),
                      dict(alpha=2000, beta=2000, gamma=2000, delta=2000))}
    rng = random.Random(4)
    text = "".join(rng.choice(["ALPHA", "Beta", "gamma", "42"]) +
                   rng.choice([" ", "-", "\n", "\t", "!!!"]) for _ in range(3000))
    fixtures["randomized"] = (text, dict(Counter(re.findall(r"[a-z0-9]+", text.lower()))))
    for name, (text, expected) in fixtures.items():
        source = base / (name + ".txt")
        source.write_text(text)
        cases.append((name, source, expected))
    for name, source, expected in cases:
        output = base / name
        output.mkdir()
        (output / "keep.txt").write_text("preserved")
        previous = None
        for m, r in [(8, 4), (4, 2), (1, 1)]:
            run(source, output, m, r)
            parts = sorted(output.glob("part-r-*"))
            assert len(parts) == r, (name, "partition count")
            actual = {}
            for part in parts:
                keys = []
                for row in part.read_text().splitlines():
                    key, value = row.split("\t")
                    assert key not in actual, (name, "duplicate key")
                    actual[key] = int(value)
                    keys.append(key)
                assert keys == sorted(keys), (name, "sort order")
            assert actual == expected, (name, m, r, actual, expected)
            assert previous is None or actual == previous
            assert (output / "keep.txt").read_text() == "preserved"
            previous = actual
            checks += 1
        print(f"PASS: {name} (1x1, 4x2, 8x4)")
    source = ROOT / "input/sample1.txt"
    for invalid in ["0", "-1", "abc", "2junk", "", "9999999999999999999999"]:
        run(source, base / "invalid", invalid, 2, False)
        run(source, base / "invalid", 2, invalid, False)
        checks += 2
    run(base / "missing", base / "invalid", ok=False)
    blocker = base / "blocker"
    blocker.write_text("file")
    run(source, blocker, ok=False)
    nul = base / "nul"
    nul.write_bytes(b"word\0hidden")
    run(nul, base / "invalid", ok=False)
    checks += 3
    p = subprocess.run([str(ROOT / "wordcount"), str(source), str(base / "defaults")],
                       capture_output=True, timeout=30)
    assert p.returncode == 0
    assert len(list((base / "defaults").glob("part-r-*"))) == 2
    checks += 1
    print("PASS: invalid arguments, I/O failures, NUL input, and defaults")
print(f"All {checks} regression checks passed.")
