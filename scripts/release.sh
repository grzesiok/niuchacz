#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

if ! git rev-parse --git-dir >/dev/null 2>&1; then
  echo "This script must run inside a git repository." >&2
  exit 1
fi

if [[ ! -f VERSION ]]; then
  echo "VERSION file not found." >&2
  exit 1
fi

CURRENT="$(tr -d '\n' < VERSION)"
if [[ ! "$CURRENT" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "VERSION must be SemVer-like: X.Y.Z (found: $CURRENT)" >&2
  exit 1
fi

LAST_TAG="$(git describe --tags --abbrev=0 2>/dev/null || true)"
if [[ -n "$LAST_TAG" ]]; then
  LAST_TAG="${LAST_TAG#v}"
fi

# Allow a manual override for a release if a tag is already present.
if [[ -n "$LAST_TAG" ]] && [[ "$CURRENT" == "$LAST_TAG" ]]; then
  echo "Current VERSION matches latest tag ($LAST_TAG); no bump needed."
  exit 0
fi

COMMITS=$(git log --pretty=format:%s ${LAST_TAG:+${LAST_TAG}..HEAD} 2>/dev/null || git log --pretty=format:%s)
if [[ -z "$COMMITS" ]]; then
  echo "No commits found; leaving version unchanged at $CURRENT" >&2
  exit 0
fi

BUMP="patch"
while IFS= read -r line; do
  case "$line" in
    feat\!:\ *|feat\!\(*|BREAKING\ CHANGE:\ *)
      BUMP="major"
      ;;
    feat:\ *|feat\(*|fix:\ *|perf:\ *)
      if [[ "$BUMP" != "major" ]]; then
        BUMP="minor"
      fi
      ;;
    fix:\ *|perf:\ *)
      if [[ "$BUMP" == "patch" ]]; then
        BUMP="patch"
      fi
      ;;
  esac
done <<< "$COMMITS"

IFS='.' read -r MAJOR MINOR PATCH <<< "$CURRENT"
case "$BUMP" in
  major)
    MAJOR=$((MAJOR + 1)); MINOR=0; PATCH=0 ;;
  minor)
    MINOR=$((MINOR + 1)); PATCH=0 ;;
  patch|*)
    PATCH=$((PATCH + 1)) ;;
esac

NEW_VERSION="${MAJOR}.${MINOR}.${PATCH}"
printf '%s\n' "$NEW_VERSION" > VERSION
printf 'Version bumped from %s to %s (%s)\n' "$CURRENT" "$NEW_VERSION" "$BUMP"

echo "Next step: git add VERSION && git commit -m \"chore(release): v${NEW_VERSION}\" && git tag v${NEW_VERSION}"
