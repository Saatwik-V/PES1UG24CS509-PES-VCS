#!/usr/bin/env bash
# it_maint.sh - fsck and gc through the command line, plus the full end-to-end workflow.
. "$(dirname "$0")/lib.sh"

# ── fsck ────────────────────────────────────────────────────────────────────
newrepo
out="$(mg fsck)"; rc=$?
eq "fsck on an empty repository passes" "$rc" "0"
contains "fsck summary" "$out" "checked 0 objects: 0 errors, 0 dangling"
commit_file a.txt "alpha" "one"
commit_file b.txt "beta" "two"
out="$(mg fsck)"; rc=$?
eq "healthy repository passes" "$rc" "0"
contains "no errors" "$out" "0 errors, 0 dangling"

blob="$(mg ls-files -s | awk '$3=="b.txt"{print $2}')"
objfile=".minigit/objects/$(echo "$blob" | cut -c1-2)/$(echo "$blob" | cut -c3-)"
cp "$objfile" "$T/saved-blob"
chmod u+w "$objfile"; printf 'X' >> "$objfile"                     # corrupt: append a byte
out="$(mg fsck)"; rc=$?
eq "corrupted object is detected (exit 1)" "$rc" "1"
contains "fsck names the problem" "$out" "corrupt object"
contains "fsck names the object" "$out" "$blob"
check_fail "reading a corrupted object through cat-file fails" mg cat-file -p "$blob"
rm -f "$objfile"
out="$(mg fsck)"; rc=$?
eq "missing object is detected" "$rc" "1"
contains "fsck reports the missing blob" "$out" "missing object"
cp "$T/saved-blob" "$objfile"
eq "restoring the object heals the repository" "$(mg fsck >/dev/null; echo $?)" "0"

# dangling objects are reported but are not errors
printf 'orphan content\n' > orphan.txt
mg add orphan.txt
rm .minigit/index                                                # forget the staged entry: the blob is now unreferenced
rm orphan.txt
out="$(mg fsck)"; rc=$?
eq "dangling objects do not fail fsck" "$rc" "0"
contains "dangling blob listed" "$out" "dangling blob"

# a branch pointing at a non-existent commit
echo "1111111111111111111111111111111111111111111111111111111111111111" > .minigit/refs/heads/ghost
out="$(mg fsck)"; rc=$?
eq "broken ref detected" "$rc" "1"
contains "broken ref named" "$out" "refs/heads/ghost"
rm .minigit/refs/heads/ghost

# ── gc ──────────────────────────────────────────────────────────────────────
newrepo
commit_file keep.txt "keep me" "kept"
mg checkout -b doomed >/dev/null
commit_file temp.txt "temporary work" "work on doomed"
DOOMED_COMMIT="$(mg rev-parse HEAD)"
mg checkout main >/dev/null
mg branch -D doomed >/dev/null
printf 'stray\n' > stray.txt; mg add stray.txt; mg commit -m x --allow-empty >/dev/null 2>&1
rm .minigit/index                                              # forget staged content too
mg add keep.txt
eq "doomed commit is still in the store" "$(mg cat-file -t "$DOOMED_COMMIT")" "commit"
out="$(mg fsck)"
contains "fsck sees unreachable objects before gc" "$out" "dangling"
before="$(find .minigit/objects -type f | wc -l | tr -d ' ')"
out="$(mg gc --dry-run)"
contains "dry run says would remove" "$out" "would remove"
contains "dry run summary" "$out" "Would remove"
eq "dry run deleted nothing" "$(find .minigit/objects -type f | wc -l | tr -d ' ')" "$before"
out="$(mg gc)"
contains "gc says removed" "$out" "removed"
contains "gc summary" "$out" "unreachable object"
after="$(find .minigit/objects -type f | wc -l | tr -d ' ')"
check "gc reduced the object count" test "$after" -lt "$before"
check_fail "the abandoned commit is gone" mg cat-file -t "$DOOMED_COMMIT"
eq "fsck is clean after gc" "$(mg fsck | tail -1)" "checked $after objects: 0 errors, 0 dangling"
eq "gc again removes nothing" "$(mg gc | head -1)" "Removed 0 unreachable objects (0 bytes); $after reachable objects kept."
file_is "reachable data untouched" keep.txt "keep me"
contains "history intact" "$(mg log --oneline)" "kept"
# gc refuses to run on a damaged repository instead of guessing
blob="$(mg ls-files -s | awk '$3=="keep.txt"{print $2}')"
f=".minigit/objects/$(echo "$blob" | cut -c1-2)/$(echo "$blob" | cut -c3-)"
mv "$f" "$T/hidden-blob"
mkdir -p .minigit/objects/ee && printf 'junk' > .minigit/objects/ee/eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee
out="$(mg gc 2>&1)"; rc=$?
eq "gc refuses when a reachable object is missing" "$rc" "1"
contains "gc explains" "$out" "refusing to delete anything"
is_file "the junk object is still there (nothing deleted)" .minigit/objects/ee/eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee
mv "$T/hidden-blob" "$f"
# the lock: a second command while one is "running"
echo 99999 > .minigit/lock
out="$(mg gc 2>&1)"; rc=$?
eq "a leftover lock file blocks mutating commands" "$rc" "1"
contains "lock message explains how to recover" "$out" "another minigit command is running"
rm .minigit/lock
check "commands work again after removing the lock" mg gc

# ── the full story, end to end ──────────────────────────────────────────────
# init -> add -> commit -> branch -> checkout -> merge conflict -> resolve -> gc -> fsck
newrepo
printf 'title\n\nintro\n\nbody v1\n\nfooter\n' > doc.txt
mkdir src; printf 'int main(void){return 0;}\n' > src/main.c
mg add doc.txt src; tick; mg commit -m "initial import" >/dev/null
mg branch feature >/dev/null
mg checkout feature >/dev/null
printf 'title\n\nintro\n\nbody v2 from feature\n\nfooter\n' > doc.txt
printf 'void helper(void);\n' > src/helper.h
mg add doc.txt src/helper.h; tick; mg commit -m "feature: rewrite body, add helper" >/dev/null
mg checkout main >/dev/null
printf 'title\n\nintro\n\nbody v2 from main\n\nfooter\n' > doc.txt
mg add doc.txt; tick; mg commit -m "main: rewrite body" >/dev/null
out="$(mg merge feature 2>&1)"; rc=$?
eq "merge conflicts as expected" "$rc" "1"
contains "conflict in doc.txt" "$out" "doc.txt"
is_file "non-conflicting file from feature merged in" src/helper.h
printf 'title\n\nintro\n\nbody v3 agreed\n\nfooter\n' > doc.txt
mg add doc.txt; tick; mg commit >/dev/null
eq "history is a DAG with a merge commit" "$(mg log --oneline | wc -l | tr -d ' ')" "4"
eq "feature is merged into main" "$(mg branch -d feature | cut -c1-15)" "Deleted branch "
mg gc >/dev/null
eq "fsck passes after everything" "$(mg fsck >/dev/null; echo $?)" "0"
eq "files as expected" "$(cat doc.txt | sed -n '5p')" "body v3 agreed"
mg checkout HEAD~1 >/dev/null
eq "time travel works after gc: first parent" "$(sed -n '5p' doc.txt)" "body v2 from main"
mg checkout main >/dev/null
eq "and back" "$(sed -n '5p' doc.txt)" "body v3 agreed"

finish
