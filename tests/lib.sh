# lib.sh - tiny assertion helpers for the shell integration tests.
# Source it:  . "$(dirname "$0")/lib.sh"
#
# Usage:  MINIGIT=/path/to/minigit bash tests/it_core.sh
# Every check prints nothing when it passes and a FAIL line when it does not;
# the summary line at the end ("N checks, M failed") is what `make test` reports.

: "${MINIGIT:?set MINIGIT to the path of the minigit binary}"
PASS=0
FAIL=0
T="$(mktemp -d "${TMPDIR:-/tmp}/minigit-it-XXXXXX")"
trap 'cd /; rm -rf "$T"' EXIT

export MINIGIT_AUTHOR="Test User <test@example.org>"
CLOCK=1700000000
export MINIGIT_DATE=$CLOCK
tick() { CLOCK=$((CLOCK + 10)); export MINIGIT_DATE=$CLOCK; }

mg() { "$MINIGIT" "$@"; }

pass() { PASS=$((PASS + 1)); }
fail() { FAIL=$((FAIL + 1)); echo "  FAIL: $1" >&2; [ -n "${2:-}" ] && printf '        %s\n' "$2" >&2; return 0; }

# check "description" cmd args...      passes when the command exits 0
check() {
    local desc="$1"; shift
    if "$@" >/dev/null 2>&1; then pass; else fail "$desc" "command failed: $*"; fi
}
# check_fail "description" cmd args...  passes when the command exits non-zero (and does not crash)
check_fail() {
    local desc="$1"; shift
    "$@" >/dev/null 2>&1
    local rc=$?
    if [ $rc -ne 0 ] && [ $rc -lt 126 ]; then pass; else fail "$desc" "expected a clean failure, got exit code $rc: $*"; fi
}
# eq "description" "got" "want"
eq() {
    if [ "$2" = "$3" ]; then pass; else fail "$1" "got:  $(printf '%s' "$2" | head -c 300 | tr '\n' '|')
        want: $(printf '%s' "$3" | head -c 300 | tr '\n' '|')"; fi
}
# contains "description" "haystack" "needle"
contains() {
    case "$2" in *"$3"*) pass ;; *) fail "$1" "missing '$3' in: $(printf '%s' "$2" | head -c 400 | tr '\n' '|')" ;; esac
}
not_contains() {
    case "$2" in *"$3"*) fail "$1" "unexpected '$3' in: $(printf '%s' "$2" | head -c 400 | tr '\n' '|')" ;; *) pass ;; esac
}
file_is() { # file_is "description" path "expected content"
    if [ -f "$2" ] && [ "$(cat "$2")" = "$3" ]; then pass; else fail "$1" "file $2: $( [ -f "$2" ] && cat "$2" | head -c 200 || echo MISSING )"; fi
}
no_file() { if [ ! -e "$2" ] && [ ! -L "$2" ]; then pass; else fail "$1" "$2 exists"; fi; }
is_file() { if [ -f "$2" ]; then pass; else fail "$1" "$2 missing"; fi; }

# newrepo [name]: fresh empty repository in a new directory; cd into it
newrepo() {
    local d
    d="$(mktemp -d "$T/repo-XXXXXX")"
    cd "$d" || exit 2
    mg init >/dev/null
}
# commit_file path content message
commit_file() {
    mkdir -p "$(dirname "$1")"
    printf '%s\n' "$2" > "$1"
    mg add "$1" >/dev/null && tick && mg commit -m "$3" >/dev/null
}

finish() {
    echo "$(basename "$0"): $PASS checks, $FAIL failed"
    [ "$FAIL" -eq 0 ]
}
