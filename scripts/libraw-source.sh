# Sourced by the native and Windows builds.
revision=c000f42d1fb1bd13d67481f2d79839593e94a4b2
raw_source=${LIBRAW_SOURCE_ROOT:-$deps_dir/src/LibRaw-$revision}
if [[ -z ${LIBRAW_SOURCE_ROOT:-} && ! -f "$raw_source/libraw/libraw.h" ]]; then
  $offline && die "offline: provide LIBRAW_SOURCE_ROOT or cache LibRaw first"
  git init -q "$raw_source"
  git -C "$raw_source" fetch --depth=1 https://github.com/LibRaw/LibRaw.git "$revision"
  git -C "$raw_source" checkout --detach "$revision"
fi
