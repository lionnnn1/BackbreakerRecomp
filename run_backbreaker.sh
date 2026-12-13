#!/bin/sh
# Launch Backbreaker: Vengeance (ReXGlue build). No time limit. Extra args are passed to the game.
# The launcher (launcher/) uses this script for Play; it also works on its own:
#   ./run_backbreaker.sh                 -> the game built by "Prepare game" (or by hand, see docs/building.md)
#   BB_FPS=60 ./run_backbreaker.sh       -> one-off frame-rate override (fps = vblank_rate / 2)
#   BB_RESET=1 ./run_backbreaker.sh      -> delete the saved options first (if a setting ever breaks the game)
#   BB_BUILD=stock ./run_backbreaker.sh  -> development tree only: the unoptimised stock build in backbreaker/
# In game: F1 = options menu, F3 = debug overlay, F4 = every setting. BB_FPS_LOG=1 prints the frame rate each second.
# Rates that do not divide the monitor's refresh rate look even only with VRR (variable refresh rate) on.
cd "$(dirname "$0")" || exit 1
mkdir -p logs
LOG="logs/run_$(date +%H%M%S).log"
# Main project: backbreaker_opt/ in the development tree, backbreaker/ in the public repository.
PROJ=backbreaker_opt; [ -d "$PROJ" ] || PROJ=backbreaker
echo "logging to $LOG  (build: ${BB_BUILD:-opt})"
# One console audio frame (256 samples) per device callback. With the PipeWire default (~1024) the game mixer is
# scheduled in bursts of 4 frames and its XMA music streams starve, which sounds like harsh digital noise.
export SDL_AUDIO_DEVICE_SAMPLE_FRAMES="${SDL_AUDIO_DEVICE_SAMPLE_FRAMES:-256}"   # (also set inside the game)
case "${BB_BUILD:-opt}" in
  stock) BIN=backbreaker/out/build/linux-amd64/RelWithDebInfo
         # the stock build has no baked-in defaults, so pass them
         EXTRA="--gpu.xenos.readback_resolve=fast --kernel.license_mask=4294967295 --gpu.vblank_rate=120" ;;
  *)     BIN=$PROJ/out/build/opt; EXTRA="" ;;
esac
[ -n "$BB_FPS" ] && EXTRA="$EXTRA --gpu.vblank_rate=$((BB_FPS * 2))"
ROOT="$PWD"
if [ -n "$BB_RESET" ]; then rm -f "$ROOT/$PROJ/out/build/opt/backbreaker.toml"; echo "saved options reset"; fi
cd "$BIN" || { echo "No game build in $BIN: run \"Prepare game\" in the launcher first."; exit 1; }
./backbreaker --title.game_root="$ROOT/game" $EXTRA "$@" 2>&1 | tee "$ROOT/$LOG"
