#!/usr/bin/env bash
# it_diff.sh - diff: working tree vs index, index vs HEAD, commit vs commit.
. "$(dirname "$0")/lib.sh"

newrepo
printf 'one\ntwo\nthree\nfour\nfive\n' > f.txt
mg add f.txt; tick; mg commit -m base >/dev/null
BASE="$(mg rev-parse HEAD)"

eq "no changes, no output" "$(mg diff)" ""
eq "no staged changes, no output" "$(mg diff --cached)" ""

# unstaged change
printf 'one\nTWO\nthree\nfour\nfive\n' > f.txt
out="$(mg diff)"
contains "header" "$out" "diff --git a/f.txt b/f.txt"
contains "index line" "$out" "index "
contains "old/new markers" "$out" "--- a/f.txt
+++ b/f.txt"
contains "hunk header" "$out" "@@ -1,5 +1,5 @@"
contains "removed line" "$out" "-two"
contains "added line" "$out" "+TWO"
eq "diff --cached is empty while nothing is staged" "$(mg diff --cached)" ""
eq "diff body is exactly the expected patch" "$(mg diff | sed -n '5,$p')" "@@ -1,5 +1,5 @@
 one
-two
+TWO
 three
 four
 five"

# stage it: the change moves from `diff` to `diff --cached`
mg add f.txt
eq "after add, diff is empty" "$(mg diff)" ""
contains "after add, diff --cached shows it" "$(mg diff --cached)" "+TWO"
# edit again: both views now differ
printf 'one\nTWO\nthree\nfour\nFIVE\n' > f.txt
contains "diff shows only the new edit" "$(mg diff)" "+FIVE"
not_contains "diff does not repeat the staged edit" "$(mg diff)" "+TWO"
contains "diff --cached still shows the staged edit" "$(mg diff --cached)" "+TWO"
not_contains "diff --cached does not show the unstaged edit" "$(mg diff --cached)" "FIVE"
mg add f.txt; tick; mg commit -m "second" >/dev/null

# commit vs commit
out="$(mg diff "$BASE" HEAD)"
contains "rev-rev diff has both changes" "$out" "+TWO"
contains "rev-rev diff has both changes (2)" "$out" "+FIVE"
eq "diff of a commit with itself is empty" "$(mg diff HEAD HEAD)" ""
out="$(mg diff HEAD HEAD~1)"
contains "reversed diff reverses signs" "$out" "-TWO"
check_fail "diff with an unknown revision" mg diff HEAD nosuch
check_fail "diff with one revision is a usage error" mg diff HEAD

# new file, deleted file, mode change, binary, no newline at EOF
printf 'brand new\n' > new.txt
mg add new.txt
out="$(mg diff --cached)"
contains "new file header" "$out" "new file mode 100644"
contains "new file uses /dev/null" "$out" "--- /dev/null"
contains "new file hunk" "$out" "@@ -0,0 +1 @@"
tick; mg commit -m "add new" >/dev/null
rm new.txt
out="$(mg diff)"
contains "deleted file header" "$out" "deleted file mode 100644"
contains "deleted file target" "$out" "+++ /dev/null"
contains "deleted file hunk" "$out" "@@ -1 +0,0 @@"
mg add new.txt; tick; mg commit -m "remove new" >/dev/null

chmod +x f.txt
out="$(mg diff)"
contains "mode change shown" "$out" "old mode 100644
new mode 100755"
not_contains "mode-only change has no hunk" "$out" "@@"
chmod -x f.txt

printf 'bin\000ary' > blob.bin
mg add blob.bin; tick; mg commit -m "binary" >/dev/null
printf 'bin\000ary2' > blob.bin
out="$(mg diff)"
contains "binary files are not dumped" "$out" "Binary files a/blob.bin and b/blob.bin differ"
not_contains "no hunk for binary" "$out" "@@"
mg add blob.bin; tick; mg commit -m "binary 2" >/dev/null

printf 'no newline at end' > nn.txt
mg add nn.txt; tick; mg commit -m "nn" >/dev/null
printf 'no newline at end\nmore\n' > nn.txt
out="$(mg diff)"
contains "missing-newline marker" "$out" "\\ No newline at end of file"

# several files: output ordered by path; untracked files are not part of diff
newrepo
printf 'a\n' > b.txt; printf 'a\n' > a.txt; printf 'u\n' > untracked.txt
mg add a.txt b.txt; tick; mg commit -m init >/dev/null
printf 'A\n' > b.txt; printf 'A\n' > a.txt
out="$(mg diff | grep '^diff --git')"
eq "files appear in path order" "$out" "diff --git a/a.txt b/a.txt
diff --git a/b.txt b/b.txt"
not_contains "untracked files are not diffed" "$(mg diff)" "untracked.txt"

# symlink diff shows the target text
newrepo
ln -s old-target lnk; mg add lnk; tick; mg commit -m link >/dev/null
rm lnk; ln -s new-target lnk
out="$(mg diff)"
contains "symlink target old" "$out" "-old-target"
contains "symlink target new" "$out" "+new-target"

# a deletion that was staged shows in --cached
newrepo
printf 'x\n' > x.txt; mg add x.txt; tick; mg commit -m x >/dev/null
rm x.txt; mg add x.txt
contains "staged deletion in --cached" "$(mg diff --cached)" "deleted file mode"

# works from a subdirectory
newrepo
mkdir sub; printf 'v1\n' > sub/s.txt; mg add sub; tick; mg commit -m s >/dev/null
printf 'v2\n' > sub/s.txt
cd sub
contains "diff from a subdirectory (paths are repo-relative)" "$(mg diff)" "diff --git a/sub/s.txt b/sub/s.txt"

finish
