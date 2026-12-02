#!/usr/bin/env bash
# The Linux reference for test262 on CuBit: the hosted twin's
# test262-runner (build-js.sh linux-musl) over the same pinned test262, with
# Ladybird's own driver (libjs-test262 main.py, batches of 250, 10 s per
# test). Writes OUT.json (totals) and OUT-per-file.json (each test's result):
#   CUBIT_REPO=... test262-reference.sh OUT [JOBS]
# The driver's one third-party module, tqdm (a progress bar), is replaced
# by a stand-in when it is not installed.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
out=${1:?usage: test262-reference.sh OUT [JOBS]}
jobs=${2:-$(nproc)}
bash "$here/checkout.sh" test262 "$work/test262"
bash "$here/checkout.sh" libjs-test262 "$work/libjs-test262"
shim=$work/python-shim
mkdir -p "$shim"
python3 -c 'import tqdm' 2>/dev/null || cp "$port/scripts/tqdm_stand_in.py" "$shim/tqdm.py"
(cd "$work/libjs-test262" && PYTHONPATH=$shim python3 main.py -j "$work/out/linux-musl/test262-runner" \
    -t "$work/test262" -c "$jobs" --json --per-file "$out-per-file.json") > "$out.json"
