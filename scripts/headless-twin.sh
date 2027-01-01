#!/usr/bin/env bash
# Ladybird headless on the Linux-hosted twin (WEB-006 phase d): the
# reference frames CuBit's headless test ladybird-page compares with.
#   headless-twin.sh TWIN PAGES OUT [URL...]
# TWIN is scripts/stage-headless.sh's DEST/twin; PAGES a directory of pages
# (CuBit's tests/ladybird/page/pages, with tile.png from make-image.py
# there), copied to TWIN/pages as CuBit's test puts them in the bundle's
# pages/; OUT receives the smoke's PNG files. The URLs default to the
# test's own page, file://TWIN/pages/headless.html (the smoke names its
# frames by host, so a file: URL's are -top.png and -scrolled.png on both
# systems). The smoke's options are the CuBit launcher's
# (tests/ladybird/page/main.adb there). The environment is only what
# CuBit's getenv shim answers from Ladybird_Parameters
# (compat/cubit/icu-data-parameter.cpp): a fresh profile, UTC, ICU's data
# and the bundle's fontconfig configuration; nothing of the host's.
set -euo pipefail
twin=$(cd "${1:?usage: headless-twin.sh TWIN PAGES OUT [URL...]}" && pwd)
pages=$(cd "${2:?usage: headless-twin.sh TWIN PAGES OUT [URL...]}" && pwd)
out=$(realpath -m "${3:?usage: headless-twin.sh TWIN PAGES OUT [URL...]}")
shift 3
urls=("$@")
[ ${#urls[@]} -gt 0 ] || urls=("file://$twin/pages/headless.html")
rm -rf "$twin/pages" "$out"
cp -r "$pages" "$twin/pages"
mkdir -p "$out"
profile=$(mktemp -d "${TMPDIR:-/tmp}/ladybird-twin-profile.XXXXXX")
trap 'rm -rf "$profile"' EXIT
mkdir -p "$profile/config" "$profile/data" "$profile/cache"
icu_data=$(ls "$twin/data/"icudt*l.dat | head -1)
env -i PATH=/usr/bin:/bin HOME="$profile" XDG_CONFIG_HOME="$profile/config" XDG_DATA_HOME="$profile/data" \
    XDG_CACHE_HOME="$profile/cache" TZ=UTC LADYBIRD_ICU_DATA="$icu_data" FONTCONFIG_FILE="$twin/fonts/fonts.conf" \
    "$twin/bin/cubit-browser-smoke" --hub "$twin/bin/ladybird-hub" --out "$out" --size 1024x768 --notches 3 --timeout 240 \
    "${urls[@]}"
