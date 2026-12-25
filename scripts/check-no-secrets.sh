#!/usr/bin/env bash
# check-no-secrets.sh - fail if a tracked file looks like it contains a secret.
#
# Grep-based and offline (no network, no extra tools). It checks:
#   1. tracked file NAMES that should never be committed (.env, *.pem, id_rsa ...)
#   2. file CONTENTS for well-known key formats and for assignments such as
#      password = "<long literal>"
# It is a safety net, not a guarantee: run it in CI and before every push.
#
#   bash scripts/check-no-secrets.sh          scan every file git tracks
#   bash scripts/check-no-secrets.sh --all    also scan untracked, non-ignored files
#
# A line can be allowed explicitly by ending it with:  # secret-scan: allow
set -u
cd "$(dirname "$0")/.." || exit 2

if git rev-parse --git-dir >/dev/null 2>&1; then
    if [ "${1:-}" = "--all" ]; then
        files="$(git ls-files --cached --others --exclude-standard)"
    else
        files="$(git ls-files)"
    fi
else
    files="$(find . -type f -not -path './.git/*' -not -path './build*/*' | sed 's|^\./||')"
fi
self="scripts/check-no-secrets.sh"
bad=0

# 1. file names
while IFS= read -r f; do
    [ -z "$f" ] && continue
    base="$(basename "$f")"
    case "$base" in
        .env.example|.env.sample|.env.template) continue ;;
        .env|.env.*|*.pem|*.key|*.p12|*.pfx|*.jks|*.keystore|id_rsa|id_dsa|id_ecdsa|id_ed25519|credentials.json|secrets.json|*.kdbx)
            echo "SECRET-LOOKING FILE IS TRACKED: $f"; bad=1 ;;
    esac
done <<< "$files"

# 2. contents
PATTERNS=(
    '-----BEGIN [A-Z ]*PRIVATE KEY-----'
    'AKIA[0-9A-Z]{16}'
    'gh[pousr]_[A-Za-z0-9]{36,}'
    'github_pat_[A-Za-z0-9_]{20,}'
    'xox[baprs]-[A-Za-z0-9-]{10,}'
    'AIza[0-9A-Za-z_-]{35}'
    'sk-[A-Za-z0-9]{32,}'
    'eyJ[A-Za-z0-9_-]{10,}\.eyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}'
    '(password|passwd|secret|token|api[_-]?key|private[_-]?key)[A-Za-z_]*[[:space:]]*[:=][[:space:]]*["'"'"'][^"'"'"'$<{ ][^"'"'"']{7,}["'"'"']'
)
while IFS= read -r f; do
    [ -z "$f" ] && continue
    [ "$f" = "$self" ] && continue
    [ -f "$f" ] || continue
    # skip binary files (git's own heuristic: a NUL byte in the first 8000 bytes)
    if head -c 8000 "$f" | LC_ALL=C grep -q -P '\x00' 2>/dev/null; then continue; fi
    for pat in "${PATTERNS[@]}"; do
        hits="$(LC_ALL=C grep -n -i -E -- "$pat" "$f" 2>/dev/null | grep -v 'secret-scan: allow')"
        if [ -n "$hits" ]; then
            while IFS= read -r line; do
                echo "POSSIBLE SECRET in $f:$line" | cut -c1-160
            done <<< "$hits"
            bad=1
        fi
    done
done <<< "$files"

if [ "$bad" -ne 0 ]; then
    echo
    echo "check-no-secrets: FAILED. Remove the secret, rotate it if it was ever pushed, and use environment variables."
    exit 1
fi
echo "check-no-secrets: OK ($(echo "$files" | grep -c .) files scanned)"
