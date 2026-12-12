# Practical Work 5: The Longest Path

C11 and POSIX-thread MapReduce finds every distinct full path tied at the
maximum byte length across one or more laptop listings. Paths retain spaces,
tabs, quotes, and UTF-8 bytes; LF and CRLF records are supported.

## Build and run

Requires GCC, GNU Make, Bash, and Python 3 on Ubuntu/WSL.

```bash
cd ~/DS/pw5_longest_path
make
./longestpath 4 2 output input/laptop1.txt
cat output/part-r-*
```

CLI: `./longestpath <num_mappers> <num_reducers> <output_dir> <input_file1> [input_file2 ...]`.
Each nonempty input line is one path. Length is measured in bytes, not Unicode
characters or directory depth. Output rows contain length, a tab, and the full
path. All ties are deduplicated and sorted bytewise. Empty inputs produce empty
partition files. Use a dedicated output directory: numeric partition files from
previous runs are replaced. All candidates share the key MAX, so one reducer
writes results and the other partitions are empty.

The included laptop1.txt is approximately 4.6 MiB and contains 85,564 records.
The saved output contains one longest path of 207 bytes.

## Automated tests

```bash
bash tests/run_tests.sh
```

The suite checks 132 cases against a Python functools.reduce byte oracle across
1x1, 2x1, 4x2, 8x4, 16x4, and 32x7 thread configurations. The permissions check
is skipped as root. Tests clean the binary and output partitions on exit;
run `make` and the sample command again to regenerate the saved output.
Previous ASan/LSan/UBSan and ThreadSanitizer runs passed 123 applicable checks
each; preload fault injection runs separately. UTF-8-named fixtures currently
contain ASCII placeholders, so they do not establish non-ASCII test coverage.

## Report and cleanup

The report source is [05.longest.path.tex](report/05.longest.path.tex) and the
compiled report is [05.longest.path.pdf](report/05.longest.path.pdf).

`make clean` removes the executable, objects, and output partitions. The input
listing, sources, tests, and final report files are retained. Keep the sample
input and verified output partitions in version control.
