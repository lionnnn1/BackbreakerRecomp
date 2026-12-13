#!/usr/bin/env bash
# Windows headers are case-insensitive; the SDK sources include e.g. <ObjBase.h> while xwin ships
# objbase.h. For every <Name.h> included anywhere under the given source trees that only exists in
# another case in the xwin include folders, add a symlink with the included spelling.
set -euo pipefail
XWIN="$1"; shift
grep -rhoE '#\s*include\s*[<"][A-Za-z0-9_./]+\.h[>"]' "$@" 2>/dev/null | sed -E 's/.*[<"](.*)[>"]/\1/' | sort -u |
while read -r inc; do
  base=$(basename "$inc")
  for dir in "$XWIN"/crt/include "$XWIN"/sdk/include/{ucrt,um,shared,winrt}; do
    [ -e "$dir/$base" ] && continue
    match=$(find "$dir" -maxdepth 1 -iname "$base" -print -quit 2>/dev/null || true)
    if [ -n "$match" ]; then ln -s "$(basename "$match")" "$dir/$base"; echo "linked $dir/$base"; fi
  done
done
