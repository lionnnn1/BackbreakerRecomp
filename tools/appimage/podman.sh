#!/bin/bash
# podman with this project's own container storage (toolchains/podman-storage, btrfs driver): the default
# overlay storage does not work on every filesystem, and the user's global podman setup stays untouched.
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DRIVER="${BB_PODMAN_DRIVER:-btrfs}"
exec podman --root "$ROOT/toolchains/podman-storage" --runroot "${XDG_RUNTIME_DIR:-/tmp}/bb-podman-run" \
  --storage-driver="$DRIVER" "$@"
