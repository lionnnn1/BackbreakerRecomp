#!/bin/sh
# Starts the game (the launcher's Play button runs this). Extra arguments go to the game.
# Settings, saves, logs and the installed game files live in $RECOMPLAUNCHER_DATA (set by RecompLauncher)
# or $BB_DATA_DIR (set by the AppImage: its own files are read-only), otherwise next to this script.
cd "$(dirname "$0")" || exit 1
ROOT="$PWD"
DATA="${RECOMPLAUNCHER_DATA:-${BB_DATA_DIR:-$ROOT}}"
mkdir -p "$DATA/logs"
LOG="$DATA/logs/run_$(date +%Y%m%d-%H%M%S).log"
# One console audio frame per host audio callback (garbled music otherwise).
export SDL_AUDIO_DEVICE_SAMPLE_FRAMES="${SDL_AUDIO_DEVICE_SAMPLE_FRAMES:-256}"
[ "$DATA" != "$ROOT" ] && set -- --app.root="$DATA" "$@"
cd bin || exit 1
if [ -n "${BB_WAIT:-}" ]; then
  # The launcher's --play: stay until the game is closed and pass on its exit code. The game writes
  # this file and quits when the player restarts it.
  export BB_RESTART_FILE="$DATA/.restart"
  rm -f "$BB_RESTART_FILE"
  while :; do
    ./backbreaker --title.game_root="$DATA/game" "$@" >>"$LOG" 2>&1
    CODE=$?
    [ -e "$BB_RESTART_FILE" ] || exit $CODE
    rm -f "$BB_RESTART_FILE"
  done
fi
./backbreaker --title.game_root="$DATA/game" "$@" 2>&1 | tee "$LOG"
