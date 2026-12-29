#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
fixtures="$root/.tool-deps/test-fixtures"
revision=fa50903bb60a17dea342cd32dabdd4d513d399e8
git lfs version >/dev/null
mkdir -p "$(dirname "$fixtures")"
if [[ ! -e $fixtures ]]; then
  GIT_LFS_SKIP_SMUDGE=1 git clone --no-checkout \
    https://github.com/BR1py/darktable-dngio-fixtures.git "$fixtures"
fi
git -C "$fixtures" lfs install --local
if ! git -C "$fixtures" cat-file -e "$revision^{commit}" 2>/dev/null; then
  git -C "$fixtures" fetch origin "$revision"
fi
if [[ $(git -C "$fixtures" rev-parse --verify HEAD) != "$revision" ]] ||
   [[ ! -f $fixtures/SHA256SUMS ]]; then
  GIT_LFS_SKIP_SMUDGE=1 git -C "$fixtures" checkout --detach "$revision"
fi
git -C "$fixtures" lfs pull --include='TEST1.ARW,TEST2_lossy_dng_converter.dng,TEST5.ORF,TEST6.dng,raw-pixls-us/**' --exclude=''
source "$root/tests/fixtures.sh"
verify_fixtures TEST1.ARW TEST2_lossy_dng_converter.dng TEST5.ORF TEST6.dng \
  raw-pixls-us/_DSF3051.RAF raw-pixls-us/2018-01-20_01-14_0792.NEF raw-pixls-us/09.canon.sraw1.cr2
