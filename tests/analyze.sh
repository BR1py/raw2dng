#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
bin=${1:-$root/build-raw2dng/raw2dng}
fixtures=${2:-$root/.tool-deps/test-fixtures}
source "$root/tests/fixtures.sh"
verify_fixtures TEST1.ARW TEST2_lossy_dng_converter.dng TEST5.ORF TEST6.dng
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

DNGRAW_PROFILES="$tmp/unavailable.sqlite" "$bin" --profiles none -o "$tmp" --preview-size 0 "$fixtures/TEST5.ORF"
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
  local source=$1 name=${1##*/} layout=$2 model=$3 report
  verify_fixtures "$source"
  "$bin" -o "$tmp" --preview-size 0 "$fixtures/$source"
  report=$("$bin" --analyze "$tmp/${name%.*}.dng" | tr -d '\r')
  grep -Fq "Image: $layout," <<<"$report"
  grep -Fq 'JPEG XL lossless' <<<"$report"
  grep -Fxq "Original RAW filename: $name" <<<"$report"
  grep -Eq "^Camera: .*$model$" <<<"$report"
}

check_raw_conversion raw-pixls-us/_DSF3051.RAF 'CFA mosaic 6x6' X-Pro2
check_raw_conversion raw-pixls-us/2018-01-20_01-14_0792.NEF 'CFA mosaic 2x2' D5600
check_raw_conversion raw-pixls-us/09.canon.sraw1.cr2 'Linear Raw' 'EOS 5D Mark II'

# ExifTool provides an independent check when it is installed.
if command -v exiftool >/dev/null; then
  mkdir "$tmp/embedded-lens"
  report=$("$bin" --profiles none --dng-version 1.4 --compression uncompressed \
    --preview-size 0 -o "$tmp/embedded-lens" "$fixtures/raw-pixls-us/_DSF3051.RAF")
  grep -Fq 'Camera: default calibration' <<<"$report"
  grep -Fq 'Lens: embedded camera corrections (warp, vignetting)' <<<"$report"
  [[ $(exiftool -q -q -s3 -IFD0:OpcodeList3 "$tmp/embedded-lens/_DSF3051.dng") == 'FixVignetteRadial, WarpRectilinear' ]]
  [[ $(exiftool -q -q -s3 -DNGBackwardVersion "$tmp/embedded-lens/_DSF3051.dng") == 1.3.0.0 ]]

  "$bin" --profiles none --preview-size 0 --effort 1 -o "$tmp" "$fixtures/TEST2_lossy_dng_converter.dng"
  [[ $(exiftool -q -q -n -s3 -IFD0:BaselineExposure "$tmp/TEST2_lossy_dng_converter.dng") == 0.35 ]]

  if command -v python3 >/dev/null; then
    mkdir -p "$tmp/profile-lookup/DNGTemplates" "$tmp/profile-output"
    cp "$fixtures/TEST6.dng" "$tmp/profile-lookup/DNGTemplates/sony-style.dng"
    python3 "$root/helpers/build_profile_index.py" "$tmp/profile-lookup"
    "$bin" --profiles "$tmp/profile-lookup/profiles.sqlite" -cp sony-style --preview-size 0 \
      --crop-margin-px 12,12 --effort 1 -o "$tmp/profile-output" "$fixtures/TEST1.ARW"
    [[ $(exiftool -q -q -s3 -IFD0:ProfileName "$tmp/profile-output/TEST1.dng") == Embedded ]]
  fi

  exiftool -q -q -s3 -HistoryParameters "$tmp/TEST6.dng" |
    grep -F 'JXL distance=1.45 quality=85'
  [[ $(exiftool -q -q -s3 -SonyModelID "$tmp/TEST1.dng") == ILCE-7RM5 ]]
  [[ $(exiftool -q -q -n -s3 -ShutterCount "$tmp/TEST1.dng") == 4730 ]]

  mkdir "$tmp/single"
  "$bin" -o "$tmp/single" --preview-size 12 --crop-margin-px 12,12 \
    -c lossy_mosaic_single --distance 0.71 "$fixtures/TEST6.dng"
  single="$tmp/single/TEST6.dng"
  grep -Fq 'JPEG XL lossy, distance=0.71 (strips)' <<<"$("$bin" --analyze "$single")"
  [[ $(exiftool -q -q -n -s3 -DefaultCropOrigin "$single") == '12 12' ]]
  exiftool -q -q -b -PreviewImage "$single" > "$tmp/preview.jpg"
  [[ -s "$tmp/preview.jpg" ]]
fi
