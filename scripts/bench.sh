#!/usr/bin/env bash
# bench.sh - rough timings of minigit on synthetic data. Not a competition with
# Git (which is far more optimised); it shows how the implementation scales.
#
#   make && bash scripts/bench.sh              prints a table
#   bash scripts/bench.sh > docs/results/bench.txt
#
# Every number printed is wall-clock seconds measured by this script on the
# machine that ran it; the header records which machine that was.
set -eu
MINIGIT="${MINIGIT:-$(cd "$(dirname "$0")/.." && pwd)/build/minigit}"
[ -x "$MINIGIT" ] || { echo "build first: make" >&2; exit 2; }
export MINIGIT_AUTHOR="Bench <bench@example.org>" MINIGIT_DATE=1700000000
D="$(mktemp -d "${TMPDIR:-/tmp}/minigit-bench-XXXXXX")"
trap 'rm -rf "$D"' EXIT
cd "$D"

now() { python3 -c 'import time; print(time.time())'; }
# timeit "label" cmd...   prints "label  seconds"
timeit() {
    local label="$1"; shift
    local t0 t1
    t0=$(now); "$@" >/dev/null 2>&1; t1=$(now)
    python3 -c "print('%-46s %8.3f s' % ('$label', $t1 - $t0))"
}

echo "# minigit benchmark"
echo "# date:     $(date -u +%Y-%m-%dT%H:%M:%SZ)"
echo "# machine:  $(uname -srm), $(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null) cpus"
echo "# compiler: $(cc --version | head -1)"
echo "# binary:   $("$MINIGIT" --version)"
echo

"$MINIGIT" init >/dev/null

# 2000 small files in 40 directories
python3 - <<'PY'
import os
for d in range(40):
    os.makedirs("tree/d%02d" % d, exist_ok=True)
    for f in range(50):
        with open("tree/d%02d/f%02d.txt" % (d, f), "w") as fh:
            fh.write("file %d/%d\n" % (d, f) + "x" * 200 + "\n")
PY
timeit "add 2000 files (40 dirs)"                    "$MINIGIT" add tree
timeit "commit (build 41 trees, write commit)"        "$MINIGIT" commit -m "2000 files"
timeit "status, nothing changed (re-hash 2000)"       "$MINIGIT" status
echo "changed" >> tree/d07/f07.txt
timeit "status, one file changed"                     "$MINIGIT" status
"$MINIGIT" add tree >/dev/null; "$MINIGIT" commit -m "one change" >/dev/null

# 300 more commits on a branch
git_free_loop() {
    local i
    for i in $(seq 1 300); do
        echo "$i" > counter.txt
        "$MINIGIT" add counter.txt >/dev/null
        MINIGIT_DATE=$((1700000000 + i)) "$MINIGIT" commit -m "c$i" >/dev/null
    done
}
timeit "300 x (add + commit)"                         git_free_loop
timeit "log --oneline over 302 commits"               "$MINIGIT" log --oneline
timeit "rev-parse HEAD~250"                           "$MINIGIT" rev-parse HEAD~250
timeit "fsck (all objects)"                           "$MINIGIT" fsck

# big text diff: 20000 lines, 400 changed
python3 - <<'PY'
import random
random.seed(1)
a = ["line %06d\n" % i for i in range(20000)]
b = list(a)
for i in random.sample(range(len(b)), 400):
    b[i] = "changed %06d\n" % i
open("big_a.txt", "w").writelines(a)
open("big_b.txt", "w").writelines(b)
PY
cp big_a.txt big.txt
"$MINIGIT" add big.txt >/dev/null; "$MINIGIT" commit -m big >/dev/null
cp big_b.txt big.txt
timeit "diff of a 20000-line file, 400 lines changed" "$MINIGIT" diff

# branch + merge of two sides
"$MINIGIT" add big.txt >/dev/null; "$MINIGIT" commit -m "big edit" >/dev/null
"$MINIGIT" checkout -b side HEAD~1 >/dev/null
echo "side" > side.txt; "$MINIGIT" add side.txt >/dev/null; "$MINIGIT" commit -m side >/dev/null
"$MINIGIT" checkout main >/dev/null
timeit "merge (2 histories, 20000-line file changed)" "$MINIGIT" merge side
timeit "checkout of a commit 300 back (rewrite tree)" "$MINIGIT" checkout HEAD~303
timeit "gc (nothing to remove)"                       "$MINIGIT" gc
