# 03 - Build, run and test (step by step)

What was run where:

| Platform | Status |
|---|---|
| Ubuntu 24.04, gcc 13.3 | **Every command below was run** by the author of this change; results are quoted in the README and in `docs/results/`. |
| Ubuntu 24.04, clang 18.1 | Build and `make test` run. The sanitizer build with clang could not be run here (the sandbox has no clang sanitizer runtime), so it is only exercised by CI. |
| macOS on Apple Silicon (M4) | **Not run.** There was no Mac available. The code uses only POSIX calls and no OpenSSL, and the CI workflow builds and tests on `macos-latest` (Apple Silicon). The macOS steps below are what should work; if one does not, that is a bug to report. |

## 0. What you need

| Tool | Why | Check |
|---|---|---|
| a C11 compiler (`gcc` or `clang`) | build | `cc --version` |
| `make` | build and test | `make --version` |
| `python3` (3.8 or newer, standard library only) | two of the tests are Python scripts | `python3 --version` |
| `git` 2.29 or newer | **optional**: only used by `tests/py_vs_git.py` as the reference implementation. Without it that test prints `SKIP` and the rest still runs. | `git --version` |

You do **not** need OpenSSL, pkg-config or any package from a package manager
for building. (The original course code linked `-lcrypto` but never used it;
SHA-256 is implemented in `src/sha256.c`.)

### Ubuntu 24.04

```bash
sudo apt update
sudo apt install build-essential python3 git      # gcc, make, python3, git
# optional: clang
sudo apt install clang
```

### macOS (Apple Silicon M4)

```bash
xcode-select --install          # compiler (clang), make, git and python3, from Apple's Command Line Tools
cc --version                    # should print "Apple clang version ..."
python3 --version
```

Nothing else is required, and Homebrew is not needed. If you want a newer git
for the differential test: `brew install git`.

## 1. Get the code

```bash
git clone https://github.com/Saatwik-V/minigit-c.git
cd minigit-c
git checkout improve/resume-ready      # until the pull request is merged
```

## 2. Build

```bash
make
```

Expected: a list of `cc ... -c src/xxx.c` lines and no warnings (the build uses
`-Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Werror`, so any warning
would fail the build). Result: `build/minigit`.

```bash
./build/minigit --version        # minigit 1.0.0
./build/minigit help             # list of commands
```

Choose another compiler: `make CC=clang` (or `make CC=gcc`). Remove everything
built: `make clean`.

## 3. Install (optional)

```bash
make install PREFIX=$HOME/.local          # puts minigit in $HOME/.local/bin
export PATH="$HOME/.local/bin:$PATH"      # add this line to ~/.zshrc or ~/.bashrc
minigit --version
```

The default `PREFIX` is `/usr/local` (needs `sudo`). `DESTDIR` is supported for packaging.

## 4. Try it by hand (five minutes)

```bash
mkdir /tmp/try && cd /tmp/try
export MINIGIT=/full/path/to/minigit-c/build/minigit        # or use the installed "minigit"
alias minigit="$MINIGIT"

minigit init
echo "hello" > a.txt
minigit status                      # a.txt is untracked
minigit add a.txt
minigit commit -m "first"
minigit log
minigit checkout -b feature
echo "more" >> a.txt
minigit diff
minigit add a.txt && minigit commit -m "more"
minigit checkout main
minigit merge feature               # fast-forward
minigit fsck
```

Set `MINIGIT_AUTHOR="Your Name <you@example.org>"` to choose who the commits are
by (default is `minigit user <minigit@localhost>`). `MINIGIT_DATE=<unix seconds>`
fixes the commit time, which makes commit ids reproducible.

### The scripted tour

```bash
make demo
```

Runs `scripts/demo.sh` in a temporary directory: init, add, commit, branch,
diff, a clean merge, a conflicting merge (resolved and aborted), tags, fsck, gc.
Fixed author and times make the output identical on every run; a saved copy is in
[`docs/results/demo.txt`](results/demo.txt).

## 5. Test

```bash
make test
```

This runs three groups in order and stops at the first failure:

| Group | Files | What it checks |
|---|---|---|
| Unit tests (C) | `tests/test_*.c`, 13 programs | each module alone: SHA-256 against the FIPS 180-4 vectors, object store, tree/index/commit parsers (including malformed input), refs, ignore rules, status, checkout engine, diff, merge, fsck/gc, and `test_fuzz.c` (random round-trips and parser fuzzing) |
| Integration tests (shell) | `tests/it_*.sh`, 5 scripts | the real command line, end to end: exit codes, messages, a whole branch/merge/gc story |
| Python tests | `tests/py_*.py`, 2 scripts | `py_vs_git.py`: same content in minigit and in real Git must give the same object ids, diffs and merge results. `py_model_fuzz.py`: random operation sequences checked against a model |

Each program prints one summary line such as `test_tree 62 checks, 0 failed`.
The exact counts from the last run are in the README (section "Tests") and in
[02-what-changed.md](02-what-changed.md).

Run one test only:

```bash
make build/test_merge && ./build/test_merge             # one unit test
MINIGIT=$PWD/build/minigit bash tests/it_merge.sh        # one integration script
MINIGIT=$PWD/build/minigit python3 tests/py_vs_git.py    # differential test
MG_SEED=7 MG_ROUNDS=50 MINIGIT=$PWD/build/minigit python3 tests/py_vs_git.py   # other random inputs
MG_SEED=7 ./build/test_fuzz                              # replay a C fuzz seed
MG_FUZZ_ITERS=20000 ./build/test_fuzz                    # a longer fuzz run
MG_SEED=3 MG_STEPS=300 MG_RUNS=10 MINIGIT=$PWD/build/minigit python3 tests/py_model_fuzz.py
MINIGIT_TEST_VERBOSE=1 ./build/test_merge                # show the library's error messages that the tests provoke on purpose
```

### With sanitizers (finds memory bugs)

```bash
make test-asan
```

Rebuilds everything into `build-asan/` with AddressSanitizer (out-of-bounds
access, use-after-free, memory leaks) and UndefinedBehaviorSanitizer (signed
overflow, bad shifts, null dereference...) and runs the whole suite again,
including the Python tests against the sanitized binary. It takes about one
minute. Any report from a sanitizer aborts the test.

(Leak detection is a Linux feature: LeakSanitizer is not available on Apple
Silicon, so on a Mac `make test-asan` is expected to check memory errors and
undefined behaviour but not leaks; this has not been run on a Mac. CI runs the
leak-checking version on Linux.)

### Do the tests actually catch bugs? (mutation check)

```bash
python3 scripts/mutation-check.py
```

Copies the code to a temporary directory, introduces one deliberate bug at a
time (a wrong SHA-256 constant, ignoring the `/` in tree ordering, merging
conflicts silently, a gc that forgets staged files, ...) and checks that the
suite fails each time. Takes about three minutes. A saved run is in
[`docs/results/mutation-check.txt`](results/mutation-check.txt).

### Secret scan

```bash
bash scripts/check-no-secrets.sh
```

Offline grep for key files and well-known key formats in every file git tracks.
CI runs it on each push.

## 6. Continuous integration

`.github/workflows/ci.yml` runs on every push and pull request:

* `test`: Ubuntu 24.04 and macOS 14 (Apple Silicon) times gcc and clang: `make`,
  `make test`, `make install` into a temporary prefix, `make demo`.
* `sanitizers`: `make test-asan` with gcc and with clang on Ubuntu.
* `secrets`: `scripts/check-no-secrets.sh`.

GitHub Actions could not be run from the environment where this change was
developed, so the workflow file has been checked for valid YAML, and every
command in it was run locally on Ubuntu, but the workflow itself has not run.

## 7. Troubleshooting

| Symptom | Fix |
|---|---|
| `make: cc: command not found` | install a compiler (see section 0) |
| `python3: command not found` | install python3; or run only the C and shell tests: `make test-unit test-integration` |
| `py_vs_git.py: SKIP` | git is missing or older than 2.29; harmless |
| A warning that stops the build on a very new compiler | build once with `make WERROR=` to see it, then please report it |
| `not a minigit repository` | you are outside a directory that has `.minigit`; run `minigit init` |
| `error: ... has local modifications that would be overwritten` | checkout/merge refused to destroy your edits; commit them or put them back first |
| `another minigit command is running (or crashed)` | a previous command died while holding the lock; if no minigit is running, delete `.minigit/lock` |
