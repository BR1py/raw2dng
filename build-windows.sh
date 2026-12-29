#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
build_dir="$root/build-windows"
deps_dir="$root/.tool-deps/windows"
jobs=${JOBS:-4}
offline=false
die() { echo "error: $*" >&2; exit 1; }
while (($#)); do
  case $1 in
    --help|-h)
      echo "Usage: ./build-windows.sh [--offline] [--jobs N]"
      echo "Requires CMake, Ninja, pkgconf, Python 3, Git, curl, dpkg-deb and GNU tar with zstd."
      echo "Optional paths: UCRT64_ROOT, LIBRAW_SOURCE_ROOT, LIBDNGIO_SOURCE_DIR"
      exit 0 ;;
    --offline) offline=true ;;
    --jobs) shift; jobs=${1:?missing job count} ;;
    *) die "unknown option: $1" ;;
  esac
  shift
done
[[ $jobs =~ ^[1-9][0-9]*$ ]] || die 'invalid job count'
mkdir -p "$deps_dir/src" "$deps_dir/downloads"
exec 9>"$deps_dir/.build.lock"
flock 9
source "$root/scripts/libraw-source.sh"
source "$root/scripts/libdngio-source.sh"

download() {
  local file=$1 url=$2 hash=$3
  if [[ ! -f $file ]]; then
    $offline && die "offline: missing $file"
    curl -fsSL --retry 3 "$url" -o "$file.part"
    echo "$hash  $file.part" | sha256sum --check --quiet
    mv "$file.part" "$file"
  else
    echo "$hash  $file" | sha256sum --check --quiet
  fi
}

# Extract pinned packages locally. Do not mix the Windows libraries into host paths.
prepare_packages() {
  local lock="$root/scripts/$1.sha256" base=$2 hash file archive
  prefix="$deps_dir/$(sha256sum "$lock" | cut -c1-16)"
  [[ ! -f $prefix/ready ]] || return 0
  mkdir -p "$prefix"
  while read -r hash file; do
    archive="$deps_dir/downloads/${file##*/}"
    download "$archive" "$base/$file" "$hash"
    case $file in
      *.deb) dpkg-deb -x "$archive" "$prefix" ;;
      *.pkg.tar.zst) tar -xf "$archive" -C "$prefix" --exclude='.[A-Z]*' ;;
    esac
  done < "$lock"
  touch "$prefix/ready"
}

if ! command -v x86_64-w64-mingw32ucrt-g++ >/dev/null; then
  [[ $(uname -m) == x86_64 ]] || die 'provide the UCRT64 cross compiler on PATH'
  prepare_packages mingw64 https://deb.debian.org/debian
  export PATH="$prefix/usr/x86_64-w64-mingw32ucrt/bin:$prefix/usr/bin:$PATH"
fi
if [[ -z ${UCRT64_ROOT:-} ]]; then
  prepare_packages ucrt64 https://repo.msys2.org/mingw/ucrt64
  UCRT64_ROOT="$prefix/ucrt64"
fi
UCRT64_ROOT=$(realpath "$UCRT64_ROOT")
export UCRT64_ROOT
[[ -d $UCRT64_ROOT/lib/pkgconfig ]] || die "invalid UCRT64_ROOT"
source "$root/scripts/exiv2-source.sh"
cmake -G Ninja -S "$root" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release \
  "-DEXIV2_ARCHIVE=$exiv2_archive" -DCMAKE_TOOLCHAIN_FILE="$root/scripts/windows-x64.cmake" "-DLIBRAW_SOURCE_ROOT=$raw_source" "-DLIBDNGIO_SOURCE_DIR=$dngio_source"
cmake --build "$build_dir" --parallel "$jobs"
python3 "$root/scripts/windows-zip.py" "$build_dir" "$UCRT64_ROOT" "$raw_source" "$dngio_source"
