#!/usr/bin/env bash
# The browser window's scripted headless run (browser_script.adb): open
# the pages, scroll them, open the context menu, switch tabs, and report
# each input's latency; the window's screenshots go to OUT as PNG.
#   scripted-run.sh BUILD LADYBIRD_BUILD OUT [browser_script options] URL...
# BUILD is build-frontend.sh's output, LADYBIRD_BUILD the Ladybird build
# tree whose Hub it starts. Run it in the image that built them
# (in-image.sh). Exit status: browser_script's (0: every check passed).
#
# Copyright (C) 2026 Jon Andrew
# SPDX-License-Identifier: GPL-3.0-or-later
set -uo pipefail
build=${1:?usage: scripted-run.sh BUILD LADYBIRD_BUILD OUT [options] URL...}
ladybird=${2:?usage}
out=${3:?usage}
shift 3
mkdir -p "$out"
rm -f "$out"/*.ppm
"$build/browser_script" --hub "$ladybird/libexec/Hub" --theme "$ladybird/../../Base/res/themes/Default.ini" \
    --out "$out" --latency-log "$out/latency.csv" "$@"
status=$?
for ppm in "$out"/*.ppm; do
    [ -e "$ppm" ] || continue
    convert "$ppm" "${ppm%.ppm}.png" && rm -f "$ppm"
done
exit $status
