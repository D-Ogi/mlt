#!/bin/bash
# Quick clang-format check for the placebo module.
# Usage: bash scripts/check-format.sh [--fix]
#
# CI uses clang-format 14 exactly. Install locally:
#   pip install clang-format==14.0.6
#
# --fix : format files in-place (without it, only reports violations)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# Find clang-format-14 (prefer pip-installed, then CraftRoot, then PATH)
CF=""
for candidate in \
    "$HOME/AppData/Roaming/Python/Python314/Scripts/clang-format.exe" \
    "$HOME/AppData/Roaming/Python/Python313/Scripts/clang-format.exe" \
    "$HOME/AppData/Roaming/Python/Python312/Scripts/clang-format.exe" \
    "/c/CraftRoot/bin/clang-format.exe" \
    ; do
    if [ -x "$candidate" ]; then
        CF="$candidate"
        break
    fi
done

if [ -z "$CF" ] && command -v clang-format >/dev/null 2>&1; then
    CF=clang-format
fi

if [ -z "$CF" ]; then
    echo "ERROR: clang-format not found. Install with: pip install clang-format==14.0.6" >&2
    exit 1
fi

VERSION=$("$CF" --version 2>&1)
echo "Using: $CF ($VERSION)"

# Warn if not version 14 (CI uses 14 exactly)
if ! echo "$VERSION" | grep -q "version 14\."; then
    echo "WARNING: CI uses clang-format 14. Install matching version: pip install clang-format==14.0.6"
fi

# Collect source files in the placebo module
FILES=(
    "$REPO_ROOT"/src/modules/placebo/*.c
    "$REPO_ROOT"/src/modules/placebo/*.h
)

# Filter to existing files only
EXISTING=()
for f in "${FILES[@]}"; do
    [ -f "$f" ] && EXISTING+=("$f")
done

if [ ${#EXISTING[@]} -eq 0 ]; then
    echo "No source files found in src/modules/placebo/"
    exit 1
fi

echo "Checking ${#EXISTING[@]} files..."

if [ "${1:-}" = "--fix" ]; then
    "$CF" -style=file -i "${EXISTING[@]}"
    echo "Formatted ${#EXISTING[@]} files."
else
    if "$CF" --dry-run --Werror -style=file -i "${EXISTING[@]}" 2>&1; then
        echo "All files pass clang-format check."
    else
        echo ""
        echo "Format violations found. Run with --fix to auto-format:"
        echo "  bash scripts/check-format.sh --fix"
        exit 1
    fi
fi
