#!/usr/bin/env bash
# Builds a portable Windows x64 package of the Backbreaker: Vengeance recomp (cross-compiled on Linux, see
# tools/cmake/windows-clang-xwin.cmake). The game only, no launcher yet; no game files and no personal
# settings or saves. Also meant for Android handhelds running Windows games through GameNative/Winlator.
#
#   tools/package_windows.sh [out_dir]      (default: dist/)
#
# Produces <out_dir>/BackbreakerRecomp-windows-x64/ and <out_dir>/BackbreakerRecomp-windows-x64.zip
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
BUILD="$PROJ/out/build/win"

[ -f "$BUILD/backbreaker.exe" ] || { echo "missing: $BUILD/backbreaker.exe (build it first)"; exit 1; }

rm -rf "$PKG"
mkdir -p "$PKG/bin" "$PKG/game"
cp "$BUILD/backbreaker.exe" "$BUILD"/*.dll "$PKG/bin/"
# Not needed at run time: the null GPU backend and the profiler stub stay (rexgpu loads backends by name).

# First-start shader cache seed (copied into an empty cache by the game; "Preparing shaders" screen).
CACHE="$PROJ/out/build/opt/user/cache/shaders/shareable"
if [ "$SEED" = 1 ] && ls "$CACHE"/58410B39.* >/dev/null 2>&1; then
  mkdir -p "$PKG/bin/shader_seed"
  cp "$CACHE"/58410B39.* "$PKG/bin/shader_seed/"
fi

# Default settings for this package: Vulkan (GameNative/Winlator run it straight on the Turnip driver;
# on a Windows PC change it to "d3d12" or "any"). Everything else is the game's own defaults (30 fps).
cat > "$PKG/bin/backbreaker.toml" <<'EOF'
[gpu]
driver = "vulkan"
EOF

cat > "$PKG/game/PUT YOUR GAME FILES HERE.txt" <<'EOF'
Copy the extracted Backbreaker: Vengeance game files into this folder, so that this folder contains
default.xex, media\ and packedfilesx360\ (the Linux launcher's Install page produces exactly this folder).
EOF

cat > "$PKG/README.txt" <<'EOF'
Backbreaker: Vengeance - Windows x64 build (ReXGlue SDK, cross-compiled)
========================================================================

This package contains NO game files. Copy your own extracted game files into game\ (see the note in
that folder), then start bin\backbreaker.exe. It finds ..\game by itself.

In game: F1 = options (frame rate, resolution, prompts, menu theme), F3 = debug overlay,
F4 = all settings. Settings and saves are kept in bin\ (backbreaker.toml, user\).

Requirements
- Microsoft Visual C++ Redistributable 2015-2022 (x64) (MSVCP140, VCRUNTIME140, MSVCP140_ATOMIC_WAIT).
- A GPU with Vulkan 1.3 (default, set in bin\backbreaker.toml) or Direct3D 12 (set driver = "d3d12").
- A CPU with AVX2, FMA and F16C (x86-64-v3: Intel Haswell 2013 / AMD Excavator 2015 or newer). On Android, a
  Box64 version with AVX2 support (recent GameNative / Winlator builds).

Android (GameNative / Winlator) on an ARM handheld
- Copy the whole folder (with game\ filled in) to the device, add bin\backbreaker.exe as a game.
- Use the Turnip (Adreno) Vulkan driver; keep driver = "vulkan" in bin\backbreaker.toml.
- Install the Visual C++ 2015-2022 redistributable in the container if the game does not start.
- 30 fps is the default and the recommended rate (the game animates players 30 times a second).

Not in this build yet: the launcher (Linux only for now), frame generation (Linux afmf only), and
building the non-original button prompt sets (needs python3 with Pillow and numpy on PATH).
EOF

rm -f "$OUT/$NAME.zip"
bsdtar -C "$OUT" --format zip -cf "$OUT/$NAME.zip" "$NAME"
du -sh "$PKG" "$OUT/$NAME.zip"
echo "package: $PKG"
