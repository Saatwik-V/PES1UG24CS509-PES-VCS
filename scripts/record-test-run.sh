#!/usr/bin/env bash
# record-test-run.sh - run the whole test matrix available on this machine and
# print the summary lines (the numbers quoted in README.md come from this).
#
#   bash scripts/record-test-run.sh > docs/results/test-run.txt 2>&1
set -u
cd "$(dirname "$0")/.."
echo "# recorded: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
echo "# machine:  $(uname -srm)"
echo "# commit:   $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
summary() { grep -E "checks|operations exercised|passed|SKIP|FAIL|rror|Sanitizer" | grep -v '^cc \|^gcc \|^clang '; }

run() {
    echo
    echo "## $*"
    make clean >/dev/null 2>&1
    "$@" 2>&1 | summary
    echo "(exit status of make: ${PIPESTATUS[0]})"
}
for cc in gcc clang; do
    command -v "$cc" >/dev/null || { echo; echo "## $cc not installed, skipped"; continue; }
    echo; echo "# $($cc --version | head -1)"
    run make CC=$cc test
done
run make CC=gcc test-asan
if echo 'int main(void){return 0;}' | clang -fsanitize=address -x c - -o /dev/null 2>/dev/null; then
    run make CC=clang test-asan
else
    echo; echo "## make CC=clang test-asan: NOT RUN (this machine has no clang sanitizer runtime)"
fi
echo
echo "## bash scripts/check-no-secrets.sh"
bash scripts/check-no-secrets.sh
make clean >/dev/null 2>&1
