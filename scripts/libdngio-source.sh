# Sourced by the native and Windows builds.
dngio_revision=5e069f2d29aa5fa8642f27e01e53f40f66fb8f05
if [[ -n ${LIBDNGIO_SOURCE_DIR:-} ]]; then
  dngio_source=$LIBDNGIO_SOURCE_DIR
elif [[ -f "$root/../libdngio/CMakeLists.txt" ]]; then
  dngio_source=$root/../libdngio
else
  dngio_source=$deps_dir/src/libdngio-$dngio_revision
  if [[ ! -f "$dngio_source/CMakeLists.txt" ]]; then
    $offline && die "offline: provide LIBDNGIO_SOURCE_DIR or cache libdngio first"
    git init -q "$dngio_source"
    git -C "$dngio_source" fetch --depth=1 https://github.com/BR1py/libdngio.git "$dngio_revision"
    git -C "$dngio_source" checkout --detach "$dngio_revision"
  fi
fi
[[ -f "$dngio_source/patches/libraw.patch" ]] || die "invalid libdngio source: $dngio_source"
