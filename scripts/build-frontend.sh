#!/usr/bin/env bash
# Build the CuBit browser window (frontend/) hosted on Linux, against an
# existing Ladybird build tree of the pinned revision:
#   build-frontend.sh --ladybird-build DIR --cubit DIR --out DIR [--core-only]
# --ladybird-build: Ladybird's build tree (compile_commands.json, its libraries).
# --cubit: a CuBit checkout whose toolkit (userspace/lib/ui) the window uses.
# --out: where the build goes.
# Run it where Ladybird was built (its compiler and libraries): for the
# hosted build, inside frontend/host/Dockerfile's image (frontend/host/in-image.sh).
# The native CuBit build goes through the port's Qt-free project (cmake/),
# which adds frontend/CMakeLists.txt itself.
#
# Copyright (C) 2026 Jon Andrew
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
port=$(cd "$(dirname "$0")/.." && pwd)
ladybird_build= cubit= out= core_only=0
while [ $# -gt 0 ]; do
    case $1 in
        --ladybird-build) ladybird_build=$(cd "$2" && pwd); shift 2 ;;
        --cubit) cubit=$(cd "$2" && pwd); shift 2 ;;
        --out) mkdir -p "$2"; out=$(cd "$2" && pwd); shift 2 ;;
        --core-only) core_only=1; shift ;;
        *) echo "build-frontend.sh: unknown argument $1" >&2; exit 2 ;;
    esac
done
[ -n "$ladybird_build" ] && [ -n "$out" ] || { sed -n 2,6p "$0" >&2; exit 2; }

# The C++ core, with the Ladybird tree's own options.
python3 "$port/frontend/cmake/ladybird-tree.py" "$ladybird_build" "$out/ladybird-tree.cmake"
cmake -G Ninja -S "$port/frontend" -B "$out/core" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DLADYBIRD_TREE_FILE="$out/ladybird-tree.cmake" -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc >/dev/null
ninja -C "$out/core"
[ "$core_only" = 1 ] && exit 0

# The window: the toolkit's Ada with the core linked in.
[ -n "$cubit" ] || { echo "build-frontend.sh: the window needs --cubit" >&2; exit 2; }
bash "$port/frontend/host/build-window.sh" "$cubit" "$out"
