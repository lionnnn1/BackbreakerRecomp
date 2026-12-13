#!/bin/bash
# Creates the build image localhost/backbreaker-build:24.04 (same steps as Containerfile) without `podman build`,
# which needs overlayfs. Run from anywhere; uses tools/appimage/podman.sh.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
P="$HERE/podman.sh"
SCRIPT=$(sed -n '/^RUN /,$p' "$HERE/Containerfile" | sed 's/^RUN //' | sed -z 's/\\\n/ /g')
"$P" rm -f bb-setup >/dev/null 2>&1 || true
"$P" run --name bb-setup docker.io/library/ubuntu:24.04 bash -euc "$SCRIPT"
"$P" commit bb-setup localhost/backbreaker-build:24.04
"$P" rm bb-setup
