#!/bin/bash
# Makes the Linux release: dist/BackbreakerRecomp-x86_64.AppImage, from the container build
# (tools/appimage/build-in-container.sh). Contains the launcher, the recompiled game and its libraries,
# and no game files and no shader seed. Users install their own game files through the launcher;
# everything written goes to ~/.local/share/BackbreakerRecomp.
#
#   tools/package_appimage.sh [out_dir]      (default: dist/)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PROJ="$ROOT/backbreaker_opt"; [ -d "$PROJ" ] || PROJ="$ROOT/backbreaker"
IN="$ROOT/toolchains/appimage-build/out"
OUT="${1:-$ROOT/dist}"
mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
APPDIR="$OUT/BackbreakerRecomp.AppDir"
TOOL="$ROOT/toolchains/appimagetool-x86_64.AppImage"
[ -x "$IN/bin/backbreaker" ] || { echo "missing $IN/bin/backbreaker: run tools/appimage/build-in-container.sh"; exit 1; }
if [ ! -x "$TOOL" ]; then
  mkdir -p "$(dirname "$TOOL")"
  curl -fL -o "$TOOL" https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
  chmod +x "$TOOL"
fi
rm -rf "$APPDIR"
mkdir -p "$APPDIR/bin" "$APPDIR/launcher/lib"
cp -a "$IN/bin/." "$APPDIR/bin/"
cp -a "$IN/launcher/backbreaker-launcher" "$APPDIR/launcher/"
cp -a "$IN/launcher/lib/." "$APPDIR/launcher/lib/"
# The font of the drawn button prompts is built into the game: its licence goes along.
mkdir -p "$APPDIR/licenses"
cp "$PROJ/resources/DejaVuSans-LICENSE.txt" "$APPDIR/licenses/"
P="$ROOT/tools/packaging"
cp "$P/run_backbreaker.sh" "$P/AppRun" "$APPDIR/"
cp "$P/backbreaker-recomp.desktop" "$APPDIR/"
# For RecompLauncher (recomplauncher.com): how it sets the game up, starts it and shows its settings.
cp "$ROOT/recomplauncher.json" "$APPDIR/"
# Icon: the game's own title image, taken from your copy (the launcher extracts it from default.xex into
# launcher/cache/achievements/icons/ when the Achievements page is opened). Not kept in the repository.
ICON="$ROOT/launcher/cache/achievements/icons/title.png"
[ -f "$ICON" ] || { echo "missing $ICON: open the launcher's Achievements page once (it extracts the icons)"; exit 1; }
cp "$ICON" "$APPDIR/backbreaker-recomp.png"
ln -sf backbreaker-recomp.png "$APPDIR/.DirIcon"
chmod +x "$APPDIR/AppRun" "$APPDIR/run_backbreaker.sh"
cat > "$APPDIR/README.txt" <<'EOF'
Backbreaker: Vengeance Recompilation (Linux AppImage)
No game files are included: install your own copy of Backbreaker: Vengeance (Xbox Live Arcade,
title 58410B39) from the launcher. Your files, settings, saves and logs: ~/.local/share/BackbreakerRecomp
EOF
# Make sure nothing game-derived besides the program slipped in.
if find "$APPDIR" \( -iname '*.xex' -o -iname '*.pkd' -o -iname '*.pkh' -o -name 'shader_seed' \) | grep -q .; then
  echo "refusing: game files found in $APPDIR"; exit 1
fi
# Nor anything about the PC it was built on.
if grep -rlaF -e "$ROOT" -e "$HOME" "$APPDIR"; then
  echo "refusing: the files above contain folders of this PC"; exit 1
fi
cd "$OUT"
ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 "$TOOL" --no-appstream "$APPDIR" BackbreakerRecomp-x86_64.AppImage
sha256sum BackbreakerRecomp-x86_64.AppImage > BackbreakerRecomp-x86_64.AppImage.sha256
ls -la "$OUT"/BackbreakerRecomp-x86_64.AppImage*
