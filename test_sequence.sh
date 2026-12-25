#!/usr/bin/env bash
#
# test_sequence.sh — End-to-end integration test for minigit
#
# Run from the repository root after compiling:
#   make
#   ./test_sequence.sh

set -euo pipefail

MINIGIT="${MINIGIT:-$(cd "$(dirname "$0")" && pwd)/build/minigit}"
TEST_DIR="$(mktemp -d)"

cleanup() {
    rm -rf "$TEST_DIR"
}
trap cleanup EXIT

cd "$TEST_DIR"

echo "=== minigit Integration Test ==="
echo ""

# ── Init ───────────────────────────────────────────────────────────────────
echo "--- Repository Initialization ---"
$MINIGIT init
[ -d .minigit/objects ] && echo "PASS: .minigit/objects exists" || echo "FAIL: .minigit/objects missing"
[ -d .minigit/refs/heads ] && echo "PASS: .minigit/refs/heads exists" || echo "FAIL: .minigit/refs/heads missing"
[ -f .minigit/HEAD ] && echo "PASS: .minigit/HEAD exists" || echo "FAIL: .minigit/HEAD missing"
echo ""

# ── Add and Status ─────────────────────────────────────────────────────────
echo "--- Staging Files ---"
echo "version 1" > file.txt
echo "hello world" > hello.txt
$MINIGIT add file.txt hello.txt
echo "Status after add:"
$MINIGIT status
echo ""

# ── First Commit ───────────────────────────────────────────────────────────
echo "--- First Commit ---"
$MINIGIT commit -m "Initial commit"
echo ""
echo "Log after first commit:"
$MINIGIT log
echo ""

# ── Modify and Recommit ───────────────────────────────────────────────────
echo "--- Second Commit ---"
echo "version 2" >> file.txt
$MINIGIT add file.txt
$MINIGIT commit -m "Update file.txt"
echo ""

# ── Third Commit ──────────────────────────────────────────────────────────
echo "--- Third Commit ---"
echo "goodbye" > bye.txt
$MINIGIT add bye.txt
$MINIGIT commit -m "Add farewell"
echo ""

echo "--- Full History ---"
$MINIGIT log
echo ""

echo "--- Reference Chain ---"
echo "HEAD:"
cat .minigit/HEAD
echo "refs/heads/main:"
cat .minigit/refs/heads/main
echo ""

echo "--- Object Store ---"
echo "Objects created:"
find .minigit/objects -type f | wc -l
find .minigit/objects -type f | sort
echo ""

echo "=== All integration tests completed ==="
