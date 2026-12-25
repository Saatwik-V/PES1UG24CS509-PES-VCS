# 04 - Design decisions, alternatives and limitations

Each section: what was decided, why, what the alternative was, and what it costs.
This is the document to read before an interview question that starts with "why
did you...".

## D1. Keep Git's data model and Git's byte formats

**Decision.** Blobs, trees and commits are byte-for-byte the formats Git uses in
its SHA-256 mode (`"<type> <size>\0"` header, tree entries `mode name\0hash`,
commit headers). Tree entries are sorted in Git's order (a directory sorts as if
its name ended in `/`).

**Why.** It lets the project be *checked against a real implementation*. The same
content gives the same commit id in minigit and in `git init --object-format=sha256`
(`tests/py_vs_git.py`, and the fixed id `72f3945e...` in the docs). That is
stronger evidence than "my own tests pass".

**Alternative.** An invented format would have been easier to write and would
have proved nothing.

**Cost.** Some details are inherited, such as modes written in octal and the
timezone field (minigit always writes `+0000`).

## D2. SHA-256, implemented in the project

**Decision.** SHA-256 with a self-contained implementation (`src/sha256.c`), no
OpenSSL/libcrypto.

**Why.** The original build linked `-lcrypto` but never called it; the course
skeleton already carried its own SHA-256 code. Dropping the dependency removes
the most common build problem on macOS (Homebrew OpenSSL paths). The
implementation is tested against the FIPS 180-4 example vectors (including one
million 'a' fed in odd-sized chunks), against digests computed with Python's
`hashlib`, by the streaming-versus-one-shot property in `tests/test_fuzz.c`, and
against real Git's object ids.

**Alternative.** Link OpenSSL (faster with hardware instructions). Not worth the
dependency for a tool that is bound by disk syncs, not by hashing (see D9).

**Cost.** Hashing is the plain C speed. Fine for the intended sizes.

## D3. Loose objects, no compression, no pack files

**Decision.** Every object is one file `objects/ab/cdef...`, uncompressed, mode 0444.

**Why.** It is the part of Git that fits in a head. You can `cat` an object and
read it. Compression and delta packs are a large amount of code (zlib, delta
encoding, an index of the pack) that would hide the ideas.

**Alternative.** zlib for loose objects (a small change, but adds a dependency
and makes the files unreadable), or packs (a big project on its own).

**Cost.** The store is larger than Git's (text compresses about 3x) and has one
file per object, which is slow on huge repositories. Documented as a limit.

## D4. The index is a text file

**Decision.** `index` is plain text: `mode hash mtime size path`, sorted.

**Why.** Debuggable with `cat` and `diff`. The path is simply "the rest of the
line", so file names with spaces work (the original `fscanf("%511s")` format
truncated them). The parser is strict: every field is validated, paths must be
sorted and unique, and a path may not be both a file and a directory, so a
corrupt index is reported instead of silently losing data.

**Alternative.** Git's binary index with a stat cache and extensions. More
efficient, much more code.

**Cost.** Parsing text is slower than mapping a binary file, and
`status` re-hashes a file unless its size changed (D5).

## D5. `status` re-hashes instead of trusting timestamps

**Decision.** The index remembers mtime and size, but they are only used to
*reject* ("size differs, it changed"), never to *accept*. Otherwise the file is
re-hashed.

**Why.** An edit that keeps the size and happens within the same second as the
`add` has the same size and mtime; trusting them would hide it ("racy git"
problem). The original code had exactly this bug. Correctness first.

**Cost.** `status` reads every tracked file. Measured: 2000 small files in about
0.03 s (`docs/results/bench.txt`). Fine here; it would not scale to a huge tree.

## D6. One function rewrites the working tree

**Decision.** `workdir_switch(from, to, force)` is the only code that changes
files on checkout, fast-forward merge and `merge --abort`. It plans first, refuses
without changing anything if a dirty file, a staged change or an untracked file
is in the way, never deletes untracked files, and deletes before it writes.

**Why.** The dangerous operations (overwriting someone's work) live in one place
with one set of tests. A half-applied checkout cannot happen because of the
plan/act split.

**Alternative.** Each command does its own file writes. Faster to write, and the
classic source of "checkout ate my changes" bugs.

**Cost.** The plan needs all three views (from, to, current) in memory.

## D7. Merge: diff3 on top of Myers, one merge base

**Decision.** Text merge diffs base-to-ours and base-to-theirs and combines the
hunks (`docs/01...#8`). The merge base is the newest of the best common ancestors.

**Why.** It is the textbook algorithm and the same core Git's `merge-file` uses.
`tests/py_vs_git.py` compares conflict output with `git merge-file` on random inputs.

**What is deliberately different.**
* Git's *conflict refinement* (moving lines that are identical on both sides out
  of the markers) is not implemented; minigit's markers may enclose a few more
  lines than Git's. The result is still correct and still a conflict.
* For a *criss-cross* history (two merge bases) Git merges the bases into a virtual
  commit first; minigit picks one. Rare, and documented.
* No rename detection: a renamed-and-edited file appears as delete + add.

## D8. A coarse repository lock

**Decision.** Commands that write take `.minigit/lock` (created with `O_EXCL`)
and release it at exit.

**Why.** It makes `gc` safe next to `commit` (without it, gc could delete an
object that a commit being written is about to reference) and prevents two
commands from corrupting the index. It is a few lines.

**Cost.** If a command is killed with `kill -9`, the lock file is left and the
next command says so and tells you which file to delete. Real Git uses many
fine-grained lock files and handles stale locks the same way (by telling you).

## D9. Durable writes (fsync) over speed

**Decision.** Every file is written to a temporary file, `fsync`ed, renamed into
place, and the directory is `fsync`ed.

**Why.** After a power cut, a ref or object is either entirely the old version or
entirely the new one. Interrupted writes leave only a `tmp_*` file, which `gc`
cleans up.

**Cost, measured.** Adding 2000 files took about 1.7 s, almost all of it these
syncs (see `docs/results/bench.txt`). Git itself does not fsync loose objects by
default (it has a setting). A faster mode (one fsync per commit instead of per
object) is a possible improvement.

## D10. Strict parsers and no hard limits

**Decision.** Every parser (tree, commit, index, hex, refs, HEAD) validates its
input and refuses malformed data; arrays grow dynamically. No fixed-size
buffers for user data.

**Why.** The original code had a heap over-read in `commit_parse`, a buffer
overflow past 1024 files and a 5.6 MB `Index` on the stack that crashed under
`clang -O2` with the default 8 MB stack (see the evidence file
`docs/results/original-stack-overflow.txt`). Reading untrusted bytes is exactly where C
programs fail; strictness plus sanitizers plus fuzzing is the defence.
A strict tree parser even found a real bug in this project's own work: it
accepted the mode `040000`, which re-serialises as `40000`, so one tree could
have two different ids (found by `tests/test_fuzz.c`, fixed in commit `c7f4605`).

## D11. Tests: layers, an oracle, and "do they fail when they should?"

**Decision.** Four kinds of test, each catching something the others cannot:

1. C unit tests per module, including malformed input.
2. Shell integration tests drive the real binary and check exit codes and output.
3. A **differential test against real Git** (an oracle that is not my own code).
4. **Fuzz / property tests** with fixed seeds (so any failure is replayable), and
   a model-based test that runs random command sequences against a simple model.

On top of that, `scripts/mutation-check.py` injects 16 deliberate bugs and checks
that the suite fails each time (all 16 are killed; saved run in
`docs/results/mutation-check.txt`). A test that never fails proves nothing.

**Limit.** The mutation list is 16 hand-picked bugs, not an exhaustive tool.
It shows the tests react to broken code, not that every bug would be found.

## D12. Library and commands are separate

**Decision.** `src/*.c` except `cmd*.c`/`main.c` form a library that the unit
tests link directly. Library code never calls `exit()` and returns `-1` after
printing one `error:` line.

**Why.** Testable in isolation, and every failure unwinds and frees memory, so
the leak checker can verify there are no leaks.

## Known limitations (read before claiming anything in an interview)

* **Local only.** No clone, fetch, push, remotes.
* **No rename detection, no rebase, stash, reset, rm, mv, reflog, annotated tags,
  config, hooks.** (`git rm`-style deletion is done by deleting the file and
  `add`-ing it.)
* **Not compatible with a real Git repository on disk.** Object *ids* and
  *bytes* are the same, but the files are uncompressed and the index and refs
  layout are simplified, so `git` cannot open a `.minigit` directory.
* **Large repositories** are not a goal: one file per object, no packs, `status`
  re-hashes tracked files, a diff is bounded to edit distance 3000 (beyond that
  it prints delete-everything/insert-everything, which is correct but not minimal).
* **Timezone** is always `+0000`.
* **File names**: no control characters (so no newline or NUL), no `.`, `..` or
  `.minigit` component; case-insensitive file systems (macOS default) can make
  `A.txt` and `a.txt` collide in the working tree even though the repository
  distinguishes them. Not special-cased.
* **Permissions**: only the executable bit is recorded.
* **Windows** is not supported (POSIX APIs: `lstat`, `symlink`, `fsync`, `mkstemp`).
* **Concurrency**: one command at a time per repository (the lock).
* **Platforms actually tested**: Linux (Ubuntu 24.04, gcc and clang). macOS is
  covered by CI configuration only, not run by the author of these changes.

## Possible next steps (in order of learning value)

1. A faster fsync policy (one per command) with a benchmark.
2. Linear-space Myers (divide and conquer) so very different large files still
   diff minimally.
3. `reset`, `rm`, `stash`.
4. zlib-compressed loose objects (with Git's own format, so `git cat-file` could read them).
5. Conflict refinement, rename detection.
6. A pack file reader (read-only first).
