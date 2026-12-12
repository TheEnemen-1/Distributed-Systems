# Distributed Systems Practical Works

C implementations of file transfer and MapReduce for a university Distributed Systems course,
developed on Ubuntu/WSL.

## Layout

```text
DS/
├── README.md
├── .gitignore
├── pw1_tcp/                      # TCP Socket File Transfer
│   ├── client.c
│   ├── server.c
│   ├── protocol.h
│   ├── Makefile
│   └── report/
│       ├── 01.tcp.file.transfer.tex
│       └── 01.tcp.file.transfer.pdf
├── pw2_rpc/                      # SunRPC / ONC RPC File Transfer
│   ├── client.c
│   ├── server.c
│   ├── file_utils.h
│   ├── filetransfer.x
│   ├── Makefile
│   ├── tests/
│   └── report/
│       ├── 02.rpc.file.transfer.tex
│       └── 02.rpc.file.transfer.pdf
├── pw3_mpi/                      # MPI File Transfer
│   ├── mpi_file_transfer.c
│   ├── Makefile
│   ├── tests/
│   └── report/
│       ├── 03.mpi.file.transfer.tex
│       └── 03.mpi.file.transfer.pdf
├── pw4_wordcount/                # Practical Work 4: Word Count (MapReduce)
│   ├── src/
│   ├── input/
│   ├── tests/
│   ├── Makefile
│   └── report/
│       ├── 04.word.count.tex
│       └── 04.word.count.pdf
└── pw5_longest_path/             # The Longest Path (MapReduce)
    ├── src/
    ├── input/
    ├── output/
    ├── tests/
    ├── Makefile
    ├── README.md
    └── report/
        ├── 05.longest.path.tex
        └── 05.longest.path.pdf
```

Build products, generated RPC code, runtime storage, and temporary test runs are
excluded from version control. LaTeX sources and final PDF reports are retained.

## Prerequisites

Run these commands in Ubuntu/WSL:

```bash
sudo apt-get update
sudo apt-get install build-essential rpcsvc-proto libtirpc-dev rpcbind python3 \
    openmpi-bin libopenmpi-dev
```

PW2 requires GNU Make 4.3 or later, available on Ubuntu 22.04 and later.
Run all commands below from `~/DS` unless otherwise indicated.

## PW1: TCP Socket File Transfer

Build:

```bash
cd ~/DS/pw1_tcp
make
```

Start the server in terminal 1:

```bash
cd ~/DS/pw1_tcp
./server 2121 server_dir
```

Start the client in terminal 2. Its working directory holds local transfer files:

```bash
cd ~/DS/pw1_tcp
mkdir -p client_dir
printf 'Distributed Systems: TCP file transfer.\n' > client_dir/sample.txt
cd client_dir
../client localhost 2121
```

At the client prompt, enter:

```text
STOR sample.txt
RETR sample.txt
QUIT
```

Verify the copies from `~/DS/pw1_tcp`:

```bash
md5sum client_dir/sample.txt server_dir/sample.txt
```

PW1 has no automated test suite. Its report contains the implementation and
experimental results.

## PW2: SunRPC / ONC RPC File Transfer

Build and start the RPC registry:

```bash
cd ~/DS/pw2_rpc
make
sudo service rpcbind start
```

Start the server in terminal 1:

```bash
cd ~/DS/pw2_rpc
./rpc_server
```

Start the client in terminal 2:

```bash
cd ~/DS/pw2_rpc
./rpc_client localhost
```

The client supports `STOR <filename>`, `RETR <filename>`, `HELP`, and `QUIT`.
Uploads normally read from `client_dir/`; an explicit local upload path is also
accepted. Downloads are saved in `client_dir/`. The server uses `server_dir/`.
The programs create missing storage directories when a transfer needs them.

The service uses TCP, program number `0x20000001`, and version `2`.
It is intended for one active client in a trusted laboratory environment.
Run only one server instance for that program/version.

### Automated tests

Stop a manually started version-2 server before running the tests:

```bash
cd ~/DS/pw2_rpc
sudo service rpcbind start
bash tests/run_tests.sh
```

Equivalent Make target: `make test`. The script performs a clean build and checks
uploads, downloads, MD5 integrity, empty and exact-chunk files, invalid requests,
path validation, and injected I/O failures. A successful non-root run ends with
`All 30 test groups passed.` The permissions test is skipped when run as root.

For a compact English transcript suitable for screenshots:

```bash
bash tests/demo.sh
```

Both scripts isolate their runtime files under `pw2_rpc/.test-runs/`.

Optional AddressSanitizer and UndefinedBehaviorSanitizer checks:

```bash
PW2_SANITIZE=1 bash tests/run_tests.sh
make clean
make
```

The sanitizer run uses `tests/lsan.supp` to suppress an observed allocation leak
inside the installed libtirpc constructor when service lookup fails. Application
RPC reply allocations remain checked.

## PW3: MPI File Transfer

Build with Open MPI's `mpicc` compiler wrapper:

```bash
cd ~/DS/pw3_mpi
make
```

Run the self-contained demo:

```bash
mpirun -np 2 ./mpi_ft
```

Rank 0 serves the client ranks. Each client generates, uploads, and downloads
four rank-specific files, including empty and exact-chunk inputs. For three
concurrent clients, run `mpirun --oversubscribe -np 4 ./mpi_ft`.

Run uploads and downloads as separate MPI jobs. These examples use a file
created by the demo:

```bash
mpirun -np 2 ./mpi_ft STOR demo_rank_1_case_1.bin
mpirun -np 2 ./mpi_ft RETR demo_rank_1_case_1.bin
```

The CLI accepts `STOR <filename>` and `RETR <filename>`, with `PUT` and `GET`
as aliases. Filenames must be basenames without directory paths. Uploads read
from `client_dir/`; downloads are saved there. The server uses `server_dir/`.
Missing storage directories are created automatically. Transfers use 32,768-byte
binary chunks and unique staging files with atomic publication.

### Automated tests

```bash
cd ~/DS/pw3_mpi
bash tests/run_tests.sh
```

Equivalent Make target: `make test`. All 29/29 regression checks pass, covering
MD5 integrity, boundary sizes, aliases, smaller-file overwrites, concurrent
clients, invalid requests, and injected I/O failures. A successful run ends with
`All 29 regression checks passed (100%).` The script builds isolated copies under
`pw3_mpi/.test-runs/` and removes its generated files through an exit trap.
Verification uses local TCP loopback on Ubuntu/WSL.

The [LaTeX report](pw3_mpi/report/03.mpi.file.transfer.tex) and
[compiled PDF](pw3_mpi/report/03.mpi.file.transfer.pdf) describe the protocol,
implementation, and verification results.

## PW4: Word Count (MapReduce)

Build and run:

`pw4_wordcount/` implements an in-memory C MapReduce engine with pthreads.

```bash
cd ~/DS/pw4_wordcount
make
./wordcount input/sample1.txt output 4 2
cat output/part-r-* | sort
make clean
```

Mapper and reducer counts default to 4 and 2. Words are ASCII alphanumeric runs,
normalized to lowercase; punctuation and hyphens separate words. Long words
are preserved. Empty input produces one empty file per reducer.

The engine advances input splits to whitespace boundaries. Parallel mappers
emit copied key/value pairs into DJB2 hash partitions guarded by separate
mutexes. After all mappers join, parallel reducers sort independent partitions,
group keys, and write sorted tab-separated word/count rows to part-r-00000,
etc. Counts use size_t. Successful runs free all engine memory and locks.

The output directory is created if needed. Previous numeric part-r-* files
are replaced; unrelated files are preserved. Use dedicated output directories;
concurrent processes must use separate directories. Calls to mr_run are
serialized, and callbacks must not call it recursively. Input must be seekable
text without NUL bytes. Memory use scales with the input and emitted pairs.
Failures in allocation, I/O, or threading terminate with an error.

### Automated tests

```bash
cd ~/DS/pw4_wordcount
bash tests/run_tests.sh
```

The runner cleans build artifacts on exit. All 46 regression checks must pass.

Builds enable -std=c11 -Wall -Wextra -Werror. Tests require Bash, Make, a C
compiler, and Python 3. Exact sample counts and generated edge fixtures run with
1x1, 4x2, and 8x4 mapper/reducer configurations. Tests also verify sorted unique
partitions, stale partition cleanup, invalid counts, and I/O errors. Temporary
test directories are removed automatically.

Optional memory and undefined-behavior checks:

```bash
make clean
make CFLAGS='-std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie' LDFLAGS='-fsanitize=address,undefined -no-pie'
ASAN_OPTIONS=detect_leaks=1 python3 tests/test_wordcount.py
make clean
```

## PW5: The Longest Path (MapReduce)

Find all distinct paths tied at the maximum byte length across laptop listings.

```bash
cd ~/DS/pw5_longest_path
make
bash tests/run_tests.sh
make
./longestpath 4 2 output input/laptop1.txt
```

The test runner cleans generated output on exit; the final command regenerates
it. The included listing has 85,564 paths and one longest path of 207 bytes.
See [PW5 instructions](pw5_longest_path/README.md), the
[LaTeX report](pw5_longest_path/report/05.longest.path.tex), and the
[compiled PDF](pw5_longest_path/report/05.longest.path.pdf).

## Cleanup

```bash
cd ~/DS
make -C pw1_tcp clean
make -C pw2_rpc clean
make -C pw3_mpi clean
make -C pw4_wordcount clean
```

PW2's next build regenerates `filetransfer.h`, `filetransfer_clnt.c`,
`filetransfer_svc.c`, and `filetransfer_xdr.c` from `filetransfer.x`.
Do not edit those generated files manually.

The clean targets retain runtime data and test transcripts. Remove those only
when they are no longer needed. Keep `*.tex` sources and final `*.pdf` reports.
