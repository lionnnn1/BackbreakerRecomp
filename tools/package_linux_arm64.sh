#!/usr/bin/env bash
# Builds the native ARM64 Linux package of the Backbreaker: Vengeance recomp for an Android handheld
# (tested target: AYN Thor, Snapdragon 8 Gen 2 / Adreno 740) running a Debian userland in Termux
# (proot-distro) with Termux:X11. Includes a Mesa Turnip Vulkan driver built with Android's KGSL GPU
# interface (Debian's own Turnip has none). No game files.
#
#   tools/package_linux_arm64.sh [--no-shader-seed] [out_dir]     (default: dist/)
set -euo pipefail
SEED=1
if [ "${1:-}" = "--no-shader-seed" ]; then SEED=0; shift; fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# Main game project: backbreaker_opt/ in the development tree, backbreaker/ in the public repository.
PROJ="$ROOT/backbreaker_opt"; [ -d "$PROJ" ] || PROJ="$ROOT/backbreaker"
OUT="${1:-$ROOT/dist}"
NAME=BackbreakerRecomp-linux-arm64
PKG="$OUT/$NAME"
BUILD="$PROJ/out/build/arm64"
TURNIP="$ROOT/toolchains/src/mesa-25.0.7/build-turnip/src/freedreno/vulkan/libvulkan_freedreno.so"

for f in "$BUILD/backbreaker" "$TURNIP"; do
  [ -f "$f" ] || { echo "missing: $f (build it first)"; exit 1; }
done

rm -rf "$PKG"
mkdir -p "$PKG/bin" "$PKG/vulkan" "$PKG/game" "$PKG/logs"
cp "$BUILD/backbreaker" "$BUILD"/lib*.so* "$PKG/bin/"
llvm-strip "$PKG/bin/backbreaker" "$PKG"/bin/*.so* 2>/dev/null || true

CACHE="$PROJ/out/build/opt/user/cache/shaders/shareable"
if [ "$SEED" = 1 ] && ls "$CACHE"/58410B39.* >/dev/null 2>&1; then
  mkdir -p "$PKG/bin/shader_seed"
  cp "$CACHE"/58410B39.* "$PKG/bin/shader_seed/"
fi

cp "$TURNIP" "$PKG/vulkan/"
llvm-strip "$PKG/vulkan/libvulkan_freedreno.so" 2>/dev/null || true
cat > "$PKG/vulkan/turnip_icd.json" <<'EOF'
{
    "file_format_version": "1.0.1",
    "ICD": {
        "library_path": "./libvulkan_freedreno.so",
        "api_version": "1.4.303"
    }
}
EOF

cat > "$PKG/game/PUT YOUR GAME FILES HERE.txt" <<'EOF'
Copy the extracted Backbreaker: Vengeance game files into this folder (default.xex, media/, packedfilesx360/).
EOF

# Inside Debian: run the game with our Turnip (KGSL) on the Termux:X11 display and PulseAudio over TCP.
cat > "$PKG/run_backbreaker.sh" <<'EOF'
#!/bin/sh
# Runs the game inside the Debian userland (started by termux-start.sh). Extra arguments go to the game.
cd "$(dirname "$0")" || exit 1
ROOT="$PWD"
mkdir -p logs
export VK_ICD_FILENAMES="$ROOT/vulkan/turnip_icd.json"
export DISPLAY="${DISPLAY:-:0}"
export PULSE_SERVER="${PULSE_SERVER:-tcp:127.0.0.1:4713}"
export SDL_AUDIO_DEVICE_SAMPLE_FRAMES="${SDL_AUDIO_DEVICE_SAMPLE_FRAMES:-256}"
export SDL_VIDEO_DRIVER="${SDL_VIDEO_DRIVER:-x11}"
export MESA_VK_WSI_PRESENT_MODE="${MESA_VK_WSI_PRESENT_MODE:-fifo}"
cd bin || exit 1
./backbreaker --title.game_root="${GAME_DIR:-$ROOT/game}" "$@" 2>&1 | tee "$ROOT/logs/run_$(date +%Y%m%d-%H%M%S).log"
EOF

# In Termux, once: X11, PulseAudio, Debian and the libraries the game needs.
cat > "$PKG/termux-setup.sh" <<'EOF'
#!/data/data/com.termux/files/usr/bin/bash
# Run once in Termux:  bash /sdcard/Games/BackbreakerRecomp-linux-arm64/termux-setup.sh
# Needs the Termux:X11 app installed too (github.com/termux/termux-x11, releases).
set -e
pkg update -y
pkg install -y x11-repo
pkg install -y termux-x11-nightly proot-distro pulseaudio
proot-distro install debian || true   # already installed is fine
proot-distro login debian -- bash -c '
  set -e
  apt-get update
  apt-get install -y --no-install-recommends \
    libstdc++6 libvulkan1 libx11-6 libx11-xcb1 libxcb1 libxcb-dri3-0 libxcb-present0 libxcb-xfixes0 \
    libxcb-sync1 libxcb-randr0 libxcb-shm0 libxshmfence1 libxext6 libxrandr2 libxcursor1 libxi6 \
    libxfixes3 libxss1 libxkbcommon0 libwayland-client0 libdrm2 libudev1 libexpat1 libzstd1 zlib1g \
    libasound2t64 libpulse0 vulkan-tools
'
echo "Setup done. Start the game with: bash $(dirname "$0")/termux-start.sh"
EOF

# In Termux, each time: start the X server and sound, then the game inside Debian.
cat > "$PKG/termux-start.sh" <<'EOF'
#!/data/data/com.termux/files/usr/bin/bash
# Run in Termux:  bash /sdcard/Games/BackbreakerRecomp-linux-arm64/termux-start.sh
# then switch to the Termux:X11 app to see the game.
HERE="$(cd "$(dirname "$0")" && pwd)"
pulseaudio --check 2>/dev/null || pulseaudio --start --exit-idle-time=-1 \
  --load="module-native-protocol-tcp auth-ip-acl=127.0.0.1 auth-anonymous=1"
pgrep -f termux-x11 >/dev/null || (termux-x11 :0 >/dev/null 2>&1 &)
sleep 2
am start -n com.termux.x11/com.termux.x11.MainActivity >/dev/null 2>&1 || true
# Android does not allow running programs from /sdcard: copy the program and driver into Debian
# (/opt/backbreaker, only what changed), keep the game files on /sdcard, copy the logs back afterwards.
proot-distro login debian --shared-tmp --bind /sdcard --bind /storage -- env HERE="$HERE" sh -c '
  mkdir -p /opt/backbreaker
  cp -ru "$HERE/bin" "$HERE/vulkan" "$HERE/run_backbreaker.sh" /opt/backbreaker/
  chmod +x /opt/backbreaker/bin/backbreaker /opt/backbreaker/run_backbreaker.sh
  DISPLAY=:0 PULSE_SERVER=tcp:127.0.0.1:4713 GAME_DIR="$HERE/game" sh /opt/backbreaker/run_backbreaker.sh
  mkdir -p "$HERE/logs"; cp -r /opt/backbreaker/logs/. /opt/backbreaker/bin/logs/. "$HERE/logs/" 2>/dev/null
'

EOF
chmod +x "$PKG"/*.sh

cat > "$PKG/README.txt" <<'EOF'
Backbreaker: Vengeance - native ARM64 Linux build (ReXGlue SDK) for Android handhelds via Termux
==================================================================================================

No game files are included: copy your own into game/.

1. Install Termux (F-Droid or GitHub build) and the Termux:X11 app (github.com/termux/termux-x11).
2. In Termux: termux-setup-storage   (allow storage access)
3. In Termux: bash /sdcard/Games/BackbreakerRecomp-linux-arm64/termux-setup.sh   (once)
4. In Termux: bash /sdcard/Games/BackbreakerRecomp-linux-arm64/termux-start.sh
   then open Termux:X11 to see the game. Logs: logs/ here and bin/logs/.

The Vulkan driver is Mesa Turnip 25.0.7 built with the KGSL backend (vulkan/), which talks to the
Adreno GPU through Android's /dev/kgsl-3d0. 30 fps and native 720p are the defaults.
EOF

tar -C "$OUT" --zstd -cf "$OUT/$NAME.tar.zst" "$NAME"
du -sh "$PKG" "$OUT/$NAME.tar.zst"
echo "package: $PKG"
