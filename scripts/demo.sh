#!/usr/bin/env bash
# demo.sh - a guided tour of minigit in a throw-away directory.
#
#   make demo                                   (builds first)
#   MINIGIT=build/minigit bash scripts/demo.sh
#
# Author and dates are fixed so the output (including every commit id) is the
# same on every run; docs/results/demo.txt is a saved copy of that output.
set -u
MINIGIT="${MINIGIT:-$(cd "$(dirname "$0")/.." && pwd)/build/minigit}"
[ -x "$MINIGIT" ] || { echo "build first:  make" >&2; exit 2; }

export MINIGIT_AUTHOR="Demo User <demo@example.org>"
clock=1700000000
tick() { clock=$((clock + 3600)); export MINIGIT_DATE=$clock; }
tick

DIR="$(mktemp -d "${TMPDIR:-/tmp}/minigit-demo-XXXXXX")"
trap 'rm -rf "$DIR"' EXIT
cd "$DIR" || exit 2

# print a command the way you would type it (arguments with spaces in "quotes")
show() {
    local out="" a
    for a in "$@"; do
        case "$a" in *[!A-Za-z0-9_./:=@%+,-]*) a="\"$a\"" ;; esac
        out="$out $a"
    done
    printf '\n$%s\n' "$out"
}
run() { show "$@"; "$@"; }
# same, for commands whose exit status is part of the story
step() { show "$@"; "$@"; printf '(exit status %d)\n' "$?"; }
say() { printf '\n# %s\n' "$*"; }
minigit() { "$MINIGIT" "$@"; }

say "1. Create a repository and make a first commit"
printf '\n$ minigit init\n'; minigit init | sed "s|$DIR|/tmp/demo|"      # keep the temp path out of the saved transcript
printf 'line one\nline two\nline three\n' > notes.txt
mkdir src && printf 'int main(void) { return 0; }\n' > src/main.c
printf 'build/\n*.o\n' > .minigitignore
mkdir build && echo junk > build/out.bin
run minigit status
run minigit add .
tick; run minigit commit -m "first commit"
run minigit status
say "build/ stays out because .minigitignore lists it"

say "2. Look inside: every object is a file named after its SHA-256"
run minigit cat-file -t HEAD
run minigit cat-file -p HEAD
run minigit cat-file -p "$(minigit cat-file -p HEAD | awk '/^tree/{print $2}')"

say "3. Branch, change, diff, commit"
run minigit checkout -b feature
printf 'line one\nline two\nline three\nline four (feature)\n' > notes.txt
run minigit diff
run minigit add notes.txt
tick; run minigit commit -m "feature: add line four"

say "4. Meanwhile main edits a different part of the same file"
run minigit checkout main
printf 'line one\nline two, edited on main\nline three\n' > notes.txt
run minigit add notes.txt
tick; run minigit commit -m "main: edit line two"
printf 'second file\n' > other.txt
run minigit add other.txt
tick; run minigit commit -m "main: add other.txt"

say "5. Merge: the edits do not overlap, so minigit combines them by itself"
step minigit merge feature
run minigit status
run cat notes.txt
run minigit log --oneline --all

say "6. A conflicting merge: both sides change line one"
run minigit checkout -b left
printf 'LEFT\nline two, edited on main\nline three\nline four (feature)\n' > notes.txt
run minigit add notes.txt; tick; run minigit commit -m "left: change line one"
run minigit checkout main
printf 'MAIN\nline two, edited on main\nline three\nline four (feature)\n' > notes.txt
run minigit add notes.txt; tick; run minigit commit -m "main: change line one"
step minigit merge left
run cat notes.txt
run minigit status
step minigit commit -m "refused while the conflict is unresolved"
say "fix the file by hand (keep both words), mark it resolved with add, then commit"
printf 'MAIN and LEFT\nline two, edited on main\nline three\nline four (feature)\n' > notes.txt
run minigit add notes.txt
tick; run minigit commit -m "Merge left into main"
run minigit log --oneline --parents -n 3

say "7. Giving up on a merge: --abort restores everything"
run minigit checkout -b right
printf 'RIGHT\nline two, edited on main\nline three\nline four (feature)\n' > notes.txt
run minigit add notes.txt; tick; run minigit commit -m "right: change line one"
run minigit checkout main
printf 'MAIN again\nline two, edited on main\nline three\nline four (feature)\n' > notes.txt
run minigit add notes.txt; tick; run minigit commit -m "main: change line one again"
step minigit merge right
run minigit merge --abort
run minigit status
run cat notes.txt

say "8. Tags and a safety check"
run minigit tag v1.0
run minigit tag
run minigit fsck

say "9. Garbage collection: delete a branch, then collect what nothing points to"
run minigit branch -D right
run minigit gc --dry-run
run minigit gc
run minigit fsck
