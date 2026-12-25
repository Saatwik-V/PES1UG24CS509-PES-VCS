#!/usr/bin/env bash
# it_core.sh - init, add, status, commit, log, cat-file, ignore, error handling.
. "$(dirname "$0")/lib.sh"

# ── outside a repository ────────────────────────────────────────────────────
cd "$T" && mkdir norepo && cd norepo
out="$(mg status 2>&1)"; rc=$?
eq "status outside a repo exits 1" "$rc" "1"
contains "status outside a repo explains" "$out" "not a minigit repository"
check_fail "unknown command fails" mg frobnicate
eq "no arguments is a usage error (exit 2)" "$(mg 2>/dev/null; echo $?)" "2"
contains "--version" "$(mg --version)" "minigit"
contains "help lists commands" "$(mg help)" "commit"

# ── init ─────────────────────────────────────────────────────────────────────
newrepo
is_file "init creates HEAD" .minigit/HEAD
check "init creates objects dir" test -d .minigit/objects
eq "HEAD points at main" "$(cat .minigit/HEAD)" "ref: refs/heads/main"
contains "re-init says so" "$(mg init)" "Reinitialized existing"
eq "re-init keeps HEAD" "$(cat .minigit/HEAD)" "ref: refs/heads/main"

# ── empty repository ─────────────────────────────────────────────────────────
out="$(mg status)"
contains "empty status: branch" "$out" "On branch main"
contains "empty status: no commits" "$out" "No commits yet"
out="$(mg log 2>&1)"; rc=$?
eq "log with no commits fails" "$rc" "1"
contains "log with no commits explains" "$out" "no commits yet"
check_fail "commit with nothing staged fails" mg commit -m "empty"

# ── first commit ─────────────────────────────────────────────────────────────
printf 'version 1\n' > file.txt
printf 'hello world\n' > hello.txt
out="$(mg status)"
contains "untracked listed" "$out" "file.txt"
contains "untracked heading" "$out" "Untracked files:"
check "add two files" mg add file.txt hello.txt
out="$(mg status)"
contains "staged heading" "$out" "Changes staged for commit:"
contains "new file shown" "$out" "new file:"
tick; out="$(mg commit -m "Initial commit")"
contains "commit output has root-commit" "$out" "(root-commit)"
contains "commit output has message" "$out" "Initial commit"
contains "clean after commit" "$(mg status)" "nothing to commit, working tree clean"
eq "short status clean" "$(mg status -s)" ""

# regression: the original log printed garbage after the message (heap over-read)
out="$(mg log)"
contains "log shows author" "$out" "Author: Test User <test@example.org>"
contains "log shows message exactly" "$out" "    Initial commit"
eq "log message not corrupted" "$(mg log | sed -n '5p')" "    Initial commit"
eq "oneline format" "$(mg log --oneline | sed 's/^[0-9a-f]\{7\} //')" "(HEAD -> main) Initial commit"

# ── modify, second and third commits ─────────────────────────────────────────
printf 'version 2\n' >> file.txt
out="$(mg status)"
contains "modified (unstaged)" "$out" "modified:"
eq "short status modified" "$(mg status -s)" " M file.txt"
mg add file.txt; eq "short status staged" "$(mg status -s)" "M  file.txt"
tick; mg commit -m "Update file.txt" >/dev/null
printf 'goodbye\n' > bye.txt; mg add bye.txt; tick; mg commit -m "Add farewell" >/dev/null
eq "three commits in log" "$(mg log --oneline | wc -l | tr -d ' ')" "3"
eq "log -n 2" "$(mg log --oneline -n 2 | wc -l | tr -d ' ')" "2"
eq "newest first" "$(mg log --oneline | head -1 | sed 's/^[0-9a-f]\{7\} (HEAD -> main) //')" "Add farewell"
eq "--parents shows the parent's short id" "$(mg log --oneline --parents -n 1 | awk '{print $2}')" "$(mg rev-parse HEAD~1 | cut -c1-7)"
eq "ref chain: HEAD" "$(cat .minigit/HEAD)" "ref: refs/heads/main"
eq "branch file holds 64 hex + newline" "$(wc -c < .minigit/refs/heads/main | tr -d ' ')" "65"
eq "rev-parse HEAD equals branch file" "$(mg rev-parse HEAD)" "$(cat .minigit/refs/heads/main)"
eq "HEAD~2 is the first commit" "$(mg log --oneline | tail -1 | cut -c1-7)" "$(mg rev-parse HEAD~2 | cut -c1-7)"
check_fail "commit with nothing new fails" mg commit -m "again"
check "commit --allow-empty works" mg commit -m "empty on purpose" --allow-empty
check_fail "commit without -m is a usage error" mg commit
check_fail "commit with blank message fails" mg commit -m "  " --allow-empty

# ── object inspection (cat-file) ─────────────────────────────────────────────
eq "cat-file -t blob" "$(mg cat-file -t "$(mg ls-files -s | awk '$3=="file.txt"{print $2}')")" "blob"
blob="$(mg ls-files -s | awk '$3=="hello.txt"{print $2}')"
eq "cat-file -p blob" "$(mg cat-file -p "$blob")" "hello world"
eq "cat-file -s blob" "$(mg cat-file -s "$blob")" "12"
eq "cat-file -t commit" "$(mg cat-file -t HEAD)" "commit"
contains "cat-file -p commit shows tree line" "$(mg cat-file -p HEAD)" "tree "
contains "cat-file -p commit shows parent" "$(mg cat-file -p HEAD)" "parent "
tree="$(mg cat-file -p HEAD | awk '/^tree /{print $2}')"
eq "cat-file -t tree" "$(mg cat-file -t "$tree")" "tree"
contains "cat-file -p tree lists entries" "$(mg cat-file -p "$tree")" "100644 blob"
contains "tree entry names" "$(mg cat-file -p "$tree")" "hello.txt"
check_fail "cat-file on missing object" mg cat-file -p 0000000000000000000000000000000000000000000000000000000000000000
check_fail "cat-file bad flag" mg cat-file -x HEAD

# ── paths: subdirectories, spaces, traversal ────────────────────────────────
newrepo
mkdir -p src/lib "dir with space"
printf 'int x;\n' > src/lib/a.c
printf 'spaced\n' > "dir with space/my file.txt"
check "add a directory recursively" mg add src "dir with space"
eq "ls-files after dir add" "$(mg ls-files)" "dir with space/my file.txt
src/lib/a.c"
tick; mg commit -m "dirs" >/dev/null
contains "spaces survive in the index file" "$(cat .minigit/index)" "dir with space/my file.txt"
eq "status clean (a space in the name does not break it)" "$(mg status -s)" ""
# work from a subdirectory: paths are relative to where you are
cd src/lib
printf 'more\n' > b.c
check "add from a subdirectory" mg add b.c
eq "subdir add stores repo-relative path" "$(mg ls-files | grep b.c)" "src/lib/b.c"
check "status works from a subdirectory" mg status
check "add . from a subdirectory" mg add .
cd ../..
tick; mg commit -m "from subdir" >/dev/null
# traversal and special paths (regression: `add ../outside` used to succeed)
mkdir ../outside; printf 'secret\n' > ../outside/s.txt
check_fail "add ../outside is refused" mg add ../outside/s.txt
check_fail "add absolute path outside is refused" mg add "$T/outside/s.txt"
check_fail "add .minigit/HEAD is refused" mg add .minigit/HEAD
check_fail "add .minigit directory is refused" mg add .minigit
check_fail "add missing file fails" mg add nonexistent.txt
eq "nothing from the failed adds got staged" "$(mg ls-files | grep -c 'outside\|minigit')" "0"
printf 'ok\n' > fine.txt
check_fail "one bad path makes the whole add fail" mg add fine.txt nonexistent.txt
eq "all-or-nothing: fine.txt not staged" "$(mg ls-files | grep -c fine.txt)" "0"
# absolute path inside the repo works
check "add absolute path inside the repo" mg add "$PWD/fine.txt"
# the same place reached through a symlinked directory (on macOS /var -> /private/var, so a temp
# directory is spelled one way by the shell and another by getcwd; regression found by macOS CI)
ln -s "$PWD" "$T/viaLink"
printf 'linked\n' > viaLink.txt
check "add absolute path spelled through a symlink" mg add "$T/viaLink/viaLink.txt"
eq "the symlink-spelled path was staged under its real name" "$(mg ls-files | grep -c '^viaLink.txt$')" "1"
check_fail "a symlink-spelled path outside the repo is still refused" mg add "$T/viaLink/../outside/s.txt"

# ── deletions, modes, symlinks ──────────────────────────────────────────────
newrepo
printf '#!/bin/sh\necho hi\n' > run.sh; chmod +x run.sh
printf 'plain\n' > plain.txt
ln -s plain.txt link
mg add run.sh plain.txt link; tick; mg commit -m "modes" >/dev/null
contains "executable mode recorded" "$(mg ls-files -s)" "100755"
contains "symlink mode recorded" "$(mg ls-files -s)" "120000"
rm plain.txt
eq "deleted file shows as unstaged deletion" "$(mg status -s)" " D plain.txt"
check "add records a deletion" mg add plain.txt
eq "staged deletion" "$(mg status -s)" "D  plain.txt"
tick; mg commit -m "remove plain" >/dev/null
eq "deleted file gone from index" "$(mg ls-files | tr '\n' ' ')" "link run.sh "
chmod -x run.sh
eq "mode change is a modification" "$(mg status -s)" " M run.sh"
chmod +x run.sh
eq "symlink is stored as a link (dangling ok)" "$(mg cat-file -p "$(mg ls-files -s | awk '$3=="link"{print $2}')")" "plain.txt"

# regression (found by tests/py_vs_git.py): a tracked file replaced by a directory
# is a deletion plus new files; `add .` used to fail with "not a regular file".
rm run.sh; mkdir run.sh; printf 'inside\n' > run.sh/inner.txt
eq "file replaced by a directory shows as deleted" "$(mg status -s | head -1)" " D run.sh"
check "add . handles a file turned into a directory" mg add .
eq "index now holds the directory contents" "$(mg ls-files | tr '\n' ' ')" "link run.sh/inner.txt "
tick; check "commit after file-to-directory change" mg commit -m "file becomes directory"

# ── .minigitignore ──────────────────────────────────────────────────────────
newrepo
mkdir build; printf 'o\n' > build/a.o; printf 'src\n' > a.c; printf 'x\n' > debug.log; printf 'keep\n' > keep.log
printf '# build output\nbuild/\n*.log\n!keep.log\n' > .minigitignore
out="$(mg status)"
contains "non-ignored file shown" "$out" "a.c"
contains ".minigitignore itself shown" "$out" ".minigitignore"
not_contains "ignored dir hidden" "$out" "build/a.o"
not_contains "ignored pattern hidden" "$out" "debug.log"
contains "negated pattern shown" "$out" "keep.log"
check "add . skips ignored files" mg add .
eq "ignored files not staged" "$(mg ls-files | tr '\n' ' ')" ".minigitignore a.c keep.log "
check_fail "explicitly adding an ignored file is refused" mg add debug.log
tick; mg commit -m "with ignore" >/dev/null
# tracked files stay tracked even if a pattern later matches them
printf 'a.c\n' >> .minigitignore
printf 'changed\n' > a.c
eq "tracked file matching a pattern still reports changes" "$(mg status -s | grep 'a.c')" " M a.c"

# ── many files in one directory (regression: >1024 entries overflowed a buffer) ─
newrepo
mkdir big
for i in $(seq 1 1500); do echo "$i" > "big/file$i.txt"; done
check "add 1500 files" mg add big
tick; check "commit 1500 files" mg commit -m "big"
eq "all 1500 committed" "$(mg ls-files | wc -l | tr -d ' ')" "1500"
eq "root tree has a single entry: the big directory" "$(mg cat-file -p "$(mg cat-file -p HEAD | awk '/^tree/{print $2}')" | wc -l | tr -d ' ')" "1"

# ── corrupted repository state is reported, not ignored ─────────────────────
newrepo
printf 'a\n' > a.txt; mg add a.txt; tick; mg commit -m one >/dev/null
printf 'garbage\n' > .minigit/index
out="$(mg status 2>&1)"; rc=$?
eq "corrupt index: status exits 1" "$rc" "1"
contains "corrupt index message" "$out" "corrupt"
check_fail "corrupt index: add refuses to overwrite it" mg add a.txt
rm .minigit/index
printf 'nonsense\n' > .minigit/HEAD
check_fail "malformed HEAD: log fails" mg log
check_fail "malformed HEAD: commit fails" mg commit -m x --allow-empty

# ── reproducible ids: same inputs, same commit id ───────────────────────────
newrepo
printf 'one\ntwo\nthree\n' > a.txt; mkdir -p d/e; printf 'hi\n' > d/e/f.txt
mg add . >/dev/null
MINIGIT_AUTHOR="Test <t@x.org>" MINIGIT_DATE=1700000000 mg commit -m first >/dev/null
eq "known commit id (matches real git --object-format=sha256, see py_vs_git.py)" "$(mg rev-parse HEAD)" "72f3945e280db99d41e225410653118da7c3e4b9dea8d5a7526117788eea1548"

finish
