#!/usr/bin/env bash
# Stage the browser on CuBit (WEB-006 phase c2): the window and the
# programs it starts, for a CuBit test disk or image:
#   CUBIT_REPO=<CuBit checkout> CUBIT_SIGNING=<signing directory> \
#       stage-frontend.sh DEST
# Builds them (build-browser.sh cubit: the window `ladybird`, frontend/,
# and the helpers), then writes, signed (CuBit's tools/sign_programs.py,
# SIGN-001; debug information to DEST/debug by build-id):
#   DEST/ladybird-browser.app    the window, with frontend/native/manifest.ccl
#   DEST/ladybird-<helper>.app   Hub, WebContent, RequestServer, ImageDecoder,
#                                Compositor, with manifests/<Program>.ccl
#   DEST/ladybird/               the installation the window delegates: ICU's
#                                data, the root certificates (certs/),
#                                Ladybird's resources (share/Lagom/) and its
#                                fonts (fonts/, with fonts.conf)
# Run in CuBit's Nix shell, after build-deps.sh. It makes what the window
# needs of CuBit first (user runtime, libc, the toolkit's native fonts,
# the manifest and signing tools).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout}" && pwd)
export CUBIT_REPO=$repo
signing=${CUBIT_SIGNING:?CUBIT_SIGNING names the signing directory (make -C kernel signing-key)}
dest=$(realpath -m "${1:?usage: stage-frontend.sh DEST}")
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
helpers=(Hub WebContent RequestServer ImageDecoder Compositor MediaServer AudioServer VideoDecoderServer)
window_app=ladybird-browser.app

make -C "$repo/kernel" user_runtime libc ui-fonts-native ccl-manifest ccl-sign CUBIT_SIGNING="$signing" >/dev/null
bash "$here/build-browser.sh" cubit ladybird "${helpers[@]}"
built=$work/out/browser-cubit
build=$work/build-browser-cubit

rm -rf "$dest"
mkdir -p "$dest/ladybird/data" "$dest/ladybird/certs" "$dest/ladybird/share" "$dest/debug"
interim_dir=$dest/interim-manifests
source "$here/package-lib.sh"
package "$built/ladybird" "$port/frontend/native/manifest.ccl" "$window_app" "$dest"
for program in "${helpers[@]}"; do
    package "$built/$program" "$(manifest_for "$program")" "$(app_name "$program")" "$dest"
done
icu_dat=$(find "$build/share" -name 'icudt*l.dat' 2>/dev/null | head -1 || true)
if [ -n "$icu_dat" ]; then
    cp "$icu_dat" "$dest/ladybird/data/"
else
    # Ladybird 2026.50+ links ICU data statically into libicudata.a / icu_* crates;
    # keep the expected manifest default path present as a 0-byte marker so
    # existing Browser_Parameters and startup plans stay valid.
    : > "$dest/ladybird/data/icudt78l.dat"
fi
cp "$work/deps/files/"cacert-*.pem "$dest/ladybird/certs/"
cp -r "$build/share/Lagom" "$dest/ladybird/share/"
# The bundle's fonts and fontconfig configuration (FONTCONFIG_FILE is
# install_root/fonts/fonts.conf), as stage-headless.sh writes them.
bundle_fonts "$dest/ladybird/fonts"
rm -rf "$dest/ladybird/share/Lagom/icu"
build_fontconfig_cache "$dest/ladybird"
# The window's parameter defaults (frontend/native/manifest.ccl) name the
# bundle's own files, as installed at @system/ladybird: each must be here.
for default in $(grep -o '"@system/ladybird/[^"]*\.[a-z]*"' "$port/frontend/native/manifest.ccl" | tr -d '"'); do
    if [ ! -f "$dest/${default#@system/}" ]; then
        echo "stage-frontend.sh: the window's default ${default} is not in the stage" >&2
        exit 1
    fi
done
rmdir "$interim_dir" 2>/dev/null || true

python3 "$repo/tools/sign_programs.py" "$dest" --signing "$signing" \
    --sign-tool "$repo/userspace/ccl/build/sign/ccl-sign" --debug-dir "$dest/debug"
ls -la "$dest"/*.app
echo "stage-frontend.sh: $dest"
