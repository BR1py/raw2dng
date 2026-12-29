#!/usr/bin/env bash
# Build with the platform codec packages and the pinned LibRaw source.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
deps_dir="$root/.tool-deps"
offline=false
die() { echo "error: $*" >&2; exit 1; }
mkdir -p "$deps_dir/src" "$deps_dir/downloads"
source "$root/scripts/libraw-source.sh"
source "$root/scripts/libdngio-source.sh"
source "$root/scripts/exiv2-source.sh"

build_dir="$root/build-raw2dng"
args=(-DCMAKE_BUILD_TYPE=Release "-DEXIV2_ARCHIVE=$exiv2_archive"
      "-DLIBRAW_SOURCE_ROOT=$raw_source" "-DLIBDNGIO_SOURCE_DIR=$dngio_source")
if [[ ${MSYSTEM:-} == UCRT64 ]]; then
  args+=(-G Ninja)
fi
cmake -S "$root" -B "$build_dir" "${args[@]}"
cmake --build "$build_dir" --parallel 4
