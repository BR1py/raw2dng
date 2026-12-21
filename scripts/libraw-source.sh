# Sourced by the native and Windows builds.
revision=68cc79e105be64e80f9a98cb1e5493e5525cc15f
raw_source=${LIBRAW_SOURCE_ROOT:-$deps_dir/src/LibRaw-$revision}
if [[ -z ${LIBRAW_SOURCE_ROOT:-} && ! -f "$raw_source/libraw/libraw.h" ]]; then
  $offline && die "offline: provide LIBRAW_SOURCE_ROOT or cache LibRaw first"
  git init -q "$raw_source"
  git -C "$raw_source" fetch --depth=1 https://github.com/BR1py/LibRaw.git "$revision"
  git -C "$raw_source" checkout --detach "$revision"
fi
