#!/usr/bin/env bash
# Stage Ladybird headless (WEB-006 phase d): the browser core without its
# window, on CuBit and on its Linux-hosted twin, for CuBit's headless test
# ladybird-page (tests/ladybird/page there):
#   CUBIT_REPO=<CuBit checkout> CUBIT_SIGNING=<signing directory> \
#       stage-headless.sh DEST
# Writes:
#   DEST/cubit/   scripts/stage-frontend.sh's stage (the window, the helpers
#                 Hub, WebContent, RequestServer, ImageDecoder and
#                 Compositor, and the bundle ladybird/: data/, certs/,
#                 share/Lagom/, fonts/), plus ladybird-cubit-browser-smoke.app
#                 (frontend/tests/hub_smoke.cpp, manifests/cubit-browser-smoke.ccl),
#                 ladybird-sandbox-check.app and ladybird-webcontent-network.app
#                 (the sandbox's regression check, test only); signed
#   DEST/twin/    the same programs built for linux-musl (build-browser.sh
#                 linux-musl: same compiler, flags, sources and
#                 dependencies) in the same bundle layout, bin/ holding the
#                 programs (Ladybird finds its helpers in <prefix>/bin and
#                 its resources in <prefix>/share/Lagom); run it with
#                 scripts/headless-twin.sh
# The fonts are the bundle's (package-lib.sh's bundle_fonts, which
# stage-frontend.sh calls). Run in CuBit's Nix shell, after build-deps.sh.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout}" && pwd)
export CUBIT_REPO=$repo
signing=${CUBIT_SIGNING:?CUBIT_SIGNING names the signing directory (make -C kernel signing-key)}
dest=$(realpath -m "${1:?usage: stage-headless.sh DEST}")
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
helpers=(Hub WebContent RequestServer ImageDecoder Compositor MediaServer AudioServer VideoDecoderServer)
smoke=cubit-browser-smoke

# CuBit: agent 2's stage, then the smoke beside it, and the sandbox's
# regression check (compat/tests/sandbox-check.cpp) with its test-only
# WebContent variant: the same WebContent program under
# manifests/tests/WebContent-network.ccl (never in a shipped stage).
bash "$here/stage-frontend.sh" "$dest/cubit"
bash "$here/build-browser.sh" cubit "$smoke" ladybird-sandbox-check
interim_dir=$dest/cubit/interim-manifests
source "$here/package-lib.sh"
package "$work/out/browser-cubit/$smoke" "$(manifest_for "$smoke")" "$(app_name "$smoke")" "$dest/cubit"
package "$work/out/browser-cubit/ladybird-sandbox-check" "$(manifest_for ladybird-sandbox-check)" \
    "$(app_name ladybird-sandbox-check)" "$dest/cubit"
package "$work/out/browser-cubit/WebContent" "$port/manifests/tests/WebContent-network.ccl" \
    ladybird-webcontent-network.app "$dest/cubit"
python3 "$repo/tools/sign_programs.py" "$dest/cubit" --signing "$signing" \
    --sign-tool "$repo/userspace/ccl/build/sign/ccl-sign" --debug-dir "$dest/cubit/debug"

# The twin: the same programs for linux-musl, in the bundle's layout.
bash "$here/build-browser.sh" linux-musl "${helpers[@]}" "$smoke"
twin=$dest/twin
rm -rf "$twin"
mkdir -p "$twin/bin" "$twin/libexec"
for program in "${helpers[@]}"; do
    case "$program" in
        Hub)                out_name=ladybird-hub ;;
        WebContent)         out_name=ladybird-render ;;
        RequestServer)      out_name=ladybird-net ;;
        ImageDecoder)       out_name=ladybird-image ;;
        Compositor)         out_name=ladybird-gpu ;;
        MediaServer)        out_name=ladybird-media ;;
        AudioServer)        out_name=ladybird-audio ;;
        VideoDecoderServer) out_name=ladybird-video ;;
        *)                  out_name=$program ;;
    esac
    cp "$work/out/browser-linux-musl/$program" "$twin/bin/$out_name"
done
cp "$work/out/browser-linux-musl/$smoke" "$twin/bin/"
cp -r "$dest/cubit/ladybird/data" "$dest/cubit/ladybird/certs" "$dest/cubit/ladybird/share" \
    "$dest/cubit/ladybird/fonts" "$twin/"
echo "stage-headless.sh: $dest/cubit (CuBit) and $twin (the Linux-hosted twin)"
