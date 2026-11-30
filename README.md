# Distributed Systems Practical Works

C implementations of file transfer for a university Distributed Systems course,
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
│   ├── 01.tcp.file.transfer.tex
│   └── 01.tcp.file.transfer.pdf
└── pw2_rpc/                      # SunRPC / ONC RPC File Transfer
    ├── client.c
    ├── server.c
    ├── file_utils.h
    ├── filetransfer.x
    ├── Makefile
    └── tests/
```

Build products, generated RPC code, runtime storage, and temporary test runs are
excluded from version control. LaTeX sources and final PDF reports are retained.

## Prerequisites

Run these commands in Ubuntu/WSL:

```bash
sudo apt-get update
sudo apt-get install build-essential rpcsvc-proto libtirpc-dev rpcbind python3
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

## Cleanup

```bash
cd ~/DS
make -C pw1_tcp clean
make -C pw2_rpc clean
```

PW2's next build regenerates `filetransfer.h`, `filetransfer_clnt.c`,
`filetransfer_svc.c`, and `filetransfer_xdr.c` from `filetransfer.x`.
Do not edit those generated files manually.

The clean targets retain runtime data and test transcripts. Remove those only
when they are no longer needed. Keep `*.tex` sources and final `*.pdf` reports.
