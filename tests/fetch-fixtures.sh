#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
fixtures="$root/.tool-deps/test-fixtures"
revision=b20b99b7622d11c59ba352982c889066a88f1ef4
git lfs version >/dev/null
mkdir -p "$(dirname "$fixtures")"
if [[ ! -e $fixtures ]]; then
  GIT_LFS_SKIP_SMUDGE=1 git clone --no-checkout \
    https://github.com/BR1py/darktable-dngio-fixtures.git "$fixtures"
fi
if [[ $(git -C "$fixtures" rev-parse --verify HEAD) != "$revision" ]] ||
   [[ ! -f $fixtures/SHA256SUMS ]]; then
  GIT_LFS_SKIP_SMUDGE=1 git -C "$fixtures" checkout --detach "$revision"
fi
git -C "$fixtures" lfs pull --include='TEST1.ARW,TEST2_lossy_dng_converter.dng,TEST5.ORF,TEST6.dng' --exclude=''
source "$root/tests/fixtures.sh"
verify_fixtures TEST1.ARW TEST2_lossy_dng_converter.dng TEST5.ORF TEST6.dng

# These samples are hosted separately from the Git LFS fixtures.
download=$(mktemp -d "$fixtures/.pixls.XXXXXX")
trap 'rm -rf "$download"' EXIT

fetch_pixls_fixture() {
  local name=$1 source_path=$2
  if [[ -f $fixtures/$name ]]; then
    verify_fixtures "$name"
    return
  fi
  curl -fsSL --retry 3 "https://raw.pixls.us/data-unique/$source_path/$name" \
    -o "$download/$name"
  fixtures="$download" verify_fixtures "$name"
  mv "$download/$name" "$fixtures/"
}

fetch_pixls_fixture _DSF3051.RAF Fujifilm/X-Pro2
fetch_pixls_fixture 2018-01-20_01-14_0792.NEF Nikon/D5600
fetch_pixls_fixture 09.canon.sraw1.cr2 Canon/EOS%205D%20Mark%20II
