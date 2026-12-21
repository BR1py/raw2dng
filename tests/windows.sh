#!/usr/bin/env bash
# Run a portable Windows ZIP without access to the build's DLL search path.
set -euo pipefail
archive=${1:?expected Windows ZIP}
root=$(cd "$(dirname "$0")/.." && pwd)
fixtures=${2:-$root/.tool-deps/test-fixtures}
source "$root/tests/fixtures.sh"
verify_fixtures TEST6.dng TEST5.ORF
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
unzip -q "$archive" -d "$tmp/app"
cp "$fixtures/TEST6.dng" "$tmp/input photo.dng"
cp "$fixtures/TEST5.ORF" "$tmp/camera image.ORF"
cd "$tmp"
unset WINEPATH
export WINEDEBUG=-all LC_ALL=C LANG=C
wine64 app/raw2dng.exe --version >version.txt
grep -F 'Build: Windows x86_64' version.txt
wine64 app/raw2dng.exe -o 'test output' --preview-size 0 -c lossy_mosaic_tile --quality 85 'input photo.dng'
wine64 app/raw2dng.exe --analyse 'test output\input photo.dng' >report.txt
grep -F 'JPEG XL lossy, distance=1.45' report.txt
grep -F 'JXL distance=1.45 quality=85' report.txt

wine64 app/raw2dng.exe --preview-size 0 -o 'test output' 'camera image.ORF'
wine64 app/raw2dng.exe --analyze 'test output\camera image.dng' >camera.txt
grep -F 'Original RAW filename: camera image.ORF' camera.txt
grep -F 'JPEG XL lossless' camera.txt
