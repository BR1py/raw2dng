#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${1:-$root/build-raw2dng/raw2dng}
fixtures=${2:-$root/.tool-deps/test-fixtures}
source "$root/tests/fixtures.sh"
verify_fixtures TEST1.ARW TEST2_lossy_dng_converter.dng TEST5.ORF TEST6.dng \
  _DSF3051.RAF 2018-01-20_01-14_0792.NEF 09.canon.sraw1.cr2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

report=$("$bin" --analyse "$fixtures/TEST2_lossy_dng_converter.dng")
grep -Fq 'Image: Linear Raw' <<<"$report"
grep -Fq 'JPEG XL lossy, distance=0.5' <<<"$report"

"$bin" -o "$tmp" --preview-size 0 -c lossy_mosaic_tile --quality 85 "$fixtures/TEST6.dng"
report=$("$bin" --analyze "$tmp/TEST6.dng")
grep -Fq 'JPEG XL lossy, distance=1.45' <<<"$report"
grep -Fq 'Original RAW filename: 260950436_A7R5_V180F4.dng' <<<"$report"
grep -Fq 'Shot: 2026:09:26' <<<"$report"
grep -Fq 'Camera: SONY ILCE-7RM5' <<<"$report"
grep -Fq 'Lens: Voigtlander APO-LANTHAR 180mm F4' <<<"$report"
grep -Fq 'Aperture: f/4.0' <<<"$report"
grep -Fq 'Exposure time (s): 1/160' <<<"$report"
grep -Fq 'ISO: 100' <<<"$report"
grep -Eq '.+ raw2dng .+ JXL distance=1.45 quality=85' <<<"$report"

"$bin" -o "$tmp" --preview-size 0 "$fixtures/TEST5.ORF"
report=$("$bin" --analyze "$tmp/TEST5.dng")
grep -Fq 'Image: CFA mosaic 2x2' <<<"$report"
grep -Fq 'JPEG XL lossless' <<<"$report"
grep -Fq 'Original RAW filename: TEST5.ORF' <<<"$report"

"$bin" -o "$tmp" --preview-size 0 --physical-crop-margin-pct 35,35 "$fixtures/TEST1.ARW"
report=$("$bin" --analyze "$tmp/TEST1.dng")
grep -Fq 'Image: CFA mosaic 2x2' <<<"$report"
grep -Fq 'JPEG XL lossless' <<<"$report"
grep -Fq 'Original RAW filename: TEST1.ARW' <<<"$report"
grep -Fq 'Camera: SONY ILCE-7RM5' <<<"$report"

check_raw_conversion() {
  local source=$1 layout=$2 model=$3 report
  "$bin" -o "$tmp" --preview-size 0 "$fixtures/$source"
  report=$("$bin" --analyze "$tmp/${source%.*}.dng" | tr -d '\r')
  grep -Fq "Image: $layout," <<<"$report"
  grep -Fq 'JPEG XL lossless' <<<"$report"
  grep -Fxq "Original RAW filename: $source" <<<"$report"
  grep -Eq "^Camera: .*$model$" <<<"$report"
}

check_raw_conversion _DSF3051.RAF 'CFA mosaic 6x6' X-Pro2
check_raw_conversion 2018-01-20_01-14_0792.NEF 'CFA mosaic 2x2' D5600
check_raw_conversion 09.canon.sraw1.cr2 'Linear Raw' 'EOS 5D Mark II'

# ExifTool provides an independent check when it is installed.
if command -v exiftool >/dev/null; then
  exiftool -q -q -s3 -HistoryParameters "$tmp/TEST6.dng" |
    grep -F 'JXL distance=1.45 quality=85'
  [[ $(exiftool -q -q -s3 -SonyModelID "$tmp/TEST1.dng") == ILCE-7RM5 ]]
  [[ $(exiftool -q -q -s3 -ShutterCount "$tmp/TEST1.dng") == 4730 ]]
fi
