#!/usr/bin/env bash
# it_merge.sh - fast-forward, three-way merge, conflicts, abort, safety checks.
. "$(dirname "$0")/lib.sh"

lines() { seq 1 "$1" | sed 's/^/line /'; }     # "line 1" .. "line N"

# ── fast-forward ────────────────────────────────────────────────────────────
newrepo
commit_file base.txt "base" "c1"
mg checkout -b feature >/dev/null
commit_file f1.txt "feature one" "f1"
commit_file f2.txt "feature two" "f2"
FEAT="$(mg rev-parse HEAD)"
mg checkout main >/dev/null
no_file "feature files absent on main" f1.txt
out="$(mg merge feature)"
contains "fast-forward announced" "$out" "Fast-forward"
eq "main moved to the feature tip" "$(mg rev-parse main)" "$FEAT"
file_is "file arrived" f2.txt "feature two"
eq "no merge commit created (linear history)" "$(mg log --oneline | wc -l | tr -d ' ')" "3"
eq "clean status after fast-forward" "$(mg status -s)" ""
eq "merging again says up to date" "$(mg merge feature)" "Already up to date."
mg checkout feature >/dev/null
eq "merging an ancestor says up to date" "$(mg merge main~1)" "Already up to date."
check_fail "merge needs an argument" mg merge
check_fail "merge of unknown branch fails" mg merge nosuch

# ── true merge, no conflicts ────────────────────────────────────────────────
newrepo
lines 20 > shared.txt; printf 'readme\n' > readme.md
mg add shared.txt readme.md; tick; mg commit -m "base" >/dev/null
mg branch topic >/dev/null
# main: edit the top of shared.txt and add a file
lines 20 | sed '2s/.*/MAIN edit near the top/' > shared.txt
printf 'main only\n' > main-only.txt
mg add shared.txt main-only.txt; tick; mg commit -m "main work" >/dev/null
MAIN_TIP="$(mg rev-parse HEAD)"
# topic: edit the bottom of shared.txt and another file
mg checkout topic >/dev/null
lines 20 | sed '19s/.*/TOPIC edit near the bottom/' > shared.txt
printf 'readme changed on topic\n' > readme.md
mg add shared.txt readme.md; tick; mg commit -m "topic work" >/dev/null
TOPIC_TIP="$(mg rev-parse HEAD)"
mg checkout main >/dev/null
tick; out="$(mg merge topic)"
contains "merge announces three-way" "$out" "three-way"
contains "merge message" "$out" "Merge branch 'topic'"
eq "merge commit has two parents: first is main" "$(mg rev-parse HEAD^1)" "$MAIN_TIP"
eq "merge commit has two parents: second is topic" "$(mg rev-parse HEAD^2)" "$TOPIC_TIP"
eq "both edits are in shared.txt" "$(sed -n '2p;19p' shared.txt | tr '\n' '|')" "MAIN edit near the top|TOPIC edit near the bottom|"
file_is "topic's readme change arrived" readme.md "readme changed on topic"
file_is "main's own file kept" main-only.txt "main only"
eq "status clean after merge" "$(mg status -s)" ""
contains "log shows Merge: line" "$(mg log -n 1)" "Merge: "
contains "log subject" "$(mg log --oneline -n 1)" "Merge branch 'topic'"
eq "fsck-style check: everything reachable (log walks both parents)" "$(mg log --oneline | wc -l | tr -d ' ')" "4"
check "the branch can be deleted now that it is merged" mg branch -d topic

# ── conflicts: markers, status, resolve, commit ─────────────────────────────
newrepo
printf 'alpha\nbeta\ngamma\n' > c.txt
mg add c.txt; tick; mg commit -m "base" >/dev/null
mg checkout -b other >/dev/null
printf 'alpha\nBETA from other\ngamma\n' > c.txt
mg add c.txt; tick; mg commit -m "other edits beta" >/dev/null
mg checkout main >/dev/null
printf 'alpha\nBETA from main\ngamma\n' > c.txt
mg add c.txt; tick; mg commit -m "main edits beta" >/dev/null
MAIN_TIP="$(mg rev-parse HEAD)"
OTHER_TIP="$(mg rev-parse other)"
out="$(mg merge other 2>&1)"; rc=$?
eq "conflicting merge exits 1" "$rc" "1"
contains "CONFLICT reported" "$out" "CONFLICT (content): Merge conflict in c.txt"
contains "hint printed" "$out" "Automatic merge failed"
eq "conflict markers in the file" "$(cat c.txt)" "alpha
<<<<<<< HEAD
BETA from main
=======
BETA from other
>>>>>>> other
gamma"
is_file "MERGE_HEAD recorded" .minigit/MERGE_HEAD
eq "MERGE_HEAD is their tip" "$(cat .minigit/MERGE_HEAD)" "$OTHER_TIP"
eq "branch has not moved" "$(mg rev-parse HEAD)" "$MAIN_TIP"
out="$(mg status)"
contains "status explains the merge" "$out" "middle of a merge"
contains "status counts conflicts" "$out" "1 unresolved conflict"
check_fail "commit refused while conflicts are unresolved" mg commit -m "too early"
check_fail "checkout refused during a merge" mg checkout other
check_fail "second merge refused" mg merge other
# resolve by editing the file
printf 'alpha\nBETA resolved\ngamma\n' > c.txt
check_fail "still unresolved until the file is added" mg commit -m "x"
mg add c.txt
contains "status now says all resolved" "$(mg status)" "all conflicts resolved"
tick; out="$(mg commit)"
contains "commit finishes the merge using the saved message" "$out" "Merge branch 'other'"
eq "merge commit parents (ours, theirs)" "$(mg rev-parse HEAD^1) $(mg rev-parse HEAD^2)" "$MAIN_TIP $OTHER_TIP"
file_is "resolution committed" c.txt "alpha
BETA resolved
gamma"
no_file "MERGE_HEAD cleaned up" .minigit/MERGE_HEAD
no_file "MERGE_MSG cleaned up" .minigit/MERGE_MSG
no_file "MERGE_CONFLICTS cleaned up" .minigit/MERGE_CONFLICTS
eq "clean after the merge commit" "$(mg status -s)" ""

# ── merge --abort ───────────────────────────────────────────────────────────
newrepo
printf 'one\ntwo\n' > c.txt; printf 'keep\n' > keep.txt
mg add c.txt keep.txt; tick; mg commit -m "base" >/dev/null
mg checkout -b other >/dev/null
printf 'one\nOTHER\n' > c.txt; printf 'added by other\n' > added.txt
mg add c.txt added.txt; tick; mg commit -m "other" >/dev/null
mg checkout main >/dev/null
printf 'one\nMAIN\n' > c.txt
mg add c.txt; tick; mg commit -m "main" >/dev/null
HEAD_BEFORE="$(mg rev-parse HEAD)"
mg merge other >/dev/null 2>&1
is_file "theirs-only file arrived during the merge" added.txt
check "abort" mg merge --abort
file_is "conflicted file restored" c.txt "one
MAIN"
no_file "file that came from theirs removed again" added.txt
eq "HEAD unchanged" "$(mg rev-parse HEAD)" "$HEAD_BEFORE"
eq "clean status after abort" "$(mg status -s)" ""
no_file "merge state removed" .minigit/MERGE_HEAD
check_fail "abort with no merge in progress" mg merge --abort
check_fail "merging again after an abort recreates the same conflict" mg merge other
contains "conflict markers are back" "$(cat c.txt)" "<<<<<<< HEAD"
check "second abort works too" mg merge --abort

# ── modify/delete conflicts ─────────────────────────────────────────────────
newrepo
printf 'precious\n' > f.txt; printf 'other\n' > g.txt
mg add f.txt g.txt; tick; mg commit -m "base" >/dev/null
mg checkout -b deleter >/dev/null
rm f.txt; mg add f.txt; tick; mg commit -m "delete f" >/dev/null
mg checkout main >/dev/null
printf 'precious, edited\n' > f.txt
mg add f.txt; tick; mg commit -m "edit f" >/dev/null
out="$(mg merge deleter 2>&1)"; rc=$?
eq "modify/delete exits 1" "$rc" "1"
contains "modify/delete reported" "$out" "CONFLICT (modify/delete): Merge conflict in f.txt"
file_is "the surviving version stays in the working tree" f.txt "precious, edited"
mg add f.txt; tick; mg commit -m "keep f" >/dev/null
file_is "kept" f.txt "precious, edited"
# the other direction: we deleted, they modified; resolve by deleting
newrepo
printf 'precious\n' > f.txt
mg add f.txt; tick; mg commit -m "base" >/dev/null
mg checkout -b editor >/dev/null
printf 'edited by them\n' > f.txt; mg add f.txt; tick; mg commit -m "edit" >/dev/null
mg checkout main >/dev/null
rm f.txt; mg add f.txt; tick; mg commit -m "delete" >/dev/null
mg merge editor >/dev/null 2>&1; rc=$?
eq "deleted-by-us conflict exits 1" "$rc" "1"
file_is "their version is left for you to decide" f.txt "edited by them"
rm f.txt
check "resolving by deleting: add on the missing path" mg add f.txt
tick; check "commit completes the merge" mg commit -m "merge: delete wins"
no_file "file stays deleted" f.txt
eq "two parents" "$(mg log -n1 | grep -c '^Merge:')" "1"

# ── safety checks ───────────────────────────────────────────────────────────
newrepo
printf 'base\n' > f.txt
mg add f.txt; tick; mg commit -m "base" >/dev/null
mg checkout -b other >/dev/null
printf 'new file from other\n' > incoming.txt
mg add incoming.txt; tick; mg commit -m "other adds incoming" >/dev/null
mg checkout main >/dev/null
printf 'main change\n' > f.txt
mg add f.txt; tick; mg commit -m "main" >/dev/null
printf 'uncommitted\n' > f.txt
out="$(mg merge other 2>&1)"; rc=$?
eq "uncommitted changes block merge" "$rc" "1"
contains "message" "$out" "uncommitted changes"
file_is "edit untouched" f.txt "uncommitted"
mg add f.txt; tick; mg commit -m "commit the edit" >/dev/null
printf 'my untracked file\n' > incoming.txt
out="$(mg merge other 2>&1)"; rc=$?
eq "untracked file in the way blocks merge" "$rc" "1"
contains "untracked message" "$out" "untracked file 'incoming.txt' would be overwritten"
file_is "untracked file untouched" incoming.txt "my untracked file"
eq "no merge state left behind" "$(ls .minigit | grep -c MERGE)" "0"
rm incoming.txt
check "merge works once the obstacle is gone" mg merge other

# unrelated histories
newrepo
commit_file a.txt "a" "root a"
mg branch island >/dev/null
printf 'ref: refs/heads/orphan\n' > .minigit/HEAD          # an unborn branch: the next commit is a second root
commit_file b.txt "b" "root b"
eq "the orphan branch really has a separate root" "$(mg log --oneline orphan | wc -l | tr -d ' ')" "1"
out="$(mg merge island 2>&1)"; rc=$?
eq "unrelated histories refused" "$rc" "1"
contains "unrelated message" "$out" "unrelated histories"

# merge into a detached HEAD, and by commit id
newrepo
commit_file a.txt "a" "c1"
mg checkout -b side >/dev/null
commit_file s.txt "side" "side commit"
SIDE="$(mg rev-parse HEAD)"
mg checkout main >/dev/null
commit_file m.txt "main" "main commit"
mg checkout "$(mg rev-parse HEAD)" >/dev/null 2>&1
tick; out="$(mg merge "$SIDE")"
contains "merge by commit id names it a commit" "$(mg log --oneline -n 1)" "Merge commit '$SIDE'"
check "files from both sides present" test -f s.txt -a -f m.txt
eq "HEAD is still detached" "$(wc -c < .minigit/HEAD | tr -d ' ')" "65"
eq "main did not move" "$(mg log --oneline main | wc -l | tr -d ' ')" "2"

# merge into an unborn branch adopts the other history (fast-forward from nothing)
newrepo
commit_file a.txt "a" "c1"
commit_file d.txt "d" "c2"
SRC="$PWD"
mkdir "$T/fresh" && cd "$T/fresh" && mg init >/dev/null
cp -R "$SRC/.minigit/objects/." .minigit/objects/
cp "$SRC/.minigit/refs/heads/main" .minigit/refs/heads/donor
eq "fresh repo has no commits" "$(mg log 2>&1 | head -1)" "error: no commits yet"
out="$(mg merge donor)"
contains "adopting history is a fast-forward" "$out" "Fast-forward"
file_is "files checked out" d.txt "d"
eq "history adopted" "$(mg log --oneline | wc -l | tr -d ' ')" "2"
eq "status clean" "$(mg status -s)" ""

# executable bit + content changes merge together; binary files conflict
newrepo
printf '#!/bin/sh\necho hi\n' > run.sh
printf 'bin\000one' > data.bin
mg add run.sh data.bin; tick; mg commit -m base >/dev/null
mg checkout -b x >/dev/null
chmod +x run.sh; printf 'bin\000TWO' > data.bin
mg add run.sh data.bin; tick; mg commit -m "x" >/dev/null
mg checkout main >/dev/null
printf '#!/bin/sh\necho hi\necho more\n' > run.sh; printf 'bin\000THREE' > data.bin
mg add run.sh data.bin; tick; mg commit -m "main" >/dev/null
out="$(mg merge x 2>&1)"; rc=$?
contains "binary conflict reported" "$out" "CONFLICT (binary): Merge conflict in data.bin"
eq "run.sh merged: exec bit from x, content from main" "$(mg ls-files -s | awk '$3=="run.sh"{print $1}')" "100755"
file_is "run.sh content from main" run.sh "#!/bin/sh
echo hi
echo more"
mg merge --abort >/dev/null

# conflict inside a subdirectory, resolved from that directory
newrepo
mkdir -p pkg/inner
printf 'v0\n' > pkg/inner/f.txt
mg add pkg; tick; mg commit -m base >/dev/null
mg checkout -b b2 >/dev/null
printf 'v-b2\n' > pkg/inner/f.txt; mg add pkg; tick; mg commit -m b2 >/dev/null
mg checkout main >/dev/null
printf 'v-main\n' > pkg/inner/f.txt; mg add pkg; tick; mg commit -m main >/dev/null
mg merge b2 >/dev/null 2>&1
contains "conflict file in subdirectory has markers" "$(cat pkg/inner/f.txt)" "<<<<<<< HEAD"
cd pkg/inner
printf 'resolved\n' > f.txt
check "add the resolved file by relative path" mg add f.txt
tick; check "commit from the subdirectory" mg commit
cd ../..
file_is "resolved content committed" pkg/inner/f.txt "resolved"

finish
