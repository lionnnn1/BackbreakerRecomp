#!/bin/bash
# Downloads the ReXGlue SDK at the version this project is built on and applies this project's
# changes to it (sdk_changes/rexglue-sdk-local.diff). Creates ./rexglue-sdk next to this repository's
# README. Run it once before building the launcher; "Prepare game" in the launcher then builds the SDK
# and the game. Needs git and network access.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CHANGES="$ROOT/sdk_changes"; [ -d "$CHANGES" ] || CHANGES="$ROOT/patches"   # (development tree: patches/)
BASE="$(grep -o '[0-9a-f]\{40\}' "$CHANGES/rexglue-sdk-base-commit.txt" | head -1)"
SDK="$ROOT/rexglue-sdk"
if [ -e "$SDK/CMakeLists.txt" ]; then
  echo "rexglue-sdk/ already exists; nothing to do. (Delete it to download it again.)"
  exit 0
fi
command -v git >/dev/null || { echo "git is needed: install it from your distribution."; exit 1; }
echo "Downloading the ReXGlue SDK ($BASE)..."
git clone https://github.com/rexglue/rexglue-sdk.git "$SDK"
git -C "$SDK" checkout --quiet "$BASE"
git -C "$SDK" submodule update --init --recursive --depth 1 || git -C "$SDK" submodule update --init --recursive
echo "Applying this project's SDK changes..."
git -C "$SDK" apply --whitespace=nowarn "$CHANGES/rexglue-sdk-local.diff"
echo "Done: $SDK"
