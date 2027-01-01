#!/bin/sh
helper_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd) || exit 1
exec python3 "$helper_dir/extract-adobe-profiles.py" "$@"
