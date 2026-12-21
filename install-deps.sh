#!/usr/bin/env bash
set -euo pipefail
if [[ ${1:-} == --help ]]; then
  echo "Usage: sudo ./install-deps.sh"
  echo 'Install Debian/Ubuntu build tools and development packages with apt-get.'
  echo 'The Adobe DNG SDK is included in the source tree.'
  exit 0
fi
[[ $# == 0 ]] || { echo 'Unexpected arguments (use --help)' >&2; exit 2; }
[[ $EUID == 0 ]] || { echo "Run with sudo: sudo ./install-deps.sh" >&2; exit 1; }
command -v apt-get >/dev/null || { echo 'Requires Debian/Ubuntu with apt-get' >&2; exit 1; }
packages=(build-essential cmake ninja-build pkg-config ca-certificates python3
          git dpkg-dev util-linux libjpeg-dev zlib1g-dev libtiff-dev liblcms2-dev
          libbrotli-dev libhwy-dev libjxl-dev)
packages+=(libraw-dev libexpat1-dev curl)
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install --yes --no-install-recommends "${packages[@]}"
echo "System build dependencies for raw2dng installed. Run ./build.sh as your normal user."
echo 'The local build handles libjxl >= 0.11, LibRaw >= 0.22 and Adobe DNG SDK.'
