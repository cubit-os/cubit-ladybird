#!/usr/bin/env bash
# Stage Ladybird's CuBit programs for a CuBit image or test disk:
#   CUBIT_REPO=<CuBit checkout> CUBIT_SIGNING=<signing directory> stage.sh DEST
# Builds them (build-js.sh cubit), then writes DEST/ladybird-js.app and
# DEST/ladybird-test262.app,
# stripped and signed with CuBit's own sign step (tools/sign_programs.py,
# SIGN-001; the debug information goes to DEST/debug by build-id), and
# DEST/data/ with the files the programs read at run time (ICU's data),
# and DEST/test262/ with the pinned test262's harness and tests and
# list.txt, the tests to run (as libjs-test262 finds them: every .js under
# test/ but the _FIXTURE files, sorted), named as CuBit's test disk holds
# them (@nvme:0/test262/...). CuBit's tests/ladybird/build.sh takes them
# from there.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout}" && pwd)
signing=${CUBIT_SIGNING:?CUBIT_SIGNING names the signing directory (make -C kernel signing-key)}
dest=${1:?usage: stage.sh DEST}
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")

bash "$here/build-js.sh" cubit
make -C "$repo/kernel" ccl-sign >/dev/null
mkdir -p "$dest/data" "$dest/debug"
cp "$work/out/cubit/ladybird-js.app" "$work/out/cubit/ladybird-test262.app" "$dest/"
cp "$work/out/cubit/"icudt*l.dat "$dest/data/"
bash "$here/checkout.sh" test262 "$work/test262"
rm -rf "$dest/test262"
mkdir -p "$dest/test262"
cp -r "$work/test262/harness" "$work/test262/test" "$dest/test262/"
(cd "$dest/test262" && find test -name '*.js' ! -name '*_FIXTURE*' | LC_ALL=C sort |
    sed 's|^|@nvme:0/test262/|') > "$dest/test262/list.txt"
python3 "$repo/tools/sign_programs.py" "$dest" --signing "$signing" \
    --sign-tool "$repo/userspace/ccl/build/sign/ccl-sign" --debug-dir "$dest/debug"
echo "stage.sh: $dest"
ls -la "$dest" "$dest/data"; wc -l < "$dest/test262/list.txt"
