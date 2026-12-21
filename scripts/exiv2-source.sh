# Sourced by the native and Windows builds.
exiv2_archive="$deps_dir/downloads/exiv2-0.28.9.tar.gz"
if [[ ! -f $exiv2_archive ]]; then
  $offline && die "offline: cache $exiv2_archive first"
  curl -fsSL --retry 3 https://github.com/Exiv2/exiv2/archive/refs/tags/v0.28.9.tar.gz \
    -o "$exiv2_archive.part"
  echo "700b76b97695b2fab4ef8c79619c68ae57d09e0c130724791cafbd39e0eb4aef  $exiv2_archive.part" |
    sha256sum --check --quiet
  mv "$exiv2_archive.part" "$exiv2_archive"
fi
