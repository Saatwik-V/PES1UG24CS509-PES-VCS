# 01 - Overview and architecture

This document does two jobs. It explains how minigit is built, and it teaches
the Git ideas underneath it, in order, so that you can explain any part of it
out loud. Read it top to bottom once; later use the headings as a reference.

Contents

1. [The big picture](#1-the-big-picture)
2. [Git in ten minutes](#2-git-in-ten-minutes) (objects, hashing, index, refs, DAG)
3. [What is on disk](#3-what-is-on-disk)
4. [The source code map](#4-the-source-code-map)
5. [How a commit is made](#5-how-a-commit-is-made)
6. [How checkout rewrites the working tree](#6-how-checkout-rewrites-the-working-tree)
7. [How diff works](#7-how-diff-works) (Myers)
8. [How merge works](#8-how-merge-works) (merge-base, three-way merge, conflicts)
9. [How gc decides what is garbage](#9-how-gc-decides-what-is-garbage)
10. [How fsck checks the repository](#10-how-fsck-checks-the-repository)
11. [Why SHA-256 collisions are not a practical concern](#11-why-sha-256-collisions-are-not-a-practical-concern)
12. [Differences from real Git](#12-differences-from-real-git)

---

## 1. The big picture

minigit stores the history of a folder. You tell it "remember this state"
(`commit`) and later you can look at any remembered state, compare two of them
(`diff`), go back to one (`checkout`), work on two lines of development at the
same time (`branch`) and combine them (`merge`).

Three places matter, and every command moves data between them:

```mermaid
flowchart LR
    W["Working tree<br/>the files you edit"]
    I["Index (staging area)<br/>.minigit/index<br/>the next commit, as a list"]
    O["Object store<br/>.minigit/objects<br/>every snapshot ever saved"]
    W -- "add" --> I
    I -- "commit" --> O
    O -- "checkout / merge / reset" --> I
    O -- "checkout / merge" --> W
    W -. "diff (working tree vs index)" .- I
    I -. "diff --cached (index vs HEAD)" .- O
```

* **Working tree**: ordinary files. minigit never edits them except when you
  ask (`checkout`, `merge`).
* **Index**: a list of "path, mode, content hash". It is the *proposed next
  commit*. `add` copies the current content of a file into the object store and
  records its hash here. This is why you can stage only some of your changes.
* **Object store**: an append-only pile of immutable objects, each stored under
  the hash of its own content. Nothing in it is ever modified; `gc` can only
  delete objects that nothing refers to.

## 2. Git in ten minutes

minigit uses the same data model as Git. If you understand these five ideas you
understand the whole project.

### 2.1 Content addressing

Every piece of data is stored in a file whose **name is the SHA-256 hash of its
content**. The hash is a 64-character hex string, a fingerprint: the same
content always gives the same name, and a different content gives a different
name. Consequences:

* Two identical files are stored once (free de-duplication).
* An object can never silently change: if you edit its bytes, its name no longer
  matches (`fsck` checks exactly this, and `object_read` re-hashes on every read).
* A name is a *proof* about content. If I tell you commit `72f3945...`, you
  know the exact bytes of every file in that snapshot, and of every ancestor.

What exactly is hashed? The object's bytes with a small header in front:

```
"<type> <size>\0" + payload          type is blob, tree or commit
```

### 2.2 Three kinds of object

```mermaid
flowchart TB
    C2["commit<br/>tree T2<br/>parent C1<br/>author, date<br/>message"]
    C1["commit<br/>tree T1<br/>(no parent)<br/>author, date<br/>message"]
    T2["tree T2 (root dir)"]
    T1["tree T1 (root dir)"]
    S["tree 'src'"]
    B1["blob<br/>README v1"]
    B2["blob<br/>README v2"]
    B3["blob<br/>main.c"]
    C2 --> C1
    C2 --> T2
    C1 --> T1
    T2 -->|"README"| B2
    T2 -->|"src/"| S
    T1 -->|"README"| B1
    T1 -->|"src/"| S
    S -->|"main.c"| B3
```

* **blob**: the bytes of one file. No name, no mode, nothing else. (Where is the
  file name? In the tree that points at it.)
* **tree**: one directory. A list of `(mode, name, hash)` where `hash` is a blob
  (a file) or another tree (a sub-directory). Mode `100644` is a normal file,
  `100755` an executable, `120000` a symbolic link, `40000` a directory.
* **commit**: a snapshot plus context: the root tree, the parent commit(s), the
  author and time, and the message.

Look at the picture: `src/` is the same tree object in both commits, because
nothing in it changed, so it is stored once and shared. A commit is cheap: only
the files that changed need new blobs, and only the directories on the path to
them need new trees.

The exact formats (all verified against real Git with `git init --object-format=sha256`):

```
tree entry   "<octal mode> <name>\0" + 32 raw bytes of the child's hash   (entries sorted)
commit       tree <hex>\n
             parent <hex>\n            (zero, one or two lines)
             author Name <email> <unix seconds> +0000\n
             committer Name <email> <unix seconds> +0000\n
             \n
             <message>\n
```

### 2.3 The index (staging area)

`.minigit/index` is a text file, one line per tracked file, sorted by path:

```
100644 <sha-256 of the blob> <mtime> <size> <path>
```

`minigit add file` hashes the file, writes the blob into the object store and
puts a line in the index. `minigit commit` turns the index into tree objects
(one per directory, built bottom-up), wraps the root tree in a commit and moves
the current branch to it. Because the index is "the next commit", `status` is
three comparisons:

```
HEAD's tree  vs  index          -> "Changes staged for commit"
index        vs  working tree   -> "Changes not staged for commit"
working tree files not in index -> "Untracked files"   (minus .minigitignore)
```

### 2.4 References: branches, tags, HEAD

A **branch** is a file `.minigit/refs/heads/<name>` containing one commit id.
That is all. "Making a commit on `main`" means writing a new commit whose parent
is the old value and then overwriting that one file. A **tag** is the same thing
under `refs/tags/` and is never moved. **HEAD** (`.minigit/HEAD`) says where you
are: normally `ref: refs/heads/main` (on a branch), or a bare commit id
(*detached HEAD*: you checked out a commit directly, new commits are not on any
branch and are the first thing `gc` will collect).

### 2.5 History is a DAG

Each commit names its parent(s), so history is a **directed acyclic graph**. A
normal commit has one parent; a merge commit has two; the first commit has none.

```mermaid
gitGraph
    commit id: "A"
    commit id: "B"
    branch feature
    checkout feature
    commit id: "C"
    commit id: "D"
    checkout main
    commit id: "E"
    merge feature id: "M"
    commit id: "F"
```

`A <- B <- E <- M <- F` is the main line; `M` also has `D` as second parent.
"Branches" are just movable labels on commits; `B` is the *merge base* of `E`
and `D` (the newest commit both histories contain).

## 3. What is on disk

```
project/
  .minigitignore               patterns to leave out of status/add (optional, tracked like any file)
  .minigit/
    HEAD                       "ref: refs/heads/main"  or a 64-hex id (detached)
    index                      the staging area (text)
    lock                       exists only while a command that writes is running
    MERGE_HEAD  MERGE_MSG  MERGE_CONFLICTS     exist only in the middle of a merge
    refs/heads/<branch>        64-hex commit id + newline
    refs/tags/<tag>            same
    objects/ab/cdef...         object "abcdef..." (62 hex chars after the 2-char directory)
```

Objects are stored *uncompressed* (real Git compresses them with zlib) with mode
`0444` (read-only). They are sharded into 256 directories by the first two hex
digits so no directory gets huge.

Every file is written atomically: write to a temporary file in the same
directory, `fsync`, `rename` over the target, `fsync` the directory. A crash
leaves either the old file or the new one, never half of one.

## 4. The source code map

Everything is plain C11. The library has no dependencies except libc; the
command layer is thin.

```mermaid
flowchart TB
    subgraph commands["command layer (src/cmd_*.c, main.c)"]
        direction LR
        cc["cmd_core: init add status commit log cat-file ls-files rev-parse"]
        cb["cmd_branch: branch tag checkout"]
        cd["cmd_diff: diff"]
        cm["cmd_merge: merge"]
        cx["cmd_maint: fsck gc"]
    end
    subgraph engines["engines"]
        direction LR
        sw["switch.c<br/>workdir_switch"]
        df["diff.c<br/>Myers"]
        mg["merge.c<br/>merge3 + trees"]
        hs["history.c<br/>ancestors, merge-base, log order"]
        rc["reach.c + gc.c + fsck.c"]
        wd["workdir.c<br/>scan, status"]
    end
    subgraph base["storage and formats"]
        direction LR
        ob["object.c"]
        tr["tree.c"]
        ix["index.c"]
        cmt["commit.c"]
        rf["refs.c"]
        ig["ignore.c"]
        rp["repo.c (find repo, lock)"]
    end
    h["sha256.c, util.c (buffers, atomic writes, paths)"]
    commands --> engines --> base --> h
```

| File | What it does |
|------|--------------|
| `sha256.c` | Self-contained SHA-256 (FIPS 180-4). No OpenSSL. The compression function is from the course skeleton; the streaming wrapper was rewritten. |
| `util.c` | Growable buffer, checked allocation, atomic file write, path normalisation and the rule for what may be tracked (`path_is_trackable`). |
| `object.c` | Hex helpers; `object_write` / `object_read` (re-hashes and validates the header on every read); iterate, delete, resolve a hash prefix. |
| `tree.c` | Tree objects: strict parser, Git ordering, `tree_from_index`, `tree_flatten` (tree to sorted list of files). |
| `index.c` | The index file: strict parser, binary-search lookup, staging a path (symlinks stored as their target). |
| `commit.c` | Commit objects: strict, length-bounded parser; `commit_create`. |
| `refs.c` | Branch/tag/HEAD files, name validation, revision syntax (`HEAD~2`, `main^2`, hash prefixes). |
| `repo.c` | Finds `.minigit` by walking up from the current directory; the repository lock. |
| `ignore.c` | `.minigitignore` patterns. |
| `workdir.c` | Scans the working tree, compares it with the index/HEAD (`status_compute`). |
| `switch.c` | `workdir_switch`: the one function that rewrites the working tree and index (checkout, fast-forward merge, abort). |
| `history.c` | Ancestors, "is X an ancestor of Y", merge base, the order `log` prints in. |
| `diff.c` | Myers diff, unified output, whole-snapshot diff. |
| `merge.c` | Three-way text merge and three-way tree merge. |
| `reach.c`, `gc.c`, `fsck.c` | Reachability walk, garbage collection, integrity check. |

The **library / command split** is on purpose: `make` builds every `src/*.c`
except `cmd*.c` and `main.c` into the library, and each `tests/test_*.c` links
that library directly. That is why the unit tests can call `tree_parse` or
`merge3_text` without going through the command line.

### Error handling and exit codes

Library functions return `0` on success and `-1` on failure and print one
`error: ...` line to stderr (`mg_err`). Commands return `0` (success), `1`
(failure) or `2` (usage error). Nothing calls `exit()` from deep inside the
library, so a failure always unwinds and frees what it holds, which is what lets
the sanitizer builds report zero leaks.

## 5. How a commit is made

```mermaid
sequenceDiagram
    participant U as user
    participant A as minigit add
    participant C as minigit commit
    participant S as object store
    participant R as refs
    U->>A: add src/main.c
    A->>S: write blob (hash of file bytes)
    A->>A: update .minigit/index line
    U->>C: commit -m "msg"
    C->>C: lock repository, load index
    C->>S: write one tree per directory (sub-directories first)
    C->>S: write commit (tree, parent = current HEAD, author, msg)
    C->>R: atomically move refs/heads/main to the new commit
```

Two details worth knowing for an interview:

* **Trees are built recursively from the sorted index.** Because the index is
  sorted by path, all files of one directory form one contiguous run. Each run
  becomes one tree object; the sub-directories inside it are built first (their
  hashes are needed to write the parent), so the root tree is written last.
* **Reproducible ids.** The commit's bytes include author and time. Set
  `MINIGIT_AUTHOR="Name <email>"` and `MINIGIT_DATE=<unix seconds>` and the same
  content gives the same commit id every time. The tests rely on this, and so
  does the comparison with real Git (the id `72f3945e...` appears in both).
* Committing with an unchanged index is refused ("nothing to commit"); use
  `--allow-empty` if you really want an empty commit.

## 6. How checkout rewrites the working tree

`checkout <branch>`, a fast-forward merge and `merge --abort` all do the same job:
make the working tree and the index equal to some other commit's snapshot,
without losing your work. That job is one function, `workdir_switch(from, to, force)`.

```mermaid
flowchart TD
    A["flatten both commits to sorted lists of files<br/>FROM (where HEAD is) and TO (target)"] --> B["walk the union of paths in order<br/>look at: FROM, TO, and the current index/working file"]
    B --> C{"does FROM = TO for this path?"}
    C -- "yes" --> D["leave it alone<br/>(your edits to it are safe)"]
    C -- "no" --> E{"is the file in the way<br/>clean and tracked?"}
    E -- "yes" --> F["plan: write TO's version, or delete it"]
    E -- "no: local edit, staged change,<br/>or an untracked file would be overwritten" --> G["REFUSE: list the paths,<br/>change nothing"]
    F --> H["after the whole plan is checked:<br/>apply deletions first, then writes (atomic per file)"]
    H --> I["write the new index, then HEAD"]
```

Key properties, all covered by tests (`tests/test_switch.c`, `tests/it_branching.sh`):

* **Plan first, act second.** The whole plan is checked before the first file is
  touched. If anything would be lost, nothing at all changes. There is never a
  half-switched tree.
* **Only paths that differ between the two commits are touched.** If you have an
  uncommitted edit to `notes.txt` and the target commit has the same
  `notes.txt`, the edit simply comes along.
* **Untracked files are never deleted.** If the target needs a file where you
  have an untracked file of the same name, checkout refuses rather than
  overwrite it.
* **Deletions come before writes**, so that a path that used to be a directory
  and is now a file (or the other way round) works.
* Empty directories left behind by deleted files are removed.

## 7. How diff works

`minigit diff` shows what changed between two versions of a file as a list of
lines removed (`-`) and added (`+`). The core problem: given line lists `A` (old)
and `B` (new), find the **shortest edit script**, the fewest deletions plus
insertions that turn `A` into `B`. Equivalent view: find the **longest common
subsequence** (LCS) of lines; everything not in it is deleted from `A` or
inserted into `B`. minigit uses Myers' O(ND) algorithm (the same family Git
uses).

### 7.1 The edit graph

Draw a grid with `A` along the top (N lines) and `B` down the side (M lines).

```
        a  b  c  a  b  b  a          A = a b c a b b a   (N = 7)
     +--+--+--+--+--+--+--+
     |
  c  |                                B = c b a b a c     (M = 6)
  b  |
  a  |
  b  |
  a  |
  c  |
```

A path from the top-left to the bottom-right corner:

* a step **right** = delete the next line of `A`  (cost 1)
* a step **down**  = insert the next line of `B`  (cost 1)
* a step **diagonal** is allowed only where `A[i] == B[j]` and is **free** (the line is kept)

The shortest edit script is the cheapest path. If `D` is the number of right and
down steps on the best path, we want the smallest `D`.

### 7.2 Myers' trick

Number the diagonals `k = x - y` (x = how many lines of A consumed, y = of B).
For `d = 0, 1, 2, ...` edits, compute for every diagonal the **furthest point
along it that can be reached using exactly `d` edits**. Going from `d-1` to `d`
is two choices per diagonal: arrive from the diagonal on the left by an
insertion, or from the one on the right by a deletion; take whichever got
further, then slide down the diagonal for free while lines match (the "snake").
The first `d` at which the corner `(N, M)` is reached is the minimum. The work
is `O((N+M) * D)`: very fast when the files are similar (small `D`), which is the
normal case.

```text
v[k] = furthest x on diagonal k
for d in 0..max:
    for k in -d..d step 2:
        if k == -d or (k != d and v[k-1] < v[k+1]):  x = v[k+1]      # step down (insert)
        else:                                          x = v[k-1] + 1  # step right (delete)
        y = x - k
        while x < N and y < M and A[x] == B[y]:  x++, y++             # free diagonal
        v[k] = x
        if x >= N and y >= M: done
```

To recover the path (not just its length) minigit saves a copy of `v` after each
`d` (the *trace*) and walks backwards from the corner. That trace costs
`O(D^2)` memory, so there is a cap (`MYERS_MAX_D = 3000`, about 36 MB). Beyond
the cap the middle section falls back to "delete everything, insert everything":
still a correct diff, just not a minimal one. (Real Git instead uses a
divide-and-conquer variant that needs linear memory; that is a possible
improvement, listed in [04-design-decisions.md](04-design-decisions.md).)

Before running Myers the code trims the common **prefix and suffix**, which makes
the typical "one function changed in a big file" case nearly free.

### 7.3 From edit script to unified diff

The script is a list of `EQ`, `DEL`, `INS` operations. A **hunk** is a run of
changes plus `context` (3) unchanged lines on each side. Two groups of changes
whose gap is at most `2 * context` lines are merged into one hunk, so the context
of neighbouring changes does not repeat. Each hunk starts with
`@@ -old_start,old_count +new_start,new_count @@`. The output format matches
Git's, and `tests/py_vs_git.py` compares it with real `git diff` on random edits
(difference: real Git also prints the name of the nearest function after the
second `@@`; minigit does not).

Files containing a NUL byte in their first 8000 bytes are reported as
`Binary files a/x and b/x differ` instead of being diffed, the same rule Git uses.

## 8. How merge works

Goal: you have two branches that both started from a common point and moved on;
combine them. Three steps.

### 8.1 Step 1: find the merge base

```mermaid
flowchart LR
    A --> B --> E["E (ours, HEAD)"]
    B --> C --> D["D (theirs)"]
```

The merge base of `E` and `D` is `B`: the newest commit that is an ancestor of
both. minigit computes the set of all ancestors of each side (walking `parent`
links with a stack), intersects the two sets, and from the common ancestors
keeps those that are not themselves ancestors of another common ancestor (the
"best" common ancestors). If several remain (a "criss-cross" history), it takes
the newest by commit time; real Git's default strategy merges the bases first
(recursive/ort), which minigit does not do. See limitations.

Special cases are decided before any file is touched:

* **Already up to date**: their commit is already an ancestor of ours. Nothing to do.
* **Fast-forward**: ours is an ancestor of theirs. Just move the branch and
  update the files (`workdir_switch`). No new commit.
* Otherwise a real **three-way merge**.
* No common ancestor at all: refused ("refusing to merge unrelated histories").
* The merge also refuses to start if you have uncommitted changes, so that
  `merge --abort` can always restore exactly the state you had.

### 8.2 Step 2: three-way merge of the trees

Flatten three commits to sorted lists of files: `base`, `ours`, `theirs`. Walk
all paths in order and decide each with three simple rules (`merge_trees` in `merge.c`):

| base vs ours vs theirs | Result |
|---|---|
| ours equals theirs (including "both deleted") | take it |
| only theirs differs from base | take theirs |
| only ours differs from base | take ours |
| both changed, differently | merge the file's text (step 3) |

"Differs" compares mode and content hash, so a hash comparison decides whether
a file changed without reading it. A file changed on one side and deleted on the
other is a *modify/delete* conflict. Binary files changed on both sides, and
symlinks changed on both sides, are conflicts that cannot be merged line by line.
A path that is a file on one side and a directory on the other makes the merge
fail.

### 8.3 Step 3: three-way merge of text (diff3)

For a file changed on both sides, run the diff from step 7 twice: `base -> ours`
and `base -> theirs`. Each gives a list of **hunks**: "base lines `[s, s+len)`
were replaced by these lines". Now walk down the base file:

```
base   ours-hunks       theirs-hunks      what happens
 1                                         copy
 2     [2..3) -> X                         only ours touched it: use X
 3
 4                      [4..5) -> Y        only theirs touched it: use Y
 5     [5..7) -> P      [6..8) -> Q        hunks OVERLAP: they form one region [5..8)
 6
 7                                         region: if ours and theirs ended up with the
 8                                         same text, take it; otherwise CONFLICT
```

Hunks that overlap or *touch* (one ends exactly where the other begins) are
grouped into a region and treated together. This is the same rule Git uses, and
it is deliberately cautious: two edits on adjacent lines are reported as a
conflict rather than guessed. If both sides made the identical change the
region is not a conflict.

A conflict is written into the file as

```
<<<<<<< HEAD
our version of the lines
=======
their version of the lines
>>>>>>> topic
```

### 8.4 After a conflict

```mermaid
stateDiagram-v2
    [*] --> Clean
    Clean --> Merging: merge topic (conflicts)
    Merging --> Merging: edit file, "add" marks it resolved
    Merging --> Clean: commit (needs every conflict resolved)
    Merging --> Clean: merge --abort (restores HEAD exactly)
```

minigit writes three small files in `.minigit/`: `MERGE_HEAD` (the other
commit, which becomes the second parent), `MERGE_MSG` (default message) and
`MERGE_CONFLICTS` (paths still unresolved). `minigit add <file>` removes a path
from that list; `commit` refuses to run while it is non-empty and, when it runs,
creates a commit with **two parents**. `status` tells you that you are in the
middle of a merge.

## 9. How gc decides what is garbage

Objects are only ever added. After you delete a branch, amend work or abandon a
detached HEAD, some objects belong to no history anyone can reach. `gc` finds and
deletes them with a classic **mark and sweep**:

```mermaid
flowchart LR
    R["roots:<br/>every branch, every tag, HEAD,<br/>MERGE_HEAD, every blob in the index"] --> M["MARK: walk from each root<br/>commit -> its tree and parents<br/>tree -> its entries"]
    M --> S["SWEEP: list every file in objects/"]
    S --> Q{"marked?"}
    Q -- "yes" --> K["keep"]
    Q -- "no" --> X["delete (or just print with --dry-run)"]
```

Safety rules (each has a test in `tests/test_fsck_gc.c`):

* The index is a root. A file you staged but have not committed yet is a blob no
  commit refers to; deleting it would lose your work.
* If marking finds a missing or corrupt object, **gc deletes nothing** and says
  so. Sweeping with an incomplete picture of what is reachable could delete
  something that is in fact needed.
* `gc --dry-run` prints what it would remove and removes nothing.
* The repository lock is held, so a concurrent `commit` cannot create an object
  in the moment between "marked" and "swept".
* Stale temporary files from interrupted writes and empty shard directories are
  tidied too.

Real Git additionally keeps unreachable objects for two weeks (a grace period),
keeps old branch tips in the reflog, and works on pack files. minigit has none of
those, so `gc` is immediate. Deleted means deleted.

## 10. How fsck checks the repository

`minigit fsck` reads **every** object and checks, in order: the object hashes to
its own name and has a valid header; trees and commits parse; every link
(`tree` -> children, `commit` -> tree/parents) points to an object that exists
and has the right type; every ref and HEAD resolves to a commit; every blob in
the index exists. Objects nothing points to are reported as *dangling* but are
not errors (gc will remove them). Exit status is 1 if there are errors.

## 11. Why SHA-256 collisions are not a practical concern

A collision means two *different* contents with the same hash. If one existed,
the object store would treat them as the same object.

* SHA-256 has 2^256 possible outputs. By the birthday bound you would need on the
  order of 2^128 objects before a *random* collision became likely. 2^128 is
  about 3.4 x 10^38, far more objects than all the storage ever built could hold.
* No collision for SHA-256 is known. (SHA-1, which early Git used, was broken in
  2017 by Google/CWI's "SHAttered" attack with two different PDFs having the same
  SHA-1; that is the reason Git is moving to SHA-256, which minigit uses from
  the start.)
* An *attacker* would need to find a collision deliberately; there is no known
  method faster than the generic bound for SHA-256.
* minigit is also a local tool. There is no network, no untrusted party who can
  hand you objects.

What minigit does *not* do, to be honest: it does not defend against someone with
write access to your `.minigit` directory (they can simply rewrite everything).
The hash gives you tamper-evidence against accidents and corruption, which
`fsck` verifies, not authentication.

## 12. Differences from real Git

| Topic | minigit | Git |
|---|---|---|
| Hash | SHA-256 (self-contained code) | SHA-1 by default, SHA-256 optional |
| Object bytes | identical to Git's SHA-256 format (verified, same ids) | same |
| Object storage | loose files, **not compressed** | loose files compressed with zlib, plus pack files with delta compression |
| Index file | readable text file | binary format with stat cache, extensions |
| Refs | loose files only | loose files + packed-refs, reflog |
| Tags | lightweight only | lightweight and annotated |
| Remotes | none (no clone/fetch/push) | yes |
| Rename detection | none (rename = delete + add) | yes |
| Merge strategy | three-way; one merge base (newest) | ort/recursive: merges multiple bases, rename-aware |
| Conflict markers | simple (`<<<<<<<`, `=======`, `>>>>>>>`) | same, plus conflict refinement (moves common lines out of the markers) |
| Diff | Myers with bounded memory, 3 lines of context, no function names | Myers/patience/histogram, linear-space variants, function names after `@@` |
| Not implemented | rebase, stash, reset, rm, mv, reflog, submodules, hooks, config, annotated tags, `.gitattributes` | all of them |
| Concurrency | one coarse lock per repository | fine-grained lock files |
| Timezone | always `+0000` | local offset |

The point of these simplifications is stated in
[04-design-decisions.md](04-design-decisions.md): the goal is a system small
enough to understand end to end, whose bytes are still real enough to check
against Git.
