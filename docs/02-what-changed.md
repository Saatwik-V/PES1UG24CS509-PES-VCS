# 02 - What changed, and why

Everything here happened on branch `improve/resume-ready`, starting from `main`
at commit `a0f2709`. Each commit builds and passes its tests on its own (each
milestone was verified in a clean checkout with both gcc and clang). Hashes are
the real ones; use `git show <hash>` to see any of them.

Before reading the commit list, the short version:

| Before | After |
|---|---|
| 5 commands (`init add status commit log`), `status` was a stub | 15 commands, real three-way `status`, `.minigitignore`, `branch`, `tag`, `checkout`, `diff`, `merge`, `fsck`, `gc`, `cat-file`, `ls-files`, `rev-parse`, `log` options |
| 1 shell script that never failed, 2 small C tests | 13 C unit-test programs, 5 shell integration scripts, 2 Python test scripts; ~74,000 checks per run |
| memory-unsafe parsing, crashes on valid input (see the gap analysis) | strict parsers, no fixed-size buffers, clean under ASan/UBSan |
| no CI, no docs besides the course README | CI workflow, secret scan, 6 documents, scripted demo |
| depends on `-lcrypto` (unused) | no dependencies |

## Commit by commit

### `ca45553` docs: add gap analysis of the original course project

* **What:** [`docs/00-gap-analysis.md`](00-gap-analysis.md), written before any code was touched: 20 findings with evidence.
* **Why:** a change list is only meaningful against a baseline. This one fixes the baseline.

### `916a509` chore: remove tracked .DS_Store, add .gitignore, move course report

* **Files:** `.gitignore` (new), `.DS_Store` (removed from git), `report.pdf` and `screenshots/` moved to `docs/course-report/`, the original README kept as `docs/course-report/README.md` with a note.
* **Why:** macOS junk should never be tracked; `.gitignore` covers build output, secrets (`.env*`, keys), editor and OS files. The course report is part of the story and stays, but not in the project root.

### `96601df` refactor: rename project from PES-VCS/pes to minigit

* **Files:** `pes.c` -> `main.c`, `pes.h` -> `minigit.h`, `Makefile`, tests, banner SVGs.
* **Why:** a project name that stands on its own. Binary `minigit`, directory `.minigit`. Also a build that is clean under `-Wall -Wextra -Wpedantic -Werror` (the original did not compile with `-pedantic`: implicit declarations of `mkstemp` and `O_DIRECTORY`).
* **Incompatibility to know:** a repository created by the old `pes` (`.pes/`) is not read by `minigit`.

### `99c5f05` fix: rewrite object store, trees, index, commits and CLI core with strict parsing; real status

The big one. Fixes gap-analysis findings 1-9, 11-15 and 19.

* **Files:** `src/object.c`, `tree.c`, `index.c`, `commit.c`, `refs.c`, `repo.c`, `ignore.c`, `workdir.c`, `util.c`, `sha256.c`, `main.c`, `cmd_core.c`, `cmdutil.c`; tests `tests/test_*.c`, `tests/it_core.sh`, `tests/lib.sh`.
* **Why, in order of importance:**
  1. *Memory safety.* `commit_parse` read past the end of its buffer; trees overflowed at 1024 entries; 5.6 MB structs lived on the stack. All parsers are now length-bounded and strict (they reject anything they could not have written), all arrays are heap-allocated and grow.
  2. *Correctness.* Index lines carry the path as "rest of the line" (spaces work); symlinks are stored as links; `add` normalises paths and refuses anything outside the repository; trees are sorted like Git so ids match real Git; commit messages are not truncated.
  3. *Real `status`.* Compares HEAD, index and working tree; recurses into directories; applies `.minigitignore`.
  4. *Useful exit codes* (0 ok, 1 failure, 2 usage); `commit` with nothing staged now fails (use `--allow-empty`).
  5. *Crash safety.* Every file is written by temp file + fsync + rename.
  6. *No OpenSSL.* SHA-256 is self-contained (`-lcrypto` was never used).
  7. `cat-file`, `ls-files`, `rev-parse`, `log --oneline/--parents/--all/-n`, revision syntax (`HEAD~2`, `main^2`, unique hash prefixes).
* **Tests added:** unit tests for sha256, object, tree, index, commit, refs, ignore, workdir; `it_core.sh`.

### `8dc84b9` feat: branch, tag and checkout

* **Files:** `src/cmd_branch.c`, `switch.c`, `history.c`; `tests/test_switch.c`, `tests/it_branching.sh`.
* **Why:** a version control system without branches is a backup tool. `checkout` is the interesting part: `workdir_switch` plans before it acts and refuses to touch dirty, staged or untracked files that are in the way (explained in [01, section 6](01-overview-and-architecture.md#6-how-checkout-rewrites-the-working-tree)).

### `1822246` feat: diff (Myers algorithm) with unified output

* **Files:** `src/diff.c`, `cmd_diff.c`; `tests/test_diff.c`, `tests/it_diff.sh`.
* **Why:** you cannot review a change without a diff, and it is the base of merge. Myers O(ND) with prefix/suffix trimming and a memory cap; output is Git's unified format ([01, section 7](01-overview-and-architecture.md#7-how-diff-works)).

### `fc153c5` feat: merge (fast-forward and three-way) with conflict markers, resolve and abort

* **Files:** `src/merge.c`, `cmd_merge.c`, `history.c`; `tests/test_merge.c`, `tests/it_merge.sh`.
* **Why:** merge is what makes branches worth having. Merge base by ancestor search, per-path rules for trees, diff3 for text, conflict markers, the `MERGE_HEAD` state, `add` to resolve, `merge --abort` ([01, section 8](01-overview-and-architecture.md#8-how-merge-works)).

### `7a67480` feat: fsck and gc

* **Files:** `src/reach.c`, `fsck.c`, `gc.c`, `cmd_maint.c`; `tests/test_fsck_gc.c`, `tests/it_maint.sh`.
* **Why:** an object store that only grows needs a way to be verified and cleaned. Mark and sweep with safety rules (index is a root; refuse to sweep an inconsistent graph; lock held) ([01, sections 9-10](01-overview-and-architecture.md#9-how-gc-decides-what-is-garbage)).

### `2dfa456` fix(merge): free the empty base buffer overwritten when a base blob exists

* **Found by:** LeakSanitizer in the first full `make test-asan`.
* **Why:** one byte leaked per merged file. Small, but it is the reason leak checking is part of the suite.

### `c7f4605` fix: file replaced by a directory, and non-canonical tree modes

* **Found by:** the new differential test (`add .` failed when a tracked file became a directory) and the fuzzer (`040000` mode accepted).
* **Files:** `src/cmd_core.c`, `workdir.c`, `tree.c`; regression tests in `tests/it_core.sh`, `test_tree.c`, `test_workdir.c`.
* **Why:** real bugs, found by tests written to find bugs.

### `7559b08` test: differential test against real Git, model-based CLI fuzz, C property fuzz

* **Files:** `tests/py_vs_git.py`, `tests/py_model_fuzz.py`, `tests/test_fuzz.c`.
* **Why:** the strongest claim this project can make is "checked against the real thing". See [03](03-build-run-test.md) for how to run them.

### `61cdd64` fix(refs): make path building safe under gcc -O3 -Werror

* **Why:** found when trying the build at every optimisation level (`-O0` to `-O3`, `-Os`, both compilers). A strict-warning build must be strict at every level, or CI on a different compiler breaks.

### `e17e516` chore: CI workflow, secret scan, demo script, mutation check

* **Files:** `.github/workflows/ci.yml`, `scripts/check-no-secrets.sh`, `scripts/demo.sh`, `scripts/mutation-check.py`, `Makefile` (demo target), `docs/results/demo.txt`.
* **Why:** a project that is not run automatically rots. The secret scan makes "no keys in git" a checked property instead of a promise.

### Final documentation commit(s)

* **Files:** `README.md` (rewritten), `docs/README.md`, `docs/01` to `docs/05`, `docs/results/*`, `scripts/bench.sh`, `scripts/record-test-run.sh`, tidy-up of `src/main.c` (leftover build-process comments removed), this file, and the Status column of `docs/00-gap-analysis.md`.

## Found by the first CI run (after the branch was pushed)

Two things only GitHub Actions could show, because they needed a runner I did not have:

1. **Undefined behaviour in `diff_lines` (clang only).** `a->v + pre` adds an offset to a NULL pointer when a file is empty (`NULL + 0`). The C standard calls that undefined behaviour; gcc accepts it, clang's UBSanitizer stops the test with "applying zero offset to null pointer" (`src/diff.c`). The failure was invisible at first because the unit-test harness redirects stderr to `/dev/null` and the sanitizer report goes to stderr; I found it by setting `ASAN_OPTIONS=log_path`/`UBSAN_OPTIONS=log_path`. Fix: only offset a pointer that exists. **Why it matters:** this is exactly why the project runs its tests under two compilers.
2. **macOS jobs never started.** The runner label `macos-14` was rejected ("configuration is not supported"), so the macOS builds were cancelled, not failed. The workflow now uses `macos-latest`. Whether the code builds and passes on macOS is therefore confirmed only once that job is green in Actions.
3. **Two macOS-only problems, found once the macOS job could run.** (a) `mkdtemp` is hidden by macOS headers when `_POSIX_C_SOURCE` is set; fixed with `_DARWIN_C_SOURCE` on Apple. (b) A real bug: on macOS `/var` is a symlink to `/private/var`, and `minigit add /absolute/path` compared the path as typed with the repository root as resolved by `getcwd()`. In a temp directory (or any path through a symlink) the same file was reported "outside the repository". Fix: `abs_resolve()` in `src/repo.c` resolves symlinks in the argument first (and handles a deleted last component). A new test in `tests/it_core.sh` reproduces it on Linux with a symlinked directory. (`realpath()` needs `_XOPEN_SOURCE 700` under strict `-std=c11`; clang on Linux caught that.) (c) The differential test against real Git generated file names that differ only by case (`Lib/z`, `lib/z`), which are one file on macOS's case-insensitive filesystem; it now detects the filesystem and avoids such names there, and asks Git not to quote non-ASCII names in its diagnostics.

## Where each gap-analysis finding went

See the Status column in [00-gap-analysis.md](00-gap-analysis.md); every finding is marked with the commit that fixed it. Two pieces of evidence were gathered again at the end and saved:

* `docs/results/original-stack-overflow.txt`: the original code, compiled with `clang -O2`, segfaults in `pes add` with the default 8 MB stack and works with `ulimit -s 65536`. (Finding 3.)
* `docs/results/mutation-check.txt`: 16 injected bugs, 16 caught.

## Measured results

All from commands run on Ubuntu 24.04 (x86-64, 2 CPUs); see `docs/results/`:

| What | Result | Where |
|---|---|---|
| `make test`, gcc 13.3 | all pass, 68,156 unit + 359 integration + 5,418 Python checks | `docs/results/test-run.txt` |
| `make test`, clang 18.1 | same counts | same |
| `make test-asan`, gcc | same counts, no sanitizer report | same |
| Mutation check | 16 of 16 injected bugs caught | `docs/results/mutation-check.txt` |
| Differential test vs git 2.43 | 1,295 comparisons, 0 differences (seed 20240607); seeds 1-5, 99 also 0 | `docs/results/test-run.txt`, and run by hand |
| Timings (2000 files, 20,000-line diff...) | see table | `docs/results/bench.txt` |

## Breaking changes (for anyone with the old tool)

* Binary `pes` is now `minigit`; data directory `.pes` is now `.minigit`; environment variables are `MINIGIT_AUTHOR` and `MINIGIT_DATE`.
* `commit` with nothing staged now fails (before, it silently created an empty commit); use `commit --allow-empty`.
* `add` now fails for a missing path or a path outside the repository (before it printed an error and exited 0).
* Tree objects are written in Git's order, so ids of trees that contain both a directory and a file with a similar name differ from what the old code produced.

## Licence

* `LICENSE` added (MIT). The course skeleton files are credited in the README.
