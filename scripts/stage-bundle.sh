#!/usr/bin/env bash
# Ladybird as a CuBit app bundle (docs: app-bundle layout, FS-020), for a
# CuBit image build to take by a pinned hash:
#   CUBIT_REPO=<CuBit checkout> stage-bundle.sh DEST
# Builds the browser for CuBit (build-browser.sh cubit), then writes
# DEST/Ladybird/<version>/, self-contained:
#   ladybird-<program>.app   each helper (Hub, WebContent, RequestServer,
#                            ImageDecoder, Compositor) with its manifest's
#                            sections, stripped; NOT signed: a CuBit image
#                            build signs what it places (tools/sign_programs.py,
#                            SIGN-001), with its own builder key
#   data/icudt78l.dat        ICU's data
#   certs/cacert-*.pem       the pinned root bundle (deps/pinned-files)
#   share/Lagom/...          Ladybird's resource files (fonts, themes, icons,
#                            about pages), where Ladybird looks beside its
#                            programs
#   fonts/                   IBM Plex (OFL.txt beside it) and fonts.conf, the
#                            bundle's fontconfig configuration (the getenv
#                            shim's FONTCONFIG_FILE)
# and DEST/Ladybird/<version>.json: the bundle's record (format, name,
# version, Ladybird's and this repository's commits, and every file's path,
# size and SHA-256). Its SHA-256, printed last, is what CuBit pins
# (userspace/ladybird/bundle.pin there); the debug information goes to
# DEST/debug/<build-id>.debug.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout}" && pwd)
export CUBIT_REPO=$repo
dest=$(realpath -m "${1:?usage: stage-bundle.sh DEST}")
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
# The trees by their canonical aliases from here on (reproducible bytes).
source "$here/canonical-paths.sh"
name=Ladybird
version=$(awk '$1 == "ladybird" { print $2 }' "$port/UPSTREAM" | head -1)
release=2026.52.0
programs=(Hub WebContent RequestServer ImageDecoder Compositor)

bash "$here/build-browser.sh" cubit "${programs[@]}"
built=$work/out/browser-cubit
build=$work/build-browser-cubit
make -C "$(realpath "$repo")/kernel" ccl-manifest >/dev/null

bundle=$dest/$name/$release
rm -rf "$bundle" "$dest/$name/$release.json"
mkdir -p "$bundle/data" "$bundle/certs" "$dest/debug"
interim_dir=$dest/interim-manifests
source "$here/package-lib.sh"
for program in "${programs[@]}"; do
    app=$(app_name "$program")
    package "$built/$program" "$(manifest_for "$program")" "$app" "$bundle"
    # The debug information by build-id, then the program without it.
    build_id=$(readelf -n "$bundle/$app" | awk '/Build ID/ { print $3 }')
    objcopy --only-keep-debug "$bundle/$app" "$dest/debug/$build_id.debug"
    strip --strip-unneeded "$bundle/$app"
    # The build-id of what ships: the linker's covers the debug information
    # too, whose producer lines and directories can name the build machine's
    # paths; this one is the SHA-1 of the stripped program (its own id
    # zeroed), written into the program and its debug file alike.
    shipped_id=$(python3 "$here/shipped-build-id.py" "$bundle/$app" "$dest/debug/$build_id.debug")
    [ "$shipped_id" = "$build_id" ] || mv "$dest/debug/$build_id.debug" "$dest/debug/$shipped_id.debug"
done
cp "$(find "$build/share" -name 'icudt*l.dat' | head -1)" "$bundle/data/"
cp "$work/deps/files/"cacert-*.pem "$bundle/certs/"
mkdir -p "$bundle/share"
cp -r "$build/share/Lagom" "$bundle/share/"
rm -rf "$bundle/share/Lagom/icu"
# The fonts and fontconfig's configuration (package-lib.sh's bundle_fonts).
bundle_fonts "$bundle/fonts"
build_fontconfig_cache "$bundle"

python3 - "$bundle" "$dest/$name/$release.json" "$name" "$release" "$version" \
    "$(git -C "$port" rev-parse HEAD)" "$(git -C "$port" status --porcelain | grep -q . && echo dirty || echo clean)" <<'PY'
import hashlib, json, sys
from pathlib import Path
bundle, record, name, release, ladybird, port_commit, port_state = sys.argv[1:]
root = Path(bundle)
files = {}
for path in sorted(p for p in root.rglob("*") if p.is_file()):
    data = path.read_bytes()
    relative = path.relative_to(root).as_posix()
    files[relative] = {
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "kind": "program" if relative.endswith(".app") and "/" not in relative else "data",
    }
Path(record).write_text(json.dumps({
    "format": "cubit-app-bundle-1",
    "name": name,
    "version": release,
    "ladybird_commit": ladybird,
    "port_commit": port_commit,
    "port_tree": port_state,
    "files": files,
}, indent=1, sort_keys=True) + "\n")
PY
rmdir "$interim_dir" 2>/dev/null || true
echo "stage-bundle.sh: $bundle ($(du -sh "$bundle" | cut -f1), $(find "$bundle" -type f | wc -l) files)"
echo "bundle record: $dest/$name/$release.json"
echo "bundle sha256: $(sha256sum "$dest/$name/$release.json" | cut -d' ' -f1)"
