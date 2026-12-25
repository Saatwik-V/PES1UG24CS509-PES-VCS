#!/usr/bin/env bash
# it_branching.sh - branch, tag, checkout (branches, commits, detached HEAD, dirty-tree protection).
. "$(dirname "$0")/lib.sh"

newrepo
commit_file a.txt "line 1" "c1: add a.txt"
commit_file b.txt "bee" "c2: add b.txt"
C2="$(mg rev-parse HEAD)"

# ── branch: list / create / delete ──────────────────────────────────────────
eq "one branch listed, current marked" "$(mg branch)" "* main"
check "create a branch" mg branch feature
eq "branch points at HEAD" "$(mg rev-parse feature)" "$C2"
eq "branch list is sorted, current marked" "$(mg branch)" "  feature
* main"
check_fail "a branch name that is a directory of another branch is refused (feature vs feature/x)" mg branch feature/x
check_fail "creating an existing branch fails" mg branch feature
check_fail "invalid branch name (space)" mg branch "bad name"
check_fail "invalid branch name (..)" mg branch "a..b"
check_fail "invalid branch name (leading dash)" mg branch -- -x
check "nested branch names work" mg branch area/deep/x
is_file "nested branch is a file under refs/heads" .minigit/refs/heads/area/deep/x
check "branch from an older revision" mg branch old HEAD~1
eq "branch old is one commit back" "$(mg rev-parse old)" "$(mg rev-parse HEAD~1)"
contains "branch -v shows subject" "$(mg branch -v)" "c1: add a.txt"
check_fail "cannot delete the current branch" mg branch -d main
check "delete a merged branch" mg branch -d area/deep/x
no_file "nested branch file gone" .minigit/refs/heads/area/deep/x
check_fail "deleting a missing branch fails" mg branch -d nosuch

# ── checkout: switching rewrites the working tree ───────────────────────────
check "checkout -b creates and switches" mg checkout -b topic
eq "HEAD now follows topic" "$(cat .minigit/HEAD)" "ref: refs/heads/topic"
commit_file a.txt "line 1 changed on topic" "t1: change a on topic"
commit_file topic-only.txt "only here" "t2: add topic-only"
check "switch back to main" mg checkout main
file_is "a.txt restored to main's version" a.txt "line 1"
no_file "topic-only.txt removed" topic-only.txt
eq "status clean after switching" "$(mg status -s)" ""
check "switch to topic again" mg checkout topic
file_is "topic's a.txt is back" a.txt "line 1 changed on topic"
is_file "topic-only.txt is back" topic-only.txt
eq "already on a branch says so" "$(mg checkout topic)" "Already on 'topic'"
check_fail "checkout of an unknown name fails" mg checkout nosuch
check_fail "checkout of an existing branch name with -b fails" mg checkout -b main

# ── unmerged branch protection ──────────────────────────────────────────────
mg checkout main >/dev/null
out="$(mg branch -d topic 2>&1)"; rc=$?
eq "deleting an unmerged branch is refused" "$rc" "1"
contains "refusal explains" "$out" "not fully merged"
check "-D forces the deletion" mg branch -D topic
check_fail "branch gone" mg rev-parse topic

# ── dirty working tree protection ───────────────────────────────────────────
mg checkout -b side >/dev/null
commit_file a.txt "side version" "s1: change a on side"
mg checkout main >/dev/null
printf 'precious local edit\n' > a.txt                # a.txt differs between main and side
out="$(mg checkout side 2>&1)"; rc=$?
eq "dirty file blocks checkout" "$rc" "1"
contains "message names the file" "$out" "a.txt"
contains "message says nothing was changed" "$out" "Nothing was changed"
file_is "the edit survived" a.txt "precious local edit"
eq "still on main" "$(cat .minigit/HEAD)" "ref: refs/heads/main"
# a staged (uncommitted) change is protected as well
mg add a.txt
out="$(mg checkout side 2>&1)"; rc=$?
eq "staged change blocks checkout" "$rc" "1"
contains "staged message" "$out" "a.txt"
file_is "staged edit survived" a.txt "precious local edit"
# edits to files that do NOT differ between the branches travel along
mg commit -m "main: keep edit" >/dev/null
printf 'edit on b.txt\n' > b.txt                         # b.txt is identical on main and side
check "checkout allowed when the dirty file is unaffected" mg checkout side
file_is "unaffected local edit carried over" b.txt "edit on b.txt"
printf 'bee\n' > b.txt
# an untracked file that the target branch wants to create
mg checkout main >/dev/null
printf 'untracked\n' > newfile.txt
mg checkout -b gives-newfile >/dev/null
mg add newfile.txt; tick; mg commit -m "add newfile" >/dev/null
mg checkout main >/dev/null
printf 'my untracked data\n' > newfile.txt
out="$(mg checkout gives-newfile 2>&1)"; rc=$?
eq "untracked file in the way blocks checkout" "$rc" "1"
contains "untracked message" "$out" "untracked file 'newfile.txt' would be overwritten"
file_is "untracked data survived" newfile.txt "my untracked data"
rm newfile.txt

# ── detached HEAD ───────────────────────────────────────────────────────────
newrepo
commit_file f.txt "v1" "first"
commit_file f.txt "v2" "second"
commit_file f.txt "v3" "third"
OLD="$(mg rev-parse HEAD~2)"
out="$(mg checkout "$OLD")"
contains "detach message" "$out" "HEAD is now at"
contains "detach warns" "$out" "detached"
eq "HEAD holds a bare commit id" "$(cat .minigit/HEAD)" "$OLD"
file_is "file at the old version" f.txt "v1"
contains "status says detached" "$(mg status)" "HEAD detached at"
contains "branch list shows detached HEAD" "$(mg branch)" "(HEAD detached at"
contains "log decorates detached HEAD" "$(mg log --oneline -n 1)" "(HEAD)"
# commits made while detached belong to no branch ...
MAIN_BEFORE="$(mg rev-parse main)"
commit_file g.txt "detached work" "work done while detached"
DET="$(mg rev-parse HEAD)"
eq "main did not move" "$(mg rev-parse main)" "$MAIN_BEFORE"
check_fail "main does not contain the detached commit" test "$(mg rev-parse main)" = "$DET"
# ... and can be rescued with a branch
check "rescue with a branch" mg branch rescue
eq "rescue points at the detached commit" "$(mg rev-parse rescue)" "$DET"
check "go back to main" mg checkout main
file_is "main's file is v3" f.txt "v3"
no_file "detached work not on main" g.txt
check "checkout the rescue branch" mg checkout rescue
file_is "rescued work is back" g.txt "detached work"
# relative revisions and abbreviations
mg checkout main >/dev/null
check "checkout HEAD~1" mg checkout HEAD~1
file_is "HEAD~1 content" f.txt "v2"
SHORT="$(mg rev-parse main | cut -c1-10)"
check "checkout an abbreviated id" mg checkout "$SHORT"
file_is "abbrev content" f.txt "v3"
mg checkout main >/dev/null

# ── tags ────────────────────────────────────────────────────────────────────
check "create a tag at HEAD" mg tag v1.0
check "tag an older commit" mg tag v0.1 HEAD~2
eq "tag list sorted" "$(mg tag)" "v0.1
v1.0"
eq "tag points where asked" "$(mg rev-parse v0.1)" "$(mg rev-parse HEAD~2)"
check_fail "duplicate tag refused" mg tag v1.0
check_fail "invalid tag name" mg tag "bad tag"
contains "log decorates tags" "$(mg log --oneline)" "tag: v1.0"
check "checkout a tag (detached)" mg checkout v0.1
file_is "tag content" f.txt "v1"
mg checkout main >/dev/null
check "delete a tag" mg tag -d v0.1
eq "tag deleted" "$(mg tag)" "v1.0"
check_fail "deleting a missing tag fails" mg tag -d nosuch

# ── fresh repository: checkout -b before the first commit ───────────────────
newrepo
check "checkout -b on an empty repository renames the unborn branch" mg checkout -b develop
eq "HEAD follows develop" "$(cat .minigit/HEAD)" "ref: refs/heads/develop"
commit_file x.txt "x" "first on develop"
eq "branch list" "$(mg branch)" "* develop"

# ── a merge in progress blocks checkout ─────────────────────────────────────
newrepo
commit_file m.txt "base" "base"
echo "$(mg rev-parse HEAD)" > .minigit/MERGE_HEAD
mg branch other >/dev/null
check_fail "checkout refused while a merge is in progress" mg checkout other
rm .minigit/MERGE_HEAD

finish
