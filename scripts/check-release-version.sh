#!/usr/bin/env bash
# Release version gate: the four version sources must agree and the
# CHANGELOG must carry the matching section — the same checks a release
# workflow enforces, runnable on the machine before tagging.
#
#   scripts/check-release-version.sh            # the checked-in alignment
#   scripts/check-release-version.sh v0.1.0     # a specific tag
#
# VERSION is the single source of truth; a tag argument only asserts that
# the tag points at it.

set -euo pipefail

repo="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo"

fail() { echo "FAIL: $1" >&2; exit 1; }

tag="${1:-}"
if [[ -n "$tag" ]]; then
  stripped="${tag#v}"
  [[ "$tag" == "v$stripped" ]] || { echo "tag must look like v<version> (got '$tag')" >&2; exit 1; }
fi

[[ -f VERSION ]] || fail "VERSION file is missing"
version="$(tr -d '[:space:]' < VERSION)"
[[ -n "$version" ]] || fail "VERSION file is empty"
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "VERSION '$version' is not x.y.z"
if [[ -n "$tag" ]]; then
  [[ "$stripped" == "$version" ]] || fail "tag '$tag' does not match VERSION $version"
fi

grep -q "^## \[${version}\]" CHANGELOG.md \
  || fail "CHANGELOG.md has no '## [${version}]' section"
grep -q "(define iris-version \"${version}\")" racket/iris/version.rkt \
  || fail "racket/iris/version.rkt is not ${version}"
grep -q "(version . \"${version}\")" rivet.rktd \
  || fail "rivet.rktd version is not ${version}"

echo "OK: VERSION, CHANGELOG.md, racket/iris/version.rkt and rivet.rktd agree on ${version}"
