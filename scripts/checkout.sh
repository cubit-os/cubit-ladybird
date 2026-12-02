#!/usr/bin/env bash
# A checkout of a pinned upstream (UPSTREAM) at its commit:
#   checkout.sh ladybird|vcpkg|test262|libjs-test262 DIR
# DIR is created when missing (a shallow fetch of exactly that commit). An
# existing DIR must be a clean checkout: one at another commit moves to the
# pin when its tracked files are unchanged; local edits stop the build
# (CuBit's Ladybird port changes nothing in Ladybird's tree). The vcpkg pin
# must be Ladybird's own vcpkg.json builtin-baseline.
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
name=${1:?usage: checkout.sh NAME DIR (UPSTREAM)}
dir=${2:?usage: checkout.sh ladybird|vcpkg DIR}
read -r commit url < <(awk -v n="$name" '$1 == n { print $2, $3 }' "$here/UPSTREAM")
[ -n "${commit:-}" ] || { echo "checkout.sh: no upstream $name in UPSTREAM" >&2; exit 1; }
if [ ! -e "$dir" ]; then
    mkdir -p "$dir"
    git -C "$dir" init -q
fi
if [ "$(git -C "$dir" rev-parse -q --verify HEAD 2>/dev/null)" != "$commit" ]; then
    if git -C "$dir" rev-parse -q --verify HEAD >/dev/null && ! git -C "$dir" diff --quiet HEAD; then
        echo "checkout.sh: $dir has local changes and is not at the pinned $commit" >&2
        exit 1
    fi
    git -C "$dir" cat-file -e "$commit^{commit}" 2>/dev/null ||
        git -C "$dir" fetch -q --depth 1 "$url" "$commit"
    git -C "$dir" checkout -q --detach "$commit"
fi
# vcpkg reads older versions of its ports (the overrides Ladybird pins)
# from its own history, so a vcpkg checkout is made whole.
if [ "$name" = vcpkg ] && [ "$(git -C "$dir" rev-parse --is-shallow-repository)" = true ]; then
    git -C "$dir" fetch -q --unshallow "$url"
fi
if ! git -C "$dir" diff --quiet HEAD; then
    echo "checkout.sh: $dir differs from the pinned $commit:" >&2
    git -C "$dir" status --short >&2
    exit 1
fi
if [ "$name" = ladybird ]; then
    read -r vcpkg_commit _ < <(awk '$1 == "vcpkg" { print $2, $3 }' "$here/UPSTREAM")
    baseline=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["builtin-baseline"])' "$dir/vcpkg.json")
    if [ "$baseline" != "$vcpkg_commit" ]; then
        echo "checkout.sh: Ladybird's vcpkg baseline is $baseline, UPSTREAM pins vcpkg $vcpkg_commit" >&2
        exit 1
    fi
fi
