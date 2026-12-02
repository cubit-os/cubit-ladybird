#!/usr/bin/env bash
# Run a command in the hosted frontend image (Dockerfile here), with the
# Ladybird workspace mounted where its build tree expects to be (/w, as the
# phase 0 build made it: /w/src is Ladybird, /w/src/Build/release its build).
#   in-image.sh WORKSPACE COMMAND...
# The image is built once from Dockerfile when missing. The command runs
# as the calling user, with HOME inside the workspace.
#
# Copyright (C) 2026 Jon Andrew
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
workspace=$(cd "${1:?usage: in-image.sh WORKSPACE COMMAND...}" && pwd)
shift
image=cubit-ladybird-frontend:2026.47.8
docker image inspect "$image" >/dev/null 2>&1 || docker build -t "$image" "$here"
# Ladybird keeps its runtime files (sockets, locks) in XDG_RUNTIME_DIR.
mkdir -p "$workspace/home" "$workspace/tmp/runtime"
chmod 700 "$workspace/tmp/runtime"
exec docker run --rm --init -v "$workspace:/w" -w /w --user "$(id -u):$(id -g)" \
    -e HOME=/w/home -e TMPDIR=/w/tmp -e XDG_RUNTIME_DIR=/w/tmp/runtime --shm-size=2g "$image" "$@"
