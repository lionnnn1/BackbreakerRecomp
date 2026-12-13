#!/bin/bash
# Adds Ubuntu packages to the existing build image (quicker than setup-container.sh from scratch).
set -euo pipefail
P="$(cd "$(dirname "$0")" && pwd)/podman.sh"
"$P" rm -f bb-add >/dev/null 2>&1 || true
"$P" run --name bb-add localhost/backbreaker-build:24.04 bash -euc \
  "apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $* && rm -rf /var/lib/apt/lists/*"
"$P" commit bb-add localhost/backbreaker-build:24.04
"$P" rm bb-add
