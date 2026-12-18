#!/bin/bash
# Builds the Linux release binaries (SDK, game, launcher + SDL3) in the Ubuntu 24.04 container
# (glibc 2.39), from a copy of the sources in toolchains/appimage-build/ so the normal builds are never
# touched. The game is recompiled from game/default.xex (your own copy). Then run tools/package_appimage.sh.
# First time: tools/appimage/setup-container.sh (creates the build image).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PROJ="$ROOT/backbreaker_opt"; [ -d "$PROJ" ] || PROJ="$ROOT/backbreaker"
W="$ROOT/toolchains/appimage-build"
[ -f "$ROOT/game/default.xex" ] || { echo "missing game/default.xex: install the game files first"; exit 1; }
[ -f "$ROOT/rexglue-sdk/CMakeLists.txt" ] || { echo "missing rexglue-sdk/: run tools/get_sdk.sh"; exit 1; }
mkdir -p "$W/src"
EX=(--exclude out --exclude /generated --exclude /assets --exclude __pycache__)
rsync -a --delete "${EX[@]}" "$PROJ/" "$W/src/backbreaker/"
rsync -a --delete "${EX[@]}" "$ROOT/launcher/" "$W/src/launcher/" --exclude cache --exclude launcher.toml
rsync -a --delete "$ROOT/tools/" "$W/src/tools/" --exclude __pycache__
# BB_KEEP_SDK=1: use the SDK sources already in toolchains/appimage-build/src (when yours has extra changes).
[ -n "${BB_KEEP_SDK:-}" ] || rsync -a --delete --exclude /out --exclude /.git "$ROOT/rexglue-sdk/" "$W/src/rexglue-sdk/"
mkdir -p "$W/src/backbreaker/assets"
cp -p "$ROOT/game/default.xex" "$W/src/backbreaker/assets/default.xex"
"$ROOT/tools/appimage/podman.sh" run --rm -v "$W:/work" localhost/backbreaker-build:24.04 \
  bash /work/src/tools/appimage/container-build.sh
echo "Built into $W/out. Next: tools/package_appimage.sh"
