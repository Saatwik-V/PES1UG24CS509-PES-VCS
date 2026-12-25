#!/usr/bin/env python3
"""mutation-check.py - do the tests notice when the code is broken?

For each "mutant" below this script copies the repository sources and tests to
a temporary directory, makes ONE small deliberate bug there (your working tree
is never touched), builds, and runs `make test`.

  killed    the suite failed        -> the tests noticed the bug (good)
  SURVIVED  the suite still passed  -> there is a gap in the tests
  NOCOMPILE / BAD-SETUP             -> the mutant itself is unusable

Usage:
    python3 scripts/mutation-check.py            all mutants
    python3 scripts/mutation-check.py 3 7        only mutants 3 and 7

A saved run is in docs/results/mutation-check.txt.  Needs python3, make, a C
compiler.  Takes about three minutes.  Exit status 0 only if every mutant is killed.
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

# (file, exact text to replace (must occur once), replacement, what the bug simulates)
MUTANTS = [
    ("src/sha256.c", "0x428a2f98", "0x428a2f99",
     "one SHA-256 round constant is wrong"),
    ("src/tree.c", "(a_is_dir ? '/' : 0)", "(a_is_dir ? 0 : 0)",
     "tree order ignores the implicit '/' after directory names"),
    ("src/tree.c", "if (!*n || strchr(n, '/')) return 0;", "if (!*n) return 0;",
     "tree entry names may contain '/'"),
    ("src/tree.c", " || *p == '0')", ")",
     "zero-padded tree modes are accepted again"),
    ("src/object.c", "if (!id_equal(&actual, id)) { free(file); return -1; }", "if (0) { free(file); return -1; }",
     "object reads no longer verify the hash"),
    ("src/merge.c", "if (nc > 0 || mode_conflict) {", "if (mode_conflict) {",
     "text conflicts are silently merged"),
    ("src/merge.c", "if (same_entry(b, o)) { if (t) put_result(r, t); continue; }",
     "if (same_entry(b, o)) { if (o) put_result(r, o); continue; }",
     "'only theirs changed' keeps ours instead"),
    ("src/reach.c", "for (int i = 0; i < ix.count; i++) push(&st, &ix.entries[i].hash);", ";",
     "gc forgets that staged blobs are reachable"),
    ("src/gc.c", "if (!c->dry_run && object_delete(id) != 0)", "if (object_delete(id) != 0)",
     "gc --dry-run really deletes"),
    ("src/switch.c", "} else if (workdir_state(c) != WD_CLEAN && !(t", "} else if (0 && workdir_state(c) != WD_CLEAN && !(t",
     "checkout overwrites locally modified files"),
    ("src/switch.c", "} else if (t && path_exists_nofollow(p) && !path_is_dir(p)) {",
     "} else if (0 && t && path_exists_nofollow(p) && !path_is_dir(p)) {",
     "checkout overwrites untracked files"),
    ("src/diff.c", "eq <= 2 * context", "eq < 2 * context",
     "diff hunks are split one line too early"),
    ("src/index.c", "strcmp(out->entries[out->count - 1].path, path) >= 0", "strcmp(out->entries[out->count - 1].path, path) > 0",
     "index accepts duplicate paths"),
    ("src/fsck.c", "return rep->errors ? 1 : 0;", "return 0;",
     "fsck never reports failure"),
    ("src/main.c", "return rc < 0 ? 1 : rc;", "return rc;",
     "library failures become exit code 255"),
    ("src/refs.c", 'u < 0x20 || u == 0x7f || strchr(" ~^:?*[\\\\", *c)', "u < 0x20 || u == 0x7f",
     "branch names may contain spaces and '~^:?*['"),
]


def run_mutant(num, mut):
    file, old, new, desc = mut
    work = tempfile.mkdtemp(prefix="minigit-mut-")
    try:
        for item in ("src", "tests", "Makefile"):
            src = os.path.join(ROOT, item)
            dst = os.path.join(work, item)
            shutil.copytree(src, dst) if os.path.isdir(src) else shutil.copy(src, dst)
        path = os.path.join(work, file)
        text = open(path).read()
        if text.count(old) != 1:
            return "BAD-SETUP", "pattern occurs %d times in %s" % (text.count(old), file)
        open(path, "w").write(text.replace(old, new))
        build = subprocess.run(["make", "build/minigit"], cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if build.returncode != 0:
            return "NOCOMPILE", ""
        test = subprocess.run(["make", "test"], cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if test.returncode == 0:
            return "SURVIVED", ""
        first = ""
        for line in test.stdout.decode("utf-8", "replace").splitlines():
            if "FAIL" in line or "failed" in line and " 0 failed" not in line:
                first = line.strip()[:80]
                break
        return "killed", first
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main():
    wanted = {int(a) for a in sys.argv[1:]}
    counts = {}
    print("%-3s %-9s %s" % ("#", "result", "bug that was introduced   [first failing check]"))
    for i, mut in enumerate(MUTANTS, 1):
        if wanted and i not in wanted:
            continue
        res, detail = run_mutant(i, mut)
        counts[res] = counts.get(res, 0) + 1
        print("%-3d %-9s %s%s" % (i, res, mut[3], "   [%s]" % detail if detail else ""), flush=True)
    print()
    print("  ".join("%s: %d" % kv for kv in sorted(counts.items())))
    return 0 if set(counts) <= {"killed"} else 1


if __name__ == "__main__":
    sys.exit(main())
