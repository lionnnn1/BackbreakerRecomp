#!/bin/sh
# Starts the game (the launcher's Play button runs this). Extra arguments go to the game.
# Settings, saves, logs and the installed game files live in $BB_DATA_DIR when it is set (the AppImage
# sets it: its own files are read-only), otherwise next to this script.
cd "$(dirname "$0")" || exit 1
ROOT="$PWD"
DATA="${BB_DATA_DIR:-$ROOT}"
mkdir -p "$DATA/logs"
LOG="$DATA/logs/run_$(date +%Y%m%d-%H%M%S).log"
# One console audio frame per host audio callback (garbled music otherwise).
export SDL_AUDIO_DEVICE_SAMPLE_FRAMES="${SDL_AUDIO_DEVICE_SAMPLE_FRAMES:-256}"
[ -n "${BB_DATA_DIR:-}" ] && set -- --app.root="$DATA" "$@"
cd bin || exit 1
./backbreaker --title.game_root="$DATA/game" "$@" 2>&1 | tee "$LOG"
