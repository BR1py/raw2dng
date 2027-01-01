#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build_dir="$root/build-linux"
deps_dir="$root/.tool-deps/linux"
jobs=${JOBS:-4}
offline=false
die() { echo "error: $*" >&2; exit 1; }
while (($#)); do
  case $1 in
    --help|-h) echo "Usage: ./build-linux.sh [--offline] [--jobs N]"; exit 0 ;;
    --offline) offline=true ;;
    --jobs) shift; jobs=${1:?missing job count} ;;
    *) die "unknown option: $1" ;;
  esac
  shift
done
[[ $jobs =~ ^[1-9][0-9]*$ ]] || die 'invalid job count'
[[ $(uname -s) == Linux && $(uname -m) == x86_64 ]] || die 'requires an x86-64 Linux host'

mkdir -p "$deps_dir/downloads" "$deps_dir/src"
exec 9>"$deps_dir/.build.lock"
flock 9
source "$root/scripts/libraw-source.sh"
source "$root/scripts/libdngio-source.sh"
source "$root/scripts/exiv2-source.sh"

prefix="$deps_dir/prefix"
cmake -G Ninja -S "$root/external/libjxl" -B "$deps_dir/build-jpeg-xl" \
  -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
  -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF -DJPEGXL_STATIC=ON \
  -DJPEGXL_ENABLE_TOOLS=OFF -DJPEGXL_ENABLE_JPEGLI=OFF -DJPEGXL_ENABLE_SJPEG=OFF \
  -DJPEGXL_ENABLE_EXAMPLES=OFF -DJPEGXL_ENABLE_BENCHMARK=OFF \
  -DJPEGXL_ENABLE_MANPAGES=OFF -DJPEGXL_ENABLE_DOXYGEN=OFF \
  -DJPEGXL_FORCE_SYSTEM_BROTLI=ON -DJPEGXL_FORCE_SYSTEM_HWY=OFF
cmake --build "$deps_dir/build-jpeg-xl" --parallel "$jobs"
cmake --install "$deps_dir/build-jpeg-xl"

export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
cmake -G Ninja -S "$root" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release \
  -DRAW2DNG_PORTABLE_LINUX=ON "-DCMAKE_PREFIX_PATH=$prefix" \
  "-DEXIV2_ARCHIVE=$exiv2_archive" "-DLIBRAW_SOURCE_ROOT=$raw_source" "-DLIBDNGIO_SOURCE_DIR=$dngio_source"
cmake --build "$build_dir" --parallel "$jobs"
bash "$root/tests/linux-portable.sh" "$build_dir/raw2dng"

version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build_dir/CMakeCache.txt")
package="raw2dng-$version-linux-x86_64"
stage=$(mktemp -d "$build_dir/package.XXXXXX")
trap 'rm -rf "$stage"' EXIT
destination="$stage/$package"
mkdir -p "$destination/licenses/LibRaw" "$destination/licenses/Exiv2" "$destination/scripts"
strip -o "$destination/raw2dng" "$build_dir/raw2dng"
cp "$root"/{README.md,BUILD.md,COPYING,LICENSING.md} "$destination/"
cp "$root/scripts/build_profile_index.py" "$destination/scripts/"
cp "$dngio_source/LICENSE" "$destination/licenses/libdngio.txt"
cp "$root/external/picojson/LICENSE" "$destination/licenses/PicoJSON.txt"
cp "$raw_source"/{COPYRIGHT,LICENSE.LGPL,LICENSE.CDDL} "$destination/licenses/LibRaw/"
cp "$build_dir/_deps/exiv2-src"/{COPYING,LICENSE.txt} "$destination/licenses/Exiv2/"
jxl="$root/external/libjxl"
cp "$jxl/LICENSE" "$destination/licenses/JPEG-XL.txt"
cp "$jxl/third_party/highway/LICENSE" "$destination/licenses/Highway.txt"
cp "$jxl/third_party/highway/LICENSE-BSD3" "$destination/licenses/Highway-BSD3.txt"
cp "$jxl/third_party/skcms/LICENSE" "$destination/licenses/skcms.txt"
for name in libjpeg62-turbo-dev zlib1g-dev libtiff-dev libexpat1-dev \
            libbrotli-dev libjbig-dev libwebp-dev libzstd-dev liblzma-dev libdeflate-dev \
            liblerc-dev libstdc++-12-dev libgcc-12-dev gcc-12-base; do
  if [[ -f /usr/share/doc/$name/copyright ]]; then
    cp "/usr/share/doc/$name/copyright" "$destination/licenses/$name.txt"
  fi
done
tar -czf "$stage/$package.tar.gz" -C "$stage" "$package"
mv "$stage/$package.tar.gz" "$build_dir/"
echo "Built $build_dir/$package.tar.gz"
