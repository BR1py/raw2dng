#!/usr/bin/env bash
# Build with the platform codec packages and the pinned LibRaw source.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
deps_dir="$root/.tool-deps"
offline=false
die() { echo "error: $*" >&2; exit 1; }
mkdir -p "$deps_dir/src" "$deps_dir/downloads"
source "$root/scripts/libraw-source.sh"
source "$root/scripts/exiv2-source.sh"

build_dir="$root/build-raw2dng"
args=(-DCMAKE_BUILD_TYPE=Release "-DEXIV2_ARCHIVE=$exiv2_archive")
if [[ ${MSYSTEM:-} == UCRT64 ]]; then
  args+=(-G Ninja "-DLIBRAW_SOURCE_ROOT=$raw_source")
else
  prefix="$deps_dir/ci-prefix"
  cmake -S "$root/scripts/libraw" -B "$deps_dir/build-libraw" \
    "-DLIBRAW_SOURCE_ROOT=$raw_source" "-DCMAKE_INSTALL_PREFIX=$prefix" -DCMAKE_INSTALL_LIBDIR=lib
  cmake --build "$deps_dir/build-libraw" --parallel 4
  cmake --install "$deps_dir/build-libraw"
  export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
  args+=("-DCMAKE_PREFIX_PATH=$prefix" "-DCMAKE_BUILD_RPATH=$prefix/lib")
fi
cmake -S "$root" -B "$build_dir" "${args[@]}"
cmake --build "$build_dir" --parallel 4
