#!/usr/bin/env bash
# Builds the Windows x64 release of the Backbreaker: Vengeance recomp (cross-compiled on Linux, see
# tools/cmake/windows-clang-xwin.cmake and docs/building.md). No game files, no personal settings or
# saves. Layout:
#   BackbreakerLauncher.exe + SDL3.dll + VC++ runtime DLLs   the launcher (install, settings, play)
#   bin\  backbreaker.exe, ReXGlue DLLs, rexglue.exe (package extractor), VC++ runtime DLLs
#   licenses\ licence of the built-in font
# The game files are installed by the launcher into game\.
#
#   tools/package_windows.sh [--no-shader-seed] [out_dir]      (default: dist/)
#
# Produces <out_dir>/BackbreakerRecomp-windows-x64/, the .zip and its .sha256.
set -euo pipefail
# --no-shader-seed: leave out the shader cache seed (it is built from the game's own shader code; fine
# for your own devices, leave it out of a package you share).
SEED=1
if [ "${1:-}" = "--no-shader-seed" ]; then SEED=0; shift; fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# Main game project: backbreaker_opt/ in the development tree, backbreaker/ in the public repository.
PROJ="$ROOT/backbreaker_opt"; [ -d "$PROJ" ] || PROJ="$ROOT/backbreaker"
OUT="${1:-$ROOT/dist}"
NAME=BackbreakerRecomp-windows-x64
PKG="$OUT/$NAME"
BUILD="${BB_WIN_BUILD:-$PROJ/out/build/win}"
LAUNCHER="${BB_WIN_LAUNCHER:-$ROOT/launcher/out/build-win}"
SDK_BIN="${BB_WIN_SDK:-$ROOT/rexglue-sdk/out/install/win-amd64}/bin"  # the SDK the game was built with
LAUNCHER_SDL="$ROOT/toolchains/win-sdl3/install/bin/SDL3.dll"
# Microsoft Visual C++ runtime (redistributable files, from Microsoft's VC143.CRT redist package; see
# docs/building.md for how to download it).
VCRT="$(ls -d "$ROOT"/toolchains/vcredist/Contents/VC/Redist/MSVC/*/x64/Microsoft.VC143.CRT 2>/dev/null | tail -1)"

for f in "$BUILD/backbreaker.exe" "$LAUNCHER/BackbreakerLauncher.exe" "$SDK_BIN/rexglue.exe" "$LAUNCHER_SDL"; do
  [ -f "$f" ] || { echo "missing: $f (build it first, see docs/building.md)"; exit 1; }
done
[ -n "$VCRT" ] || { echo "missing: toolchains/vcredist (VC++ runtime DLLs, see docs/building.md)"; exit 1; }

rm -rf "$PKG"
mkdir -p "$PKG/bin"
# Game and its libraries. Not needed at run time but harmless: the null GPU backend and the profiler stub.
cp "$BUILD/backbreaker.exe" "$BUILD"/*.dll "$PKG/bin/"
cp "$SDK_BIN/rexglue.exe" "$PKG/bin/"
cp "$VCRT"/*.dll "$PKG/bin/"
# Launcher with its own SDL3 (the game's SDL3 has the 2D renderer switched off).
cp "$LAUNCHER/BackbreakerLauncher.exe" "$PKG/"
cp "$LAUNCHER_SDL" "$PKG/SDL3.dll"
cp "$VCRT"/*.dll "$PKG/"
# The font of the drawn button prompts is built into the game: its licence goes along.
mkdir -p "$PKG/licenses"
cp "$PROJ/resources/DejaVuSans-LICENSE.txt" "$PKG/licenses/"

# First-start shader cache seed (copied into an empty cache by the game; "Preparing shaders" screen).
CACHE="$PROJ/out/build/opt/user/cache/shaders/shareable"
if [ "$SEED" = 1 ] && ls "$CACHE"/58410B39.* >/dev/null 2>&1; then
  mkdir -p "$PKG/bin/shader_seed"
  cp "$CACHE"/58410B39.* "$PKG/bin/shader_seed/"
fi

# Default settings for this package: Vulkan (also what GameNative/Winlator on Android handhelds need;
# the launcher's Graphics page can switch to Direct3D 12).
cat > "$PKG/bin/backbreaker.toml" <<'EOF'
[gpu]
driver = "vulkan"
EOF

# For RecompLauncher (recomplauncher.com): how it sets the game up, starts it and shows its settings.
cp "$ROOT/recomplauncher.json" "$PKG/"

cat > "$PKG/README.txt" <<'EOF'
Backbreaker: Vengeance Recompilation - Windows x64
==================================================

This package contains NO game files. You need your own copy of Backbreaker: Vengeance
(Xbox 360, Xbox Live Arcade, title 58410B39, default.xex version 0.0.0.2 without a title update).

1. Extract this zip to a folder you can write to (not Program Files).
2. Run BackbreakerLauncher.exe and choose "Install game files": pick your XBLA package (the file in
   58410B39\000D0000\), a zip of it, or a folder of extracted files. The launcher checks the files
   and copies them into game\.
3. Press Play.

In game: F1 = options, F3 = debug overlay, F4 = all settings. Settings and saves are kept in bin\
(backbreaker.toml, user\); logs in logs\. The first runs compile shaders, so expect short stutters.

Requirements: Windows 10 or 11 (64-bit), a GPU with Vulkan 1.3 or Direct3D 12, an Intel Core
4th gen (2013) or newer or any AMD Ryzen CPU. The Visual C++ runtime is included.

Builds of this port are published only on the project's GitHub Releases page.
EOF

# Make sure no game files slipped in.
if find "$PKG" \( -iname '*.xex' -o -iname '*.pkd' -o -iname '*.pkh' \) | grep -q . || \
   { [ "$SEED" = 0 ] && [ -d "$PKG/bin/shader_seed" ]; }; then
  echo "refusing: game files found in $PKG"; exit 1
fi

# Nor anything about the PC it was built on.
if grep -rlaF -e "$ROOT" -e "$HOME" "$PKG"; then
  echo "refusing: the files above contain folders of this PC"; exit 1
fi

rm -f "$OUT/$NAME.zip"
bsdtar -C "$OUT" --format zip --uid 0 --gid 0 -cf "$OUT/$NAME.zip" "$NAME"
(cd "$OUT" && sha256sum "$NAME.zip" > "$NAME.zip.sha256")
du -sh "$PKG" "$OUT/$NAME.zip"
echo "package: $PKG"
