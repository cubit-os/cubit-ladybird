# Canonical build paths, sourced by the build scripts (build-deps.sh,
# build-browser.sh, stage-browser.sh, stage-bundle.sh) after they have set
# port, repo and work: from here on they name the three trees by fixed
# aliases, LADYBIRD_CANONICAL_ROOT/{port,cubit,work} (default
# /var/tmp/cubit-ladybird), symbolic links to the real directories.
#
# Why: some dependencies record the paths they were built at as data, which
# no compiler prefix map reaches: ICU's default data directory, OpenSSL's
# engines and modules directories and its compiler line, FFmpeg's configure
# line, libxml2's catalog. Built at the same alias on every machine, those
# strings, and so the staged bundle's bytes and its record hash, are the same
# wherever the trees really are (scripts/stage-bundle.sh, CuBit's
# userspace/ladybird/bundle.pin).
#
# The aliases are one per machine, so builds through them take turns: the
# first script holds LADYBIRD_CANONICAL_ROOT.lock until it exits, and the
# scripts it runs inherit its aliases. Existing build trees configured at
# real paths are rebuilt at the aliases (CMake keeps the path it was
# configured at).
canonical_root=${LADYBIRD_CANONICAL_ROOT:-/var/tmp/cubit-ladybird}
if [ "${LADYBIRD_CANONICAL_ACTIVE:-}" != "$canonical_root" ]; then
    mkdir -p "$canonical_root"
    exec 9>"$canonical_root.lock"
    if ! flock -n 9; then
        echo "canonical-paths.sh: waiting for another build through $canonical_root" >&2
        flock 9
    fi
    ln -sfn "$(realpath "$port")" "$canonical_root/port"
    ln -sfn "$(realpath "$repo")" "$canonical_root/cubit"
    mkdir -p "$work"
    ln -sfn "$(realpath "$work")" "$canonical_root/work"
    export LADYBIRD_CANONICAL_ACTIVE=$canonical_root
elif [ "$(realpath "$canonical_root/work")" != "$(realpath -m "$work")" ]; then
    echo "canonical-paths.sh: $canonical_root/work is $(realpath "$canonical_root/work"), not $work" >&2
    exit 1
fi
port=$canonical_root/port
repo=$canonical_root/cubit
work=$canonical_root/work
here=$port/scripts
export CUBIT_REPO=$repo LADYBIRD_WORK=$work
