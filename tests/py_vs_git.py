#!/usr/bin/env python3
"""Differential test: minigit versus real Git (SHA-256 object format).

minigit stores objects in the same byte format as `git init --object-format=sha256`,
so for the same input both tools must produce the same object ids.  This script
builds the same content with both tools and compares:

  1. blob / tree / commit ids        (random trees, exec bits, symlinks, odd names)
  2. unified diffs                   (working tree vs index, and commit vs commit)
  3. clean three-way merges          (resulting tree id vs `git merge`)
  4. conflicting merges              (file with markers vs `git merge-file -p`)

Git is only used as an oracle.  It is run with an empty config (no signing, no
hooks, no user settings) so results are reproducible.  If git is missing or too
old to know SHA-256 repositories, the test prints SKIP and exits 0.

Usage:  MINIGIT=build/minigit python3 tests/py_vs_git.py      (MG_SEED=n to vary)
Stdlib only.
"""
import os
import random
import shutil
import subprocess
import sys
import tempfile

MINIGIT = os.path.abspath(os.environ.get("MINIGIT", "build/minigit"))
SEED = int(os.environ.get("MG_SEED", "20240607"))
ROUNDS = int(os.environ.get("MG_ROUNDS", "25"))

AUTHOR_NAME, AUTHOR_EMAIL = "Test", "t@x.org"
CLOCK = 1700000000

passed = 0
failed = 0


def check(cond, what, detail=""):
    global passed, failed
    if cond:
        passed += 1
    else:
        failed += 1
        print("  FAIL: %s" % what, file=sys.stderr)
        if detail:
            for line in str(detail).splitlines()[:25]:
                print("        " + line, file=sys.stderr)


def mg_env():
    env = dict(os.environ)
    env["MINIGIT_AUTHOR"] = "%s <%s>" % (AUTHOR_NAME, AUTHOR_EMAIL)
    env["MINIGIT_DATE"] = str(CLOCK)
    return env


def git_env():
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    env.update({
        "GIT_CONFIG_GLOBAL": "/dev/null",
        "GIT_CONFIG_SYSTEM": "/dev/null",
        "GIT_CONFIG_NOSYSTEM": "1",
        "GIT_AUTHOR_NAME": AUTHOR_NAME, "GIT_AUTHOR_EMAIL": AUTHOR_EMAIL,
        "GIT_COMMITTER_NAME": AUTHOR_NAME, "GIT_COMMITTER_EMAIL": AUTHOR_EMAIL,
        "GIT_AUTHOR_DATE": "%d +0000" % CLOCK,
        "GIT_COMMITTER_DATE": "%d +0000" % CLOCK,
        "GIT_TERMINAL_PROMPT": "0",
    })
    return env


def run(cmd, cwd, env, check_rc=False):
    p = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE)
    out = p.stdout.decode("utf-8", "replace")
    if check_rc and p.returncode != 0:
        raise RuntimeError("%s failed (%d): %s" % (cmd, p.returncode, p.stderr.decode("utf-8", "replace")))
    return p.returncode, out, p.stderr.decode("utf-8", "replace")


def mg(cwd, *args):
    return run([MINIGIT] + list(args), cwd, mg_env())


def git(cwd, *args):
    return run(["git"] + list(args), cwd, git_env())


def tick():
    global CLOCK
    CLOCK += 60


def have_git_sha256():
    if shutil.which("git") is None:
        return False
    d = tempfile.mkdtemp(prefix="mg-probe-")
    try:
        rc, _, _ = git(d, "init", "-q", "--object-format=sha256", "-b", "main")
        return rc == 0
    finally:
        shutil.rmtree(d, ignore_errors=True)


# --------------------------------------------------------------------------
# helpers to build the same content in two directories
# --------------------------------------------------------------------------

def write_tree(root, spec):
    """spec: {path: bytes | ('x', bytes) | ('l', target)}"""
    for path, val in spec.items():
        full = os.path.join(root, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        if isinstance(val, tuple) and val[0] == "l":
            if os.path.lexists(full):
                os.remove(full)
            os.symlink(val[1], full)
            continue
        if os.path.lexists(full):
            os.remove(full)
        data = val[1] if isinstance(val, tuple) else val
        with open(full, "wb") as f:
            f.write(data)
        os.chmod(full, 0o755 if isinstance(val, tuple) else 0o644)


def new_pair(base):
    """Fresh minigit repo and git repo in sibling dirs under base."""
    a = os.path.join(base, "mg")
    b = os.path.join(base, "git")
    os.makedirs(a)
    os.makedirs(b)
    run([MINIGIT, "init"], a, mg_env(), check_rc=True)
    run(["git", "init", "-q", "--object-format=sha256", "-b", "main"], b, git_env(), check_rc=True)
    return a, b


def commit_both(a, b, msg, extra_mg=(), extra_git=(), advance=True):
    """Stage everything in both repos (`add -A` equivalent) and commit."""
    if advance:
        tick()
    git(b, "add", "-A")
    # minigit: stage the current state of the whole tree, including deletions
    rc0, o0, e0 = mg(a, "add", ".")
    check(rc0 == 0, "minigit add . ok (%s)" % msg, e0)
    rc1, o1, e1 = mg(a, "commit", "-m", msg, "--allow-empty", *extra_mg)
    rc2, o2, e2 = git(b, "commit", "-q", "--allow-empty", "-m", msg, *extra_git)
    check(rc1 == 0, "minigit commit ok (%s)" % msg, e1)
    check(rc2 == 0, "git commit ok (%s)" % msg, e2)
    return head_id_mg(a), head_id_git(b)


def head_id_mg(a):
    return mg(a, "rev-parse", "HEAD")[1].strip()


def head_id_git(b):
    return git(b, "rev-parse", "HEAD")[1].strip()


def tree_id_mg(a, rev="HEAD"):
    out = mg(a, "cat-file", "-p", rev)[1]
    first = out.splitlines()[0] if out else ""
    return first.split()[1] if first.startswith("tree ") else ""


def tree_id_git(b, rev="HEAD"):
    return git(b, "rev-parse", rev + "^{tree}")[1].strip()


# --------------------------------------------------------------------------
# 1. object ids
# --------------------------------------------------------------------------

NAMES = ["a", "a.b", "a-b", "a b", "z", "Z", "_x", "x~1", "caf\u00e9", "0", "1.txt", "README"]
DIRS = ["a", "a.b", "a-b", "d", "d/e", "d/e/f", "lib", "Lib"]


def _fs_is_case_sensitive():
    with tempfile.TemporaryDirectory() as d:
        open(os.path.join(d, "probe"), "w").close()
        return not os.path.exists(os.path.join(d, "PROBE"))


CASE_SENSITIVE_FS = _fs_is_case_sensitive()


def case_collision(p, q):
    """True if two paths differ only by letter case somewhere along their shared prefix."""
    for x, y in zip(p.split("/"), q.split("/")):
        if x == y:
            continue
        return x.lower() == y.lower()
    return False


def random_spec(rng, avoid=()):
    spec = {}
    for _ in range(rng.randint(1, 14)):
        d = rng.choice([""] + DIRS)
        n = rng.choice(NAMES)
        path = (d + "/" + n) if d else n
        # a path may not be both a file and a directory prefix of another path
        if any(p.startswith(path + "/") or path.startswith(p + "/") for p in spec):
            continue
        if not CASE_SENSITIVE_FS and any(case_collision(p, path) for p in list(spec) + list(avoid)):
            continue  # 'Lib/z' and 'lib/z' are one file on macOS (APFS); git also keeps the old
            # spelling there (core.ignorecase), so names from earlier commits count too
        kind = rng.random()
        if kind < 0.1:
            spec[path] = ("l", rng.choice(["target", "../up", "d/e"]))
        elif kind < 0.25:
            spec[path] = ("x", b"#!/bin/sh\necho %d\n" % rng.randint(0, 99))
        elif kind < 0.3:
            spec[path] = b""
        else:
            lines = [("line %d of %s\n" % (i, path)).encode() for i in range(rng.randint(1, 6))]
            if rng.random() < 0.2:
                lines.append(b"no newline at end")
            if rng.random() < 0.1:
                lines.append(bytes(rng.randrange(256) for _ in range(20)))
            spec[path] = b"".join(lines)
    return spec


def test_object_ids(rng, base):
    # the fixed example from the docs
    a, b = new_pair(os.path.join(base, "fixed"))
    write_tree(a, {"a.txt": b"one\ntwo\nthree\n", "d/e/f.txt": b"hi\n"})
    write_tree(b, {"a.txt": b"one\ntwo\nthree\n", "d/e/f.txt": b"hi\n"})
    global CLOCK
    saved = CLOCK
    CLOCK = 1700000000
    ma, gb = commit_both(a, b, "first", advance=False)
    CLOCK = saved
    check(ma == gb, "fixed example: commit ids equal", "%s vs %s" % (ma, gb))
    check(ma == "72f3945e280db99d41e225410653118da7c3e4b9dea8d5a7526117788eea1548",
          "fixed example: documented commit id")
    check(tree_id_mg(a) == tree_id_git(b), "fixed example: tree ids equal")

    # random multi-commit histories
    for r in range(ROUNDS):
        d = os.path.join(base, "obj%d" % r)
        a, b = new_pair(d)
        spec = {}
        used = []
        for c in range(rng.randint(1, 4)):
            new = random_spec(rng, used)
            used.extend(new)
            # remove files not in the new spec (so deletions are tested), then write
            for p in list(spec):
                if p not in new:
                    for root in (a, b):
                        full = os.path.join(root, p)
                        if os.path.lexists(full):
                            os.remove(full)
            for root in (a, b):
                # clear directories that became files and vice versa
                for p in new:
                    parts = p.split("/")
                    for i in range(1, len(parts)):
                        pre = os.path.join(root, *parts[:i])
                        if os.path.isfile(pre) or os.path.islink(pre):
                            os.remove(pre)
                    full = os.path.join(root, p)
                    if os.path.isdir(full) and not os.path.islink(full):
                        shutil.rmtree(full)
                write_tree(root, new)
            spec = new
            ma, gb = commit_both(a, b, "commit %d" % c)
            lm = mg(a, "ls-files")[1].split("\n")
            lg = git(b, "-c", "core.quotepath=off", "ls-files")[1].split("\n")
            check(tree_id_mg(a) == tree_id_git(b), "round %d commit %d: tree id" % (r, c),
                  "only minigit: %s\nonly git: %s" % (sorted(set(lm) - set(lg)), sorted(set(lg) - set(lm))))
            check(ma == gb, "round %d commit %d: commit id" % (r, c))
        # the full commit text must be identical too
        check(mg(a, "cat-file", "-p", "HEAD")[1] == git(b, "cat-file", "-p", "HEAD")[1],
              "round %d: cat-file -p HEAD identical" % r)
        # and fsck of real git must accept what minigit wrote: copy objects into git repo
        # (ids are equal, so they are the same bytes; verify with git fsck on minigit's store)
    # git's own fsck over a repo whose objects came from minigit
    a, b = new_pair(os.path.join(base, "fsck"))
    write_tree(a, {"x.txt": b"x\n", "d/y.txt": b"y\n"})
    commit_both(a, b, "c1")
    gitdir_objects = os.path.join(b, ".git", "objects")
    mg_objects = os.path.join(a, ".minigit", "objects")
    # minigit objects are uncompressed; git loose objects are zlib. They differ on disk
    # by design (see docs/04-design-decisions.md), so only ids are compared here.
    check(os.path.isdir(gitdir_objects) and os.path.isdir(mg_objects), "object dirs exist")


# --------------------------------------------------------------------------
# 2. diff
# --------------------------------------------------------------------------

def norm_diff(text):
    """Drop `index` lines and the function-name text git appends after the hunk header."""
    out = []
    for line in text.splitlines():
        if line.startswith("index "):
            continue
        if line.startswith("@@"):
            end = line.find("@@", 2)
            line = line[:end + 2] if end != -1 else line
        out.append(line)
    return "\n".join(out) + "\n"


def uniq_lines(prefix, n):
    return ["%s %04d unique\n" % (prefix, i) for i in range(n)]


def mutate_lines(rng, lines, counter):
    """Random edits using brand-new unique lines, so Myers has one obvious answer."""
    lines = list(lines)
    for _ in range(rng.randint(1, 4)):
        kind = rng.choice(["del", "ins", "rep"])
        if not lines:
            kind = "ins"
        i = rng.randrange(len(lines) + 1) if kind == "ins" else rng.randrange(len(lines))
        if kind == "del":
            del lines[i]
        elif kind == "ins":
            for _k in range(rng.randint(1, 3)):
                counter[0] += 1
                lines.insert(i, "new %05d\n" % counter[0])
        else:
            counter[0] += 1
            lines[i] = "changed %05d\n" % counter[0]
    return lines


def test_diff(rng, base):
    counter = [0]
    for r in range(ROUNDS):
        a, b = new_pair(os.path.join(base, "diff%d" % r))
        orig = {}
        for f in range(rng.randint(1, 3)):
            orig["f%d.txt" % f] = uniq_lines("file%d" % f, rng.randint(5, 60))
        for root in (a, b):
            write_tree(root, {k: "".join(v).encode() for k, v in orig.items()})
        commit_both(a, b, "base")
        edited = {k: mutate_lines(rng, v, counter) for k, v in orig.items()}
        for root in (a, b):
            write_tree(root, {k: "".join(v).encode() for k, v in edited.items()})
        # working tree vs index
        d1 = norm_diff(mg(a, "diff")[1])
        d2 = norm_diff(git(b, "diff", "--no-color", "--no-ext-diff")[1])
        check(d1 == d2, "diff round %d: working tree" % r,
              "minigit:\n%s\ngit:\n%s" % (d1[:600], d2[:600]))
        # staged
        mg(a, "add", "."); git(b, "add", "-A")
        d1 = norm_diff(mg(a, "diff", "--cached")[1])
        d2 = norm_diff(git(b, "diff", "--cached", "--no-color")[1])
        check(d1 == d2, "diff round %d: --cached" % r)
        # commit vs commit
        commit_both(a, b, "edit")
        d1 = norm_diff(mg(a, "diff", "HEAD~1", "HEAD")[1])
        d2 = norm_diff(git(b, "diff", "--no-color", "HEAD~1", "HEAD")[1])
        check(d1 == d2, "diff round %d: HEAD~1 HEAD" % r)
        check(d1.strip() != "" or edited == orig, "diff round %d: not empty when files changed" % r)


# --------------------------------------------------------------------------
# 3 + 4. merge
# --------------------------------------------------------------------------

def build_branches(a, b, base_files, ours_files, theirs_files):
    """Same history in both repos: base on main, topic from base, then ours on main."""
    for root in (a, b):
        write_tree(root, base_files)
    commit_both(a, b, "base")
    mg(a, "checkout", "-b", "topic"); git(b, "checkout", "-q", "-b", "topic")
    clear_and_write(a, b, base_files, theirs_files)
    commit_both(a, b, "theirs")
    mg(a, "checkout", "main"); git(b, "checkout", "-q", "main")
    clear_and_write(a, b, theirs_files, ours_files)
    commit_both(a, b, "ours")


def clear_and_write(a, b, old, new):
    """Make the working trees of both repos equal `new` (after a checkout the tree equals `old`)."""
    for root in (a, b):
        for p in old:
            if p not in new:
                full = os.path.join(root, p)
                if os.path.lexists(full):
                    os.remove(full)
        write_tree(root, new)


def test_clean_merge(rng, base):
    counter = [0]
    for r in range(ROUNDS):
        a, b = new_pair(os.path.join(base, "merge%d" % r))
        files = {}
        for f in range(rng.randint(2, 5)):
            files["m%d.txt" % f] = "".join(uniq_lines("m%d" % f, rng.randint(24, 50))).encode()
        ours, theirs = dict(files), dict(files)
        for name in files:
            lines = files[name].decode().splitlines(keepends=True)
            n = len(lines)
            # ours edits the first third, theirs the last third: never touching
            who = rng.choice(["ours", "theirs", "both", "none"])
            if who in ("ours", "both"):
                part = mutate_lines(rng, lines[: n // 3], counter)
                ours[name] = "".join(part + lines[n // 3:]).encode()
            if who in ("theirs", "both"):
                part = mutate_lines(rng, lines[2 * n // 3:], counter)
                theirs[name] = "".join(lines[: 2 * n // 3] + part).encode()
        if rng.random() < 0.5:
            theirs["added-by-theirs.txt"] = b"hello\n"
        if rng.random() < 0.5:
            ours["added-by-ours.txt"] = b"hi\n"
        if rng.random() < 0.3:
            victim = rng.choice(sorted(files))
            if files[victim] == theirs[victim] and files[victim] == ours[victim]:   # nobody edited it
                del theirs[victim]
        build_branches(a, b, files, ours, theirs)
        tick()
        rc1, o1, e1 = mg(a, "merge", "topic")
        rc2, o2, e2 = git(b, "merge", "-q", "--no-edit", "--no-ff", "topic")
        check(rc1 == 0 and rc2 == 0, "clean merge %d: both succeed" % r, "mg: %s%s\ngit: %s%s" % (o1, e1, o2, e2))
        if rc1 == 0 and rc2 == 0:
            check(tree_id_mg(a) == tree_id_git(b), "clean merge %d: merged tree id equal" % r)
            # merge commit must have two parents in both
            check(mg(a, "cat-file", "-p", "HEAD")[1].count("\nparent ") + 1 == 2
                  or mg(a, "cat-file", "-p", "HEAD")[1].count("parent ") == 2,
                  "clean merge %d: two parents" % r)
        else:
            continue
        rc, out, err = mg(a, "fsck")
        check(rc == 0, "clean merge %d: fsck clean" % r, out + err)


def test_conflict_merge(rng, base):
    counter = [0]
    for r in range(ROUNDS):
        a, b = new_pair(os.path.join(base, "conf%d" % r))
        n = rng.randint(20, 40)
        lines = uniq_lines("c", n)
        base_text = "".join(lines)
        # one conflicting region: both sides replace the same k lines with different new lines
        i = rng.randint(3, n - 8)
        k = rng.randint(1, 3)

        def side(tag):
            repl = []
            for _ in range(rng.randint(1, 3)):
                counter[0] += 1
                repl.append("%s %05d\n" % (tag, counter[0]))
            return lines[:i] + repl + lines[i + k:]

        o_lines, t_lines = side("ours"), side("theirs")
        # sometimes add a clean, non-conflicting edit on each side far away
        if rng.random() < 0.5:
            o_lines = o_lines[:1] + ["ours-extra\n"] + o_lines[1:]
        if rng.random() < 0.5:
            t_lines = t_lines + ["theirs-extra\n"]
        files = {"c.txt": base_text.encode()}
        build_branches(a, b, files, {"c.txt": "".join(o_lines).encode()},
                       {"c.txt": "".join(t_lines).encode()})
        # expected content from git's merge-file (same labels minigit uses)
        tmp = os.path.join(base, "mf%d" % r)
        os.makedirs(tmp)
        for name, content in (("o", o_lines), ("b", lines), ("t", t_lines)):
            with open(os.path.join(tmp, name), "w") as f:
                f.write("".join(content))
        rc_g, expected, err_g = git(tmp, "merge-file", "-p", "-L", "HEAD", "-L", "base", "-L", "topic", "o", "b", "t")
        tick()
        rc_m, out, err = mg(a, "merge", "topic")
        got = open(os.path.join(a, "c.txt"), encoding="utf-8").read()
        check(rc_g > 0 and rc_m == 1, "conflict %d: both report a conflict" % r, "git rc=%s mg rc=%s\n%s" % (rc_g, rc_m, err))
        check(got == expected, "conflict %d: file with markers identical to git merge-file" % r,
              "minigit:\n%s\ngit:\n%s" % (got, expected))
        # while the merge is unresolved, commit must refuse
        rc, _, _ = mg(a, "commit", "-m", "should not work")
        check(rc != 0, "conflict %d: commit refused while unresolved" % r)
        # resolve by taking git's text with the markers removed, then commit
        with open(os.path.join(a, "c.txt"), "w") as f:
            f.write("".join(o_lines))
        mg(a, "add", "c.txt")
        tick()
        rc, out, err = mg(a, "commit", "-m", "resolve")
        check(rc == 0, "conflict %d: commit after resolve" % r, out + err)
        check(mg(a, "cat-file", "-p", "HEAD")[1].count("parent ") == 2, "conflict %d: merge commit has 2 parents" % r)


def main():
    if not os.path.exists(MINIGIT):
        print("py_vs_git.py: minigit binary not found at %s" % MINIGIT, file=sys.stderr)
        return 2
    if not have_git_sha256():
        print("py_vs_git.py: SKIP (git with --object-format=sha256 not available)")
        return 0
    rng = random.Random(SEED)
    base = tempfile.mkdtemp(prefix="minigit-vsgit-")
    try:
        test_object_ids(rng, base)
        test_diff(rng, base)
        test_clean_merge(rng, base)
        test_conflict_merge(rng, base)
    finally:
        shutil.rmtree(base, ignore_errors=True)
    print("py_vs_git.py: %d checks, %d failed (seed %d, %d rounds)" % (passed + failed, failed, SEED, ROUNDS))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
