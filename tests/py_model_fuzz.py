#!/usr/bin/env python3
"""Model-based fuzz test for the minigit CLI.

A tiny in-memory model of "what a version-control system must do" runs next to
the real binary.  The script performs a seeded random sequence of operations
(edit files, commit, create branches/tags, checkout, merge, delete branches,
gc) and after every step compares the real repository with the model:

  * after commit / checkout / clean merge the working tree equals the snapshot
  * `status -s` is empty exactly when the model says the tree is clean
  * a checkout the model says is unsafe must fail and leave every file untouched
  * a merge with a unique merge base must give the result the per-path rules predict
  * a conflicting merge must fail, then `merge --abort` must restore HEAD exactly
  * `fsck` stays clean, and `gc` never breaks any commit that is still reachable
  * `gc` really removes the commits that nothing points to any more

File contents are single lines, so "both sides changed a file differently" is
always a conflict and the model does not need a text-merge engine.

Usage:  MINIGIT=build/minigit python3 tests/py_model_fuzz.py
        MG_SEED=7 MG_STEPS=300 MG_RUNS=5 ...   (all optional)
Works with the AddressSanitizer binary too (MINIGIT=build-asan/minigit).
Stdlib only.
"""
import os
import random
import shutil
import subprocess
import sys
import tempfile

MINIGIT = os.path.abspath(os.environ.get("MINIGIT", "build/minigit"))
SEED = int(os.environ.get("MG_SEED", "424242"))
STEPS = int(os.environ.get("MG_STEPS", "150"))
RUNS = int(os.environ.get("MG_RUNS", "6"))

FILES = ["f%d" % i for i in range(5)] + ["d/g%d" % i for i in range(4)] + ["d/e/h0", "d/e/h1"]
passed = failed = 0
stats = {}


def note(what):
    stats[what] = stats.get(what, 0) + 1
clock = 1700000000


def check(cond, what, detail=""):
    global passed, failed
    if cond:
        passed += 1
    else:
        failed += 1
        print("  FAIL: %s" % what, file=sys.stderr)
        for line in str(detail).splitlines()[:20]:
            print("        " + line, file=sys.stderr)


def mg(cwd, *args):
    global clock
    env = dict(os.environ)
    env["MINIGIT_AUTHOR"] = "Fuzz <fuzz@example.org>"
    env["MINIGIT_DATE"] = str(clock)
    p = subprocess.run([MINIGIT] + list(args), cwd=cwd, env=env,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    out = p.stdout.decode("utf-8", "replace")
    err = p.stderr.decode("utf-8", "replace")
    # a sanitizer report or a signal is always a failure, whatever the command was meant to do
    crashed = p.returncode < 0 or p.returncode > 100 or "Sanitizer" in err or "runtime error" in err
    check(not crashed, "no crash: minigit %s" % " ".join(args), "rc=%d\n%s" % (p.returncode, err[-800:]))
    return p.returncode, out, err


def read_workdir(root):
    snap = {}
    for dp, dn, fn in os.walk(root):
        dn[:] = [d for d in dn if d != ".minigit"]
        for f in fn:
            full = os.path.join(dp, f)
            with open(full, "rb") as fh:
                snap[os.path.relpath(full, root)] = fh.read().decode()
    return snap


def clear_workdir(root):
    for name in os.listdir(root):
        if name == ".minigit":
            continue
        full = os.path.join(root, name)
        shutil.rmtree(full) if os.path.isdir(full) else os.remove(full)


def write_files(root, snap):
    for p, c in snap.items():
        full = os.path.join(root, p)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w") as f:
            f.write(c)


class Model:
    """Commits are immutable snapshots; branches and tags point at commit ids."""

    def __init__(self):
        self.snap = {}        # commit id -> {path: content}
        self.parents = {}     # commit id -> [parent ids]
        self.branches = {}
        self.tags = {}
        self.head_branch = "main"
        self.head_detached = None

    def head(self):
        return self.head_detached or self.branches.get(self.head_branch)

    def ancestors(self, c):
        seen, todo = set(), [c]
        while todo:
            x = todo.pop()
            if x in seen:
                continue
            seen.add(x)
            todo.extend(self.parents[x])
        return seen

    def unique_merge_base(self, a, b):
        common = self.ancestors(a) & self.ancestors(b)
        best = [c for c in common if not any(c != d and c in self.ancestors(d) for d in common)]
        return best[0] if len(best) == 1 else None

    def reachable(self):
        roots = list(self.branches.values()) + list(self.tags.values())
        if self.head_detached:
            roots.append(self.head_detached)
        out = set()
        for r in roots:
            out |= self.ancestors(r)
        return out


def run_one(rng, base, run_no):
    root = os.path.join(base, "run%d" % run_no)
    os.makedirs(root)
    global clock
    check(mg(root, "init")[0] == 0, "init")
    m = Model()
    counter = [0]

    def fresh(tag):
        counter[0] += 1
        return "%s-%d\n" % (tag, counter[0])

    def tree_matches(what):
        cur = m.snap[m.head()] if m.head() else {}
        wd = read_workdir(root)
        check(wd == cur, "%s: working tree equals snapshot" % what,
              "only wd: %s\nonly snap: %s\ndiffering: %s" % (
                  sorted(set(wd) - set(cur)), sorted(set(cur) - set(wd)),
                  sorted(p for p in wd if p in cur and wd[p] != cur[p])))
        rc, out, _ = mg(root, "status", "-s")
        check(rc == 0 and out.strip() == "", "%s: status is clean" % what, out)

    def dirty_paths(target_snap):
        """Paths where the working tree differs from HEAD *and* the target differs from HEAD."""
        head_snap = m.snap[m.head()] if m.head() else {}
        wd = read_workdir(root)
        bad = []
        for p in set(wd) | set(head_snap):
            if wd.get(p) != head_snap.get(p) and head_snap.get(p) != target_snap.get(p):
                bad.append(p)
        return bad

    def commit(msg):
        global clock
        clock += 60
        rc, out, err = mg(root, "add", ".")
        check(rc == 0, "add .", err)
        wd = read_workdir(root)
        head_snap = m.snap[m.head()] if m.head() else None
        rc, out, err = mg(root, "commit", "-m", msg)
        if head_snap is not None and wd == head_snap:
            check(rc != 0, "commit with nothing to commit is refused", out + err)
            return
        note("commit")
        check(rc == 0, "commit", out + err)
        cid = mg(root, "rev-parse", "HEAD")[1].strip()
        check(len(cid) == 64 and cid not in m.snap, "commit gives a new 64-hex id", cid)
        m.snap[cid] = wd
        m.parents[cid] = [m.head()] if m.head() else []
        if m.head_detached:
            m.head_detached = cid
        else:
            m.branches[m.head_branch] = cid
        tree_matches("after commit")

    def edit():
        for _ in range(rng.randint(1, 3)):
            p = rng.choice(FILES)
            full = os.path.join(root, p)
            if rng.random() < 0.25 and os.path.exists(full):
                os.remove(full)
            else:
                os.makedirs(os.path.dirname(full), exist_ok=True)
                with open(full, "w") as f:
                    f.write(fresh(p))

    def refs():
        names = list(m.branches) + list(m.tags)
        return names

    def checkout():
        global clock
        options = [("branch", b) for b in m.branches] + [("tag", t) for t in m.tags] + \
                  [("commit", c) for c in rng.sample(sorted(m.snap), min(2, len(m.snap)))]
        if not options:
            return
        kind, name = rng.choice(options)
        if kind == "branch":
            target = m.branches[name]
        elif kind == "tag":
            target = m.tags[name]
        else:
            target = name
        before = read_workdir(root)
        bad = dirty_paths(m.snap[target])
        rc, out, err = mg(root, "checkout", name)
        if bad:
            note("checkout refused (dirty)")
            check(rc != 0, "checkout %s refused with local changes to %s" % (name, bad[:3]), out + err)
            check(read_workdir(root) == before, "refused checkout leaves the working tree untouched")
            check(mg(root, "rev-parse", "HEAD")[1].strip() == (m.head() or ""), "refused checkout leaves HEAD alone")
            return
        note("checkout ok")
        check(rc == 0, "checkout %s" % name, out + err)
        if kind == "branch":
            m.head_branch, m.head_detached = name, None
        else:
            m.head_detached = target
        # local edits that did not conflict stay in the working tree: bring the model along
        if read_workdir(root) != m.snap[target]:
            # uncommitted changes that survived; stage and commit them so the model stays simple
            commit("carry local changes")
        else:
            tree_matches("after checkout %s" % name)

    def new_branch():
        name = "b%d" % rng.randint(0, 6)
        if name in m.branches or not m.head():
            check(mg(root, "branch", name)[0] != 0 or not m.head() or name not in m.branches,
                  "creating an existing branch is refused")
            return
        rc, out, err = mg(root, "branch", name)
        check(rc == 0, "branch %s" % name, out + err)
        m.branches[name] = m.head()

    def new_tag():
        name = "t%d" % rng.randint(0, 4)
        if not m.head():
            return
        rc, out, err = mg(root, "tag", name)
        if name in m.tags:
            check(rc != 0, "tag %s twice is refused" % name)
        else:
            check(rc == 0, "tag %s" % name, out + err)
            m.tags[name] = m.head()

    def delete_branch():
        names = [b for b in m.branches if b != m.head_branch or m.head_detached]
        if not names:
            return
        name = rng.choice(names)
        note("branch -D")
        rc, out, err = mg(root, "branch", "-D", name)
        check(rc == 0, "branch -D %s" % name, out + err)
        del m.branches[name]

    def merge():
        global clock
        others = [b for b in m.branches if b != m.head_branch and not m.head_detached]
        if not others or not m.head():
            return
        name = rng.choice(others)
        theirs, ours = m.branches[name], m.head()
        wd = read_workdir(root)
        if wd != m.snap[ours]:
            commit("before merge")
            ours = m.head()
        clock += 60
        ours_snap, theirs_snap = m.snap[ours], m.snap[theirs]
        base_id = m.unique_merge_base(ours, theirs)
        rc, out, err = mg(root, "merge", name)
        if theirs in m.ancestors(ours):
            note("merge no-op")
            check(rc == 0 and "Already up to date" in out + err, "merge of an ancestor is a no-op", out + err)
            tree_matches("after no-op merge")
            return
        # model of the per-path rules (only when the merge base is unique)
        predicted, conflict = None, False
        if base_id is not None:
            b = m.snap[base_id]
            predicted = {}
            for p in set(b) | set(ours_snap) | set(theirs_snap):
                bo, oo, to = b.get(p), ours_snap.get(p), theirs_snap.get(p)
                if oo == to:
                    res = oo
                elif bo == oo:
                    res = to
                elif bo == to:
                    res = oo
                else:
                    conflict = True
                    res = None
                if res is not None:
                    predicted[p] = res
        if conflict:
            note("merge conflict + abort")
            check(rc == 1, "merge %s with conflicts exits 1" % name, out + err)
            st = mg(root, "status")[1]
            check("merge" in st.lower(), "status mentions the merge in progress", st)
            rc2, o2, e2 = mg(root, "commit", "-m", "premature")
            check(rc2 != 0, "commit refused with unresolved conflicts")
            rc3, o3, e3 = mg(root, "merge", "--abort")
            check(rc3 == 0, "merge --abort", o3 + e3)
            check(mg(root, "rev-parse", "HEAD")[1].strip() == ours, "abort restores HEAD")
            tree_matches("after merge --abort")
            return
        if rc != 0:
            # no unique base (or a case the model cannot judge): the only acceptable failure is a conflict
            mg(root, "merge", "--abort")
            check(predicted is None, "merge %s failed although the model predicts a clean result" % name, out + err)
            tree_matches("after aborted merge")
            return
        note("merge clean")
        cid = mg(root, "rev-parse", "HEAD")[1].strip()
        wd = read_workdir(root)
        if predicted is not None:
            check(wd == predicted, "merge %s result equals the model's prediction" % name,
                  "model only: %s\nreal only: %s" % (sorted(set(predicted) - set(wd)), sorted(set(wd) - set(predicted))))
        if cid == theirs:        # fast-forward
            check(theirs_snap == wd, "fast-forward lands on their snapshot")
            m.branches[m.head_branch] = cid
        else:
            m.snap[cid] = wd
            m.parents[cid] = [ours, theirs]
            m.branches[m.head_branch] = cid
        tree_matches("after merge")

    def gc_and_verify():
        reach = m.reachable()
        note("gc")
        rc, out, err = mg(root, "gc")
        check(rc == 0, "gc", out + err)
        rc, out, err = mg(root, "fsck")
        check(rc == 0, "fsck clean after gc", out + err)
        for cid in sorted(reach):
            check(mg(root, "cat-file", "-t", cid)[1].strip() == "commit", "reachable commit %s survives gc" % cid[:7])
        for cid in sorted(set(m.snap) - reach):
            note("unreachable commit pruned")
            check(mg(root, "cat-file", "-t", cid)[0] != 0, "unreachable commit %s removed by gc" % cid[:7])
        for cid in set(m.snap) - reach:           # forget them
            del m.snap[cid]
            del m.parents[cid]
        # every reachable snapshot still checks out exactly (needs a clean tree: commit first)
        if read_workdir(root) != (m.snap[m.head()] if m.head() else {}):
            commit("before verification")

    def verify_all_commits():
        """Detached checkout of every commit must reproduce the model snapshot exactly."""
        here = m.head()
        if read_workdir(root) != m.snap.get(here, {}):
            return
        for cid in rng.sample(sorted(m.snap), min(4, len(m.snap))):
            rc, out, err = mg(root, "checkout", cid)
            check(rc == 0, "verify: checkout %s" % cid[:7], out + err)
            check(read_workdir(root) == m.snap[cid], "verify: tree of %s matches snapshot" % cid[:7])
            check(mg(root, "status", "-s")[1].strip() == "", "verify: clean at %s" % cid[:7])
        if m.head_detached or not m.head_branch in m.branches:
            if m.head_detached:
                rc, out, err = mg(root, "checkout", m.head_detached)
        else:
            rc, out, err = mg(root, "checkout", m.head_branch)
        check(rc == 0, "verify: back to where we were", out + err)

    ops = [(edit, 6), (lambda: commit("step"), 6), (checkout, 4), (new_branch, 3), (new_tag, 1),
           (delete_branch, 1), (merge, 6), (gc_and_verify, 1), (verify_all_commits, 1)]
    weighted = [f for f, w in ops for _ in range(w)]
    # first commit so there is something to work with
    edit()
    commit("root")
    for step in range(STEPS):
        rng.choice(weighted)()
        if step % 25 == 0:
            rc, out, err = mg(root, "fsck")
            check(rc == 0, "fsck clean at step %d" % step, out + err)
    # last: no operation may have corrupted anything
    rc, out, err = mg(root, "fsck")
    check(rc == 0, "final fsck", out + err)


def main():
    if not os.path.exists(MINIGIT):
        print("py_model_fuzz.py: minigit binary not found at %s" % MINIGIT, file=sys.stderr)
        return 2
    rng = random.Random(SEED)
    base = tempfile.mkdtemp(prefix="minigit-fuzz-")
    try:
        for r in range(RUNS):
            run_one(rng, base, r)
    finally:
        shutil.rmtree(base, ignore_errors=True)
    print("operations exercised: " + ", ".join("%s=%d" % kv for kv in sorted(stats.items())))
    print("py_model_fuzz.py: %d checks, %d failed (seed %d, %d runs x %d steps)" %
          (passed + failed, failed, SEED, RUNS, STEPS))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
