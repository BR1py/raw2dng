#!/usr/bin/env bash
set -euo pipefail
if [[ ${1:-} == --help ]]; then
  echo "Usage: sudo ./install-deps.sh"
  echo 'Install Debian/Ubuntu build tools and development packages with apt-get.'
  echo 'The build helper obtains libdngio and its matching LibRaw source.'
  exit 0
fi
[[ $# == 0 ]] || { echo 'Unexpected arguments (use --help)' >&2; exit 2; }
[[ $EUID == 0 ]] || { echo "Run with sudo: sudo ./install-deps.sh" >&2; exit 1; }
command -v apt-get >/dev/null || { echo 'Requires Debian/Ubuntu with apt-get' >&2; exit 1; }
packages=(build-essential cmake ninja-build pkg-config ca-certificates python3
          git dpkg-dev util-linux libjpeg-dev zlib1g-dev liblcms2-dev
          libbrotli-dev libhwy-dev libjxl-dev)
packages+=(libraw-dev libexpat1-dev libsqlite3-dev curl)
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install --yes --no-install-recommends "${packages[@]}"
echo "System build dependencies for raw2dng installed. Run ./build.sh as your normal user."
echo 'The build helper can build libjxl locally and obtains libdngio with its matching LibRaw source.'
