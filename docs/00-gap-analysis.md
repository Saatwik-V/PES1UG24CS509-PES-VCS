# 00 - Gap analysis (written BEFORE any code was changed)

This document records what I found when I audited the repository at commit
`a0f2709` ("Professional README with banner and phone layout (#1)"), before
changing a single line of code. Each finding has the evidence (a command or a
file/line) so you can reproduce it. The last column says what happened to it;
the "Status" column was updated at the end of the project and names the commit
that fixed each finding (see [02-what-changed.md](02-what-changed.md)).

All commands below were run on Ubuntu 24.04, gcc 13.3, clang 18.1, git 2.43.

## 0. What the project was

A tiny Git-style version control system in C, written for the PES University
Operating Systems course ("PES-VCS"). The course supplied a skeleton
(`pes.h`, `pes.c`, `index.h`, `tree.h`, `commit.h`, the Makefile, the test files,
and a few "PROVIDED" functions such as `tree_parse`, `commit_parse`, the SHA-256
routine). The student implemented the `TODO` functions: `object_write`,
`object_read` (object.c), `tree_from_index` (tree.c), `index_load`, `index_save`,
`index_add` (index.c) and `commit_create` (commit.c). The course report is
`report.pdf` plus the screenshots.

Feature set at the start: `init`, `add`, `status`, `commit -m`, `log`. That is all.

## 1. Findings, ranked

Severity: **H** = crash / memory-safety / data loss / wrong results, **M** = incorrect
behaviour or missing safety check, **L** = quality / hygiene.

| # | Sev | Finding | Evidence | Status |
|---|-----|---------|----------|--------|
| 1 | H | **Heap buffer over-read in `commit_parse`.** `object_read` returns the data without a trailing NUL, but `commit_parse` passes it to `sscanf`/`snprintf` as a C string and ignores the `len` argument (`(void)len;`). `pes log` prints garbage after the message (`Add farewelldd f` in the integration test output). | `gcc -fsanitize=address ...; pes log` -> `heap-buffer-overflow ... READ of size 4 ... commit_parse commit.c:70`; "0 bytes after 163-byte region" | Fixed: length-bounded parser (commit 99c5f05) |
| 2 | H | **Buffer overflow with more than 1024 entries in one directory.** `tree_from_prefix` does `tree.entries[tree.count++]` with no bound check (`MAX_TREE_ENTRIES 1024`). `tree_parse` silently truncates at the same limit. | `for i in 1..1100: echo > big/f$i; pes add big/*; pes commit -m big` -> `*** buffer overflow detected ***: terminated`, exit 134 | Fixed: dynamic arrays, no hard limit (commit 99c5f05) |
| 3 | H | **Huge structs on the stack.** `Index` is `10000 * 560 B` = about 5.6 MB and is declared as a local in `cmd_add`, `cmd_status` and `tree_from_index`; `Tree` is about 300 KB per recursion level. With the default 8 MB stack a small extra recursion or a sanitizer build overflows the stack. | `ulimit -s` = 8192; `sizeof(Index)` | Fixed: heap-allocated, growable (commit 99c5f05) |
| 4 | H | **Path handling in `add` is unsafe.** `pes add ../outside/s` stores a path outside the repository; `pes add .pes/HEAD` stages the repository's own metadata; absolute paths and `a/../b` are accepted verbatim. Directories are rejected with a generic error instead of being added recursively. | `pes add ../outside/s` -> rc=0 and the line `... ../outside/s` appears in `.pes/index` | Fixed: path normalisation + containment check (commit 99c5f05) |
| 5 | H | **Index text format cannot store file names with spaces**, and a name longer than 511 chars is silently split. `index_load` uses `fscanf("%511s")`. `sp ace.txt` becomes `sp` in the index, and `status` then reports `deleted: sp`. | `echo x > "sp ace.txt"; pes add "sp ace.txt"; cat .pes/index` -> `... 2 sp` | Fixed: path is the rest of the line; parser validates every field (commit 99c5f05) |
| 6 | H | **Malformed index/commit/tree data is not validated.** `commit_parse` does `strchr(p,'\n') + 1` with no NULL check (crash on truncated data). `index_load` stops silently at the first bad line (data loss on next save). `hex_to_hash` uses `sscanf("%2x")`, which accepts leading spaces, signs and `0x`. `tree_parse` uses `strtol` for the mode with no validation. | read `commit.c:42-77`, `object.c:hex_to_hash`, `tree.c:tree_parse` | Fixed (commit 99c5f05) |
| 7 | M | **Exit code is always 0**, even when a command fails (`pes add nonexist` -> `rc=0`; `pes commit` with nothing staged succeeds and creates an empty commit). Scripts and tests cannot detect failure. | `pes add nonexist; echo $?` -> `0` | Fixed (commit 99c5f05) |
| 8 | M | **`status` is a stub.** "Staged" simply lists every index entry even if it equals HEAD; no real staged/unstaged/untracked comparison against the HEAD tree; subdirectories are never scanned; "modified" uses only `mtime`+`size` (an edit that keeps size and lands in the same second is missed); the untracked filter drops any name containing the substring `.o` (so `notes.org` or `todo.of` vanish) and hard-codes the name `pes`. | `index.c: index_status`, comment says "For this lab, displaying indexed files represents the staging intent" | Fixed: real three-way status (HEAD / index / working tree) (commit 99c5f05) |
| 9 | M | **Symlinks are followed** (`stat`) so a symlink is stored as a regular file holding the target's contents, and `get_file_mode` (which uses `lstat`) is never used. | read `index_add` | Fixed: symlinks stored as mode `120000` blobs holding the link target (commit 99c5f05) |
| 10 | M | **Build is not clean under strict flags.** `-Wformat-truncation` warning at `object.c:235`; with `-std=c11 -pedantic -Werror` neither gcc nor clang compile `object.c` (implicit `mkstemp`, undeclared `O_DIRECTORY` because feature-test macros are missing). | `make` output; `gcc -Wall -Wextra -Werror -pedantic -std=c11 -c object.c` | Fixed (commit 96601df, 61cdd64) |
| 11 | M | **`-lcrypto` is linked but never used.** SHA-256 is a self-contained implementation in `object.c` (course-provided); no OpenSSL header is included. The dependency forces users to install OpenSSL for nothing (a common macOS pain). Also there is no test that the hash is a correct SHA-256 (known-answer test). | `grep -rn -i "openssl\|EVP\|crypto" *.c *.h` -> only the Makefile and a comment | Fixed: dependency dropped, NIST known-answer tests + comparison with `sha256sum` and with real Git (commit 96601df, 99c5f05) |
| 12 | M | **Tests do not fail.** `test_sequence.sh` prints `PASS`/`FAIL` with `|| echo FAIL` but always exits 0, and checks nothing about commits, status or log. `test_objects`/`test_tree` run `system("rm -rf .pes")` in the *current directory* (running them inside a real project would delete its `.pes`). No test touches `index.c` or `commit.c`. | read the files; run `./test_sequence.sh; echo $?` | Fixed: temp-dir sandboxes, asserting tests, negative tests (commit 99c5f05, 7559b08) |
| 13 | M | **Refs are written non-robustly.** `head_update` writes `<ref>.tmp` (a branch literally named `main.tmp` would collide), does not check `fflush`/`fclose`/`fsync` results, never creates missing parent directories (needed for `feature/x` branches), and does not fsync the directory. Detached HEAD is "supported" in the code path but nothing can create it. | read `commit.c:head_update` | Fixed (commit 99c5f05) |
| 14 | M | **Commit message silently truncated** at 4095 bytes and the object is built in a fixed 8 KB stack buffer; no trailing newline, so commits are not byte-compatible with Git's format. | read `commit_create`, `commit_serialize` | Fixed (commit 99c5f05) |
| 15 | M | **Tree ordering differs from Git** (plain `strcmp` on names; Git sorts a directory as if its name ended in `/`). Matters for `a.txt` vs `a/` ordering and for byte-compatibility with `git --object-format=sha256`. | read `compare_tree_entries` | Fixed (and verified against real Git, see tests) (commit 99c5f05, 7559b08) |
| 16 | L | **Tracked junk:** `.DS_Store` is committed; there is no `.gitignore`; after `make` the tree shows 10 untracked build products. | `git ls-files | grep DS_Store`; `git status` after `make` | Fixed (commit 916a509) |
| 17 | L | **No tooling:** no CI, no sanitizer target, no `make install`, no secret scan. `make test` is the only target. | `ls .github` -> missing | Fixed (commit e17e516) |
| 18 | L | **Docs mix the project and the course report.** The README is a submission checklist with the answers to the course questions; there is no explanation of the architecture, how to build on macOS, or what is limited. `report.pdf` sits in the repo root. | read `README.md` | Fixed: README rewritten, report moved to `docs/course-report/` and kept (commit final docs commit) |
| 19 | L | **Dead / odd code:** `get_file_mode` in `tree.c` is unused; `weak` attribute declarations in `tree.c` (`index_load`, `object_write`) exist only to let `test_tree` link without `index.o`; `compute_hash` has no header declaration; `index_remove` is unused; `commit_walk` silently stops on error. | `grep` | Fixed or removed with comments (commit 99c5f05) |
| 20 | L | **Naming:** the project is called PES-VCS / `pes` / `.pes` everywhere (code, tests, assets, README). | n/a | Fixed: renamed to `minigit` / `.minigit` (commit 96601df) |

Extra evidence for finding 3, gathered again at the end of the project and saved in
[`results/original-stack-overflow.txt`](results/original-stack-overflow.txt): the
original code built with `clang -O2` crashes with a segmentation fault in `pes add`
at the default 8 MB stack (`ulimit -s` = 8192) and runs correctly with
`ulimit -s 65536`. That is consistent with a stack overflow from the 5.6 MB local `Index` (the only
change between the two runs is the stack limit; I did not attach a debugger to
confirm the frame), and shows why a program can pass on one compiler and crash on
another.

All 20 findings are fixed. Items that remain as *known limits* rather than bugs are
listed in [04-design-decisions.md](04-design-decisions.md).

## 2. Gaps in functionality (what a user would expect of a "VCS")

The tool could not: show a diff, list/create/delete branches, switch branches or
commits, merge, verify the object store, clean up garbage, or create tags. The
integration test never checked output. The README answers (course questions
5.1-6.2) describe checkout / dirty-tree detection / gc **on paper**, but none of
it existed in code.

These became the feature work: real `status`, `.minigitignore`, `cat-file`,
`branch`, `checkout`, `diff`, `log` options, `merge`, `fsck`, `gc`, `tag`.

## 3. What I deliberately will NOT do (and why)

* **No pack files, no delta compression, no network (clone/push/fetch).** These
  are large, would obscure the core ideas, and the goal is a system the author can
  fully explain.
* **No rebase / stash / reflog / submodules.** Out of scope.
* **No file-locking for concurrent writers.** Atomic rename protects each file,
  but two processes committing at once are not coordinated. Documented as a limit.
* **No rename detection** in diff/merge (a rename is a delete plus an add), the
  same as a plain `git merge` with rename detection turned off.
* **Not claiming wire/disk compatibility with Git.** Object *bytes* are
  deliberately Git-shaped (so IDs can be cross-checked against `git
  --object-format=sha256`), but the index file, refs layout details, and pack format are
  simplified. See [04-design-decisions.md](04-design-decisions.md).
