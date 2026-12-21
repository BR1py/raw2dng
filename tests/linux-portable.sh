#!/usr/bin/env bash
set -euo pipefail
binary=${1:?expected a portable raw2dng executable}
# Check the ELF directly so a library found on the build host cannot mask a dependency.
needed=$(readelf -d "$binary" | sed -n 's/.*(NEEDED).*\[\(.*\)\].*/\1/p')
if [[ -z $needed ]] || grep -Ev '^(lib(c|m|pthread|dl|rt)\.so\.[0-9]+|ld-linux-x86-64\.so\.2)$' <<<"$needed"; then
  echo "unexpected Linux runtime dependencies" >&2
  exit 1
fi
glibc=$(readelf --version-info "$binary" | grep -oE 'GLIBC_[0-9.]+' | cut -d_ -f2 | sort -Vu | tail -1)
if [[ $(printf '%s\n' "$glibc" 2.36 | sort -V | tail -1) != 2.36 ]]; then
  echo "requires glibc $glibc, expected 2.36 or older" >&2
  exit 1
fi
"$binary" --version
