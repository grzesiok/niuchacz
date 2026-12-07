#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

if [[ ! -f VERSION ]]; then
  echo "VERSION file not found." >&2
  exit 1
fi

BASE="$(tr -d '\n' < VERSION)"
if [[ ! "$BASE" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "VERSION must be SemVer-like: X.Y.Z (found: $BASE)" >&2
  exit 1
fi

DATE="$(date +%Y%m%d)"
# Snapshot suffix: +<year><month><day>-SNAPSHOT
printf '%s+%s-SNAPSHOT\n' "$BASE" "$DATE"
