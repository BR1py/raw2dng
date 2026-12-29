#!/usr/bin/env bash
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${1:-$root/build-raw2dng/raw2dng}
cmp <("$bin" -h) <("$bin" --help)
version=$("$bin" --version | tr -d '\r')
[[ $("$bin" --help | tr -d '\r') == "$version"$'\n\nUsage:'* ]]

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
# Keep the generated header outside the checkout.
mkdir source
cd source
generate() {
  cmake -DHEADER="$tmp/info.h" -P "$root/scripts/build-info.cmake"
}
generate
grep -qx '#define RAW2DNG_STATE "unknown"' ../info.h
git init -q
git -c user.name=Test -c user.email=test@example.invalid -c commit.gpgsign=false commit --allow-empty -qm fixture
git remote add origin 'https://user:dummy@example.org/owner/repo.git?token=hidden'
generate
grep -qx '#define RAW2DNG_STATE "clean"' ../info.h
grep -Fxq '#define RAW2DNG_ORIGIN "https://example.org/owner/repo.git"' ../info.h
touch new-file
generate
grep -qx '#define RAW2DNG_STATE "modified"' ../info.h
