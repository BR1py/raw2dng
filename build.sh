#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build_dir="$root/build-raw2dng"
deps_dir="$root/.tool-deps"
jobs=${JOBS:-4}
offline=false
force_local=false
cmake_args=()
usage() {
  cat <<HELP
Usage: ./build.sh [options] [-- additional CMake options]
  --build-dir DIR       target build directory (default: build-raw2dng)
  --deps-dir DIR        shared local dependency cache (default: .tool-deps)
  --jobs N             parallel jobs (default: JOBS or 4)
  --offline            prohibit downloads; use available sources/libraries
  --local-deps         download development packages into the local cache
                       and build local libjxl/LibRaw, even if system copies exist
  --help               show this help

Uses installed libraries where suitable; missing development packages are
fetched with APT and extracted locally, without sudo or package installation.
Requires a working C/C++ toolchain, CMake, pkg-config, Python 3 and Git.
APT/dpkg-deb are required only when development packages must be fetched.
Environment: DNG_SDK_ROOT, LIBRAW_SOURCE_ROOT, JOBS.
HELP
}
die() { echo "error: $*" >&2; exit 1; }
while (($#)); do
  case $1 in
    --help|-h) usage; exit 0 ;;
    --offline) offline=true; shift ;;
    --local-deps) force_local=true; shift ;;
    --build-dir|--deps-dir|--jobs)
      (($# >= 2)) || die "missing value for $1"
      case $1 in --build-dir) build_dir=$2 ;; --deps-dir) deps_dir=$2 ;; --jobs) jobs=$2 ;; esac
      shift 2 ;;
    --) shift; cmake_args=("$@"); break ;;
    *) die "unknown option: $1 (use --help)" ;;
  esac
done
[[ $jobs =~ ^[1-9][0-9]*$ ]] || die '--jobs must be a positive integer'
[[ $EUID != 0 ]] || die 'Run the build as your normal user, without sudo.'
for command_name in cmake pkg-config python3 cc c++; do
  command -v "$command_name" >/dev/null || die "missing build tool: $command_name; run ./install-deps.sh first"
done
build_dir=$(python3 -c 'import os,sys; print(os.path.abspath(sys.argv[1]))' "$build_dir")
deps_dir=$(python3 -c 'import os,sys; print(os.path.abspath(sys.argv[1]))' "$deps_dir")
mkdir -p "$deps_dir/src" "$deps_dir/downloads" "$deps_dir/prefix"
command -v flock >/dev/null || die 'missing flock (util-linux)'
exec 9>"$deps_dir/.build.lock"
flock 9
prefix="$deps_dir/prefix"
triplet=$(dpkg-architecture -qDEB_HOST_MULTIARCH 2>/dev/null || cc -dumpmachine)
sysroot="$deps_dir/sysroot"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig:$sysroot/usr/lib/$triplet/pkgconfig:$sysroot/usr/lib/pkgconfig:$sysroot/usr/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
cmake_prefix="$prefix;$sysroot/usr${CMAKE_PREFIX_PATH:+;$CMAKE_PREFIX_PATH}"
# Core development libraries come from the host's own distro, not another release.
modules=(libjpeg zlib libtiff-4 lcms2 libbrotlienc expat)
packages=(libjpeg-dev zlib1g-dev libtiff-dev liblcms2-dev libbrotli-dev libexpat1-dev)
missing=()
for i in "${!modules[@]}"; do
  if { $force_local && ! $offline; } || ! pkg-config --exists "${modules[$i]}"; then missing+=("${packages[$i]}"); fi
done
if ((${#missing[@]})); then
  $offline && die "missing local development packages: ${missing[*]}; retry without --offline"
  for command_name in apt-get dpkg-deb; do command -v "$command_name" >/dev/null || die "missing $command_name (Debian/Ubuntu required for local packages)"; done
  python3 "$root/scripts/fetch-deb-deps.py" "$deps_dir" "${missing[@]}"
fi
runtime_dirs="$prefix/lib:$sysroot/usr/lib/$triplet:$sysroot/lib/$triplet:$sysroot/usr/lib"
export LD_LIBRARY_PATH="$runtime_dirs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# Every dependency and the final build share these search paths and runtime paths.
common=(-U 'TIFF_*' -U 'JPEG_*' -U 'PNG_*' -U 'ZLIB_*' -U 'HWY_LIBRARY'
        -U 'pkgcfg_lib_*' -U '__pkg_config_checked_*'
        -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$cmake_prefix"
        "-DCMAKE_BUILD_RPATH=${runtime_dirs//:/;}" "-DCMAKE_INSTALL_RPATH=${runtime_dirs//:/;}")
sdk=${DNG_SDK_ROOT:-$root/external/adobe-dng-sdk}
[[ -f "$sdk/source/dng_host.h" ]] || die "invalid DNG_SDK_ROOT: $sdk"
if $force_local || ! pkg-config --atleast-version=0.11 libjxl || ! pkg-config --atleast-version=0.11 libjxl_threads; then
  jxl_source="$root/external/adobe-dng-sdk/libjxl"
  [[ -f "$jxl_source/CMakeLists.txt" ]] || die "matching libjxl source not found: $jxl_source"
  cmake -S "$jxl_source" -B "$deps_dir/build-jxl" "${common[@]}" \
    "-DCMAKE_INSTALL_PREFIX=$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=ON -DJPEGXL_STATIC=OFF \
    -DJPEGXL_ENABLE_TOOLS=OFF -DJPEGXL_ENABLE_JPEGLI=OFF -DJPEGXL_ENABLE_SJPEG=OFF \
    -DJPEGXL_ENABLE_EXAMPLES=OFF -DJPEGXL_ENABLE_BENCHMARK=OFF \
    -DJPEGXL_ENABLE_MANPAGES=OFF -DJPEGXL_ENABLE_DOXYGEN=OFF \
    -DJPEGXL_FORCE_SYSTEM_BROTLI=ON -DJPEGXL_FORCE_SYSTEM_HWY=OFF
  cmake --build "$deps_dir/build-jxl" --parallel "$jobs"
  cmake --install "$deps_dir/build-jxl"
fi

if $force_local || [[ -n ${LIBRAW_SOURCE_ROOT:-} ]] || ! pkg-config --atleast-version=0.22 libraw; then
  source "$root/scripts/libraw-source.sh"
  cmake -S "$root/scripts/libraw" -B "$deps_dir/build-libraw" "${common[@]}" \
    "-DLIBRAW_SOURCE_ROOT=$raw_source" "-DCMAKE_INSTALL_PREFIX=$prefix" -DCMAKE_INSTALL_LIBDIR=lib
  cmake --build "$deps_dir/build-libraw" --parallel "$jobs"
  cmake --install "$deps_dir/build-libraw"
fi
source "$root/scripts/exiv2-source.sh"
cmake -S "$root" -B "$build_dir" "${common[@]}" "-DEXIV2_ARCHIVE=$exiv2_archive" "-DDNG_SDK_ROOT=$sdk" "${cmake_args[@]}"
cmake --build "$build_dir" --parallel "$jobs"
"$build_dir/raw2dng" --version
echo "Built: $build_dir/raw2dng"
