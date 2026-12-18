#!/usr/bin/env bash
# Builds a portable Linux package of the Backbreaker: Vengeance recomp: the game, the launcher and the
# tools, with no game files and no personal settings or saves. The person who runs it supplies their
# own copy of the game through the launcher's Install page.
#
#   tools/package_linux.sh [out_dir]      (default: dist/)
#
# Produces <out_dir>/BackbreakerRecomp-linux-x86_64/ and <out_dir>/BackbreakerRecomp-linux-x86_64.tar.zst
set -euo pipefail
# --no-shader-seed: leave out the shader cache seed (it is built from the game's own shader code; fine
# for your own devices, leave it out of a package you share).
SEED=1
if [ "${1:-}" = "--no-shader-seed" ]; then SEED=0; shift; fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# Main game project: backbreaker_opt/ in the development tree, backbreaker/ in the public repository.
PROJ="$ROOT/backbreaker_opt"; [ -d "$PROJ" ] || PROJ="$ROOT/backbreaker"
OUT="${1:-$ROOT/dist}"
NAME=BackbreakerRecomp-linux-x86_64
PKG="$OUT/$NAME"
GAME_BUILD="$PROJ/out/build/opt"
LAUNCHER="$ROOT/launcher/out/build/backbreaker-launcher"
REXGLUE="$ROOT/rexglue-sdk/out/install/opt/bin/rexglue"

for f in "$GAME_BUILD/backbreaker" "$LAUNCHER" "$REXGLUE"; do
  [ -x "$f" ] || { echo "missing: $f (build it first)"; exit 1; }
done

rm -rf "$PKG"
mkdir -p "$PKG/bin" "$PKG/launcher/lib" "$PKG/logs"  # game/ is created by the install

# Game, its runtime libraries (found next to it through RUNPATH $ORIGIN) and the extraction tool,
# which uses the same libraries.
cp "$GAME_BUILD/backbreaker" "$PKG/bin/"
cp "$GAME_BUILD"/lib*.so* "$PKG/bin/"
cp "$REXGLUE" "$PKG/bin/"

# Launcher with its own SDL3 (RUNPATH $ORIGIN/lib). The game's SDL3 build has the 2D renderer
# disabled, so the launcher needs a regular one.
cp "$LAUNCHER" "$PKG/launcher/"
SDL="$(ldconfig -p | awk '/libSDL3\.so\.0 .*x86-64/ {print $NF; exit}')"
[ -n "$SDL" ] || SDL=/usr/lib/libSDL3.so.0
cp -L "$SDL" "$PKG/launcher/lib/libSDL3.so.0"

# The font of the drawn button prompts is built into the game: its licence goes along.
mkdir -p "$PKG/licenses"
cp "$PROJ/resources/DejaVuSans-LICENSE.txt" "$PKG/licenses/"

# First-start shader cache seed (copied into an empty cache by the game; "Preparing shaders" screen).
CACHE="$PROJ/out/build/opt/user/cache/shaders/shareable"
if [ "$SEED" = 1 ] && ls "$CACHE"/58410B39.* >/dev/null 2>&1; then
  mkdir -p "$PKG/bin/shader_seed"
  cp "$CACHE"/58410B39.* "$PKG/bin/shader_seed/"
fi

# For RecompLauncher (recomplauncher.com): how it sets the game up, starts it and shows its settings.
cp "$ROOT/recomplauncher.json" "$PKG/"

# Start scripts.
cp "$ROOT/tools/packaging/run_backbreaker.sh" "$PKG/run_backbreaker.sh"
cat > "$PKG/Backbreaker Launcher.sh" <<'EOF'
#!/bin/sh
# Opens the launcher: install the game files, change settings, play.
cd "$(dirname "$0")" || exit 1
exec ./launcher/backbreaker-launcher "$@"
EOF
chmod +x "$PKG/run_backbreaker.sh" "$PKG/Backbreaker Launcher.sh"

cat > "$PKG/README.txt" <<'EOF'
Backbreaker: Vengeance - native Linux recompilation (ReXGlue SDK)
==================================================================

This package contains NO game files. You need your own copy of Backbreaker: Vengeance (Xbox 360
Arcade, title ID 58410B39) as an XBLA package, a zip of it, a disc image, or an extracted folder.

1. Run "Backbreaker Launcher.sh".
2. Go to Install and pick your game file or folder (or drag it onto the window).
3. Press Play.

Settings are on the launcher's Settings page and in game with F1. Your settings and saves are kept
in bin/ (backbreaker.toml, user/); logs are in logs/.

Requirements
- An Intel Core 4th gen (2013) or newer or any AMD Ryzen CPU.
- A Vulkan 1.3 GPU driver (Mesa RADV / ANV, or NVIDIA).
- A recent Linux distribution: built on Arch-based CachyOS (glibc 2.44). Older distributions
  (for example Ubuntu 22.04) will fail to start it with a "GLIBC_... not found" message.
- For installing from a zip/7z/rar: bsdtar (package libarchive).
- Optional: afmf-linux for the Frame generation option.

Recommended: 30 fps (the default). The game animates players 30 times a second; above 30 fps they
appear to shake. For a smoother picture keep 30 and turn on Frame generation.
EOF

# Archive.
tar -C "$OUT" --zstd -cf "$OUT/$NAME.tar.zst" "$NAME"
du -sh "$PKG" "$OUT/$NAME.tar.zst"
echo "package: $PKG"
