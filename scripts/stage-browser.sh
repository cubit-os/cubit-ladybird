#!/usr/bin/env bash
# Stage Ladybird's browser processes for a CuBit image or test disk:
#   CUBIT_REPO=<CuBit checkout> CUBIT_SIGNING=<signing directory> \
#       stage-browser.sh DEST [PROGRAM...]
# Builds them (build-browser.sh cubit), then writes DEST/ladybird-<name>.app
# for each (default: Hub, WebContent, RequestServer, ImageDecoder,
# Compositor, and ladybird-request-check), each ELF with its CCL manifest's
# sections added after the link, stripped and signed with CuBit's own sign
# step (tools/sign_programs.py, SIGN-001; the debug information goes to
# DEST/debug by build-id). And the files they read at run time:
# DEST/data/ (ICU's data), DEST/certs/ (the pinned root bundle,
# deps/pinned-files, which RequestServer is given by --certificate), and
# DEST/sizes.txt (each program's bytes, and stripped).
#
# Manifests: manifests/<Program>.ccl (agent 1's: IPC and spawn semantics)
# where it exists; ladybird-request-check's is net/request-check.ccl. A
# helper without one yet gets an interim manifest (DEST/interim-manifests/),
# which says so: its identity, the filesystem and logstore, and its
# unix.stdout and unix.stderr outlets, enough to load, not to run as a
# browser process.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout}" && pwd)
signing=${CUBIT_SIGNING:?CUBIT_SIGNING names the signing directory (make -C kernel signing-key)}
dest=${1:?usage: stage-browser.sh DEST [PROGRAM...]}
shift
programs=("$@")
[ ${#programs[@]} -gt 0 ] || programs=(Hub WebContent RequestServer ImageDecoder Compositor MediaServer AudioServer ladybird-request-check)
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
# The trees by their canonical aliases from here on (reproducible bytes).
source "$here/canonical-paths.sh"

bash "$here/build-browser.sh" cubit "${programs[@]}"
built=$work/out/browser-cubit
make -C "$(realpath "$repo")/kernel" ccl-manifest ccl-sign >/dev/null
mkdir -p "$dest/data" "$dest/certs" "$dest/debug"

interim_dir=$dest/interim-manifests
source "$here/package-lib.sh"
for program in "${programs[@]}"; do
    package "$built/$program" "$(manifest_for "$program")" "$(app_name "$program")" "$dest"
done
icu_data=$(find "$work/build-browser-cubit/share" -name 'icudt*l.dat' | head -1)
[ -n "$icu_data" ] && cp "$icu_data" "$dest/data/"
cp "$work/deps/files/"cacert-*.pem "$dest/certs/"
rmdir "$dest/interim-manifests" 2>/dev/null || true

python3 "$repo/tools/sign_programs.py" "$dest" --signing "$signing" \
    --sign-tool "$repo/userspace/ccl/build/sign/ccl-sign" --debug-dir "$dest/debug"
{
    echo "program	built	signed-app"
    for program in "${programs[@]}"; do
        printf '%s\t%s\t%s\n' "$program" "$(stat -c %s "$built/$program")" "$(stat -c %s "$dest/$(app_name "$program")")"
    done
} > "$dest/sizes.txt"
column -t "$dest/sizes.txt"
echo "stage-browser.sh: $dest"
