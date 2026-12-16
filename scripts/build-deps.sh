#!/usr/bin/env bash
# Every library Ladybird's browser processes link (WebContent, RequestServer,
# ImageDecoder, Compositor with Skia on the CPU, Hub, and the test tools),
# built once, statically, for both CuBit and its hosted Linux/musl twin:
#   CUBIT_REPO=<CuBit checkout> build-deps.sh [--fetch|--offline]
# Run it in CuBit's Nix shell. With no option it fetches, then builds
# offline. --fetch only fetches (the one step that uses the network):
# the pinned checkouts, vcpkg's tool, and every source archive and tool
# the ports name, each checked against the SHA-512 its port pins. --offline
# only builds, from what --fetch left: vcpkg may take no download from its
# origin (x-block-origin), and git, curl, pip and cargo see dead proxies.
#
# Why vcpkg and not Nix: these are Ladybird's own ports, versions, features
# and patches (its vcpkg.json and overlay ports, Skia's among them), so
# moving the one Ladybird pin (UPSTREAM) moves them all, and nothing of
# Ladybird's dependency graph is restated here.
#
# Why the twin's compilers: the libraries are compiled by the musl cross
# GCC 15.3 with the code generation of every CuBit program (static,
# x86-64-v3, -fno-pie, no red zone, no stack protector) against musl 1.2.6's
# headers, which are the CuBit libc's (checked below, file by file); only a
# program's final link chooses the CuBit libc (toolchain/cubit.cmake) or
# musl (toolchain/linux-musl.cmake). So one build serves both, and
# configure checks run their test programs on the build machine, as they
# were written to, instead of guessing as cross builds do.
#
# LADYBIRD_WORK (default build/ here) holds the checkouts and the trees:
# - deps, a symbolic link to the current tree, deps-<UTC stamp>/: the
#   installed tree (deps/installed/x64-linux-musl), the pinned files
#   (deps/files), logs and report.tsv (each port's version, licence,
#   installed size and build time). Other builds read it while this one runs.
# - deps-shared/: the downloads, the pinned files as fetched, and vcpkg's
#   binary cache (an unchanged port is restored, not rebuilt).
# Each build installs into a fresh deps-<stamp>, and only when it succeeds
# is the deps link switched to it, in one rename. A reader sees the old tree
# or the new one, never a tree being installed. Earlier trees are kept for
# readers still using them; remove them by hand.
#
# The fresh tree is built through the alias LADYBIRD_CANONICAL_ROOT/deps
# (canonical-paths.sh), so the paths it records are the same whatever its
# stamp.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout to build against}" && pwd)
export CUBIT_REPO=$repo
mode=${1:-all}
case $mode in all|--fetch|--offline) ;; *) echo "usage: build-deps.sh [--fetch|--offline]" >&2; exit 2 ;; esac
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
# The trees by their canonical aliases from here on (reproducible bytes).
source "$here/canonical-paths.sh"
src=$work/ladybird
vcpkg_root=$work/vcpkg
shared=$work/deps-shared
mkdir -p "$shared/logs"
stamp=$(date -u +%Y%m%dT%H%M%SZ)
fresh=$work/deps-$stamp
if [ "$mode" != --fetch ]; then
    mkdir "$fresh"
    # Under canonical-paths.sh's lock, as the other aliases.
    ln -sfn "$(realpath "$fresh")" "$canonical_root/deps"
    deps=$canonical_root/deps
    mkdir -p "$deps/logs"
    logs=$deps/logs
else
    logs=$shared/logs
fi
# The compilers' prefix maps name the tree being built (prefix-maps.sh).
export LADYBIRD_DEPS=${deps:-$work/deps}
# Trees from before deps-shared/: their downloads and pinned files are reused.
if [ -d "$work/deps" ] && [ ! -L "$work/deps" ] && [ ! -d "$shared/downloads" ]; then
    [ ! -d "$work/deps/downloads" ] || cp -al "$work/deps/downloads" "$shared/downloads"
    [ ! -d "$work/deps/files" ] || cp -al "$work/deps/files" "$shared/files"
fi

# The browser's ports: Ladybird's vcpkg.json for Linux, without what a
# CuBit build has no use for yet: Qt (the UI is CuBit's own), mimalloc
# (compat/mimalloc-cualloc), cpptrace and libdwarf (stack traces, off),
# and Vulkan (Skia draws on the CPU first). curl goes without HTTP/3
# (QUIC needs UDP sockets, which CuBit's libc does not offer programs).
ports=(angle brotli curl dbus fast-float ffmpeg fontconfig harfbuzz icu libavif
    libjpeg-turbo libpsl libedit libwebp libyuv llvm-libc pdfjs sdl3
    simdjson simdutf skia sqlite3 tiff wuffs zlib zmij)
dropped=(curl:http3 skia:vulkan ffmpeg:vulkan ffmpeg:vaapi)
triplet=x64-linux-musl

if [ "$mode" != --offline ]; then
    bash "$here/checkout.sh" ladybird "$src"
    bash "$here/checkout.sh" vcpkg "$vcpkg_root"
else
    # Offline: the checkouts must already be at their pins.
    GIT_ALLOW_PROTOCOL=file bash "$here/checkout.sh" ladybird "$src"
    GIT_ALLOW_PROTOCOL=file bash "$here/checkout.sh" vcpkg "$vcpkg_root"
fi

variant=linux-musl
source "$here/build-environment.sh"
# Assemblers for the SIMD code of dav1d, libjpeg-turbo and FFmpeg, plus GNU m4
# for libtoolize/autoreconf in libedit and libunistring.
for tool in $(nix build --inputs-from "$(realpath "$repo")" --no-link --print-out-paths nixpkgs#nasm nixpkgs#gnum4); do
    PATH=$tool/bin:$PATH
done
export PATH

# The CuBit libc's headers are musl's: every header both trees have must be
# the same file (the cross toolchain's tree also holds Linux's UAPI headers
# and BSD's sys/queue.h, which CuBit's leaves out; CuBit's adds <cubit/...>).
sysroot_include=$repo/userspace/libc/build/sysroot/include
musl_include=$(echo | "$(cat "$repo/userspace/libc/build/cross-gcc")/bin/x86_64-unknown-linux-musl-gcc" \
    -xc -E -v - 2>&1 | sed -n '/#include <...> search starts here/,/End of search/p' | grep -- '-musl-.*-dev/include$' | tr -d ' ')
[ -d "$musl_include" ] || { echo "build-deps.sh: no musl include directory in the cross gcc's search path" >&2; exit 1; }
differing=$(cd "$sysroot_include" && find . -type f ! -path './cubit/*' -print0 |
    xargs -0 -I{} sh -c 'cmp -s "$1/$2" "$2" || echo "$2"' _ "$musl_include" {})
if [ -n "$differing" ]; then
    echo "build-deps.sh: the CuBit libc's headers differ from the cross toolchain's musl:" >&2
    echo "$differing" >&2
    exit 1
fi

manifest=${deps:-$shared}/manifest
python3 "$port/vcpkg/manifest.py" "$src/vcpkg.json" "$manifest" "${ports[@]}" \
    --system ncurses --drop-feature "${dropped[@]}"

export VCPKG_DOWNLOADS=$shared/downloads
mkdir -p "$VCPKG_DOWNLOADS" "$shared/binary-cache"
tree=${deps:-$shared/fetch-only}
vcpkg_args=(--x-manifest-root="$manifest" --x-install-root="$tree/installed"
    --x-buildtrees-root="$tree/buildtrees" --x-packages-root="$tree/packages"
    --triplet="$triplet" --host-triplet=x64-linux-buildhost
    --overlay-ports="$port/vcpkg/overlay-ports" --overlay-ports="$src/Meta/CMake/vcpkg/overlay-ports"
    --overlay-triplets="$port/vcpkg/triplets"
    --disable-metrics --binarysource="clear;files,$shared/binary-cache,readwrite")

# The files besides vcpkg's ports (deps/pinned-files), checked by hash.
files=$shared/files
mkdir -p "$files"
while read -r name sha256 url encoding; do
    case $name in ''|'#'*) continue ;; esac
    if ! echo "$sha256  $files/$name" | sha256sum -c --status 2>/dev/null; then
        [ "$mode" != --offline ] || { echo "build-deps.sh: $name is not fetched (build-deps.sh --fetch)" >&2; exit 1; }
        curl -sSfL --retry 3 -o "$files/$name.part" "$url"
        if [ "${encoding:-}" = base64 ]; then
            base64 -d "$files/$name.part" > "$files/$name.decoded" && mv "$files/$name.decoded" "$files/$name.part"
        fi
        echo "$sha256  $files/$name.part" | sha256sum -c --status ||
            { echo "build-deps.sh: $name does not have its pinned hash" >&2; exit 1; }
        mv "$files/$name.part" "$files/$name"
    fi
done < "$port/deps/pinned-files"
# The tree's own copy, which the browser builds read (deps/files).
if [ "$mode" != --fetch ]; then
    cp -al "$files" "$deps/files"
fi

if [ "$mode" != --offline ]; then
    "$vcpkg_root/vcpkg" install "${vcpkg_args[@]}" --only-downloads > "$logs/fetch.log" 2>&1 ||
        { tail -30 "$logs/fetch.log" >&2; exit 1; }
    # What ports fetch past --only-downloads' reach (deps/late-downloads).
    while read -r kind name pin url; do
        case $kind in ''|'#'*) continue ;; esac
        [ -f "$VCPKG_DOWNLOADS/$name" ] && continue
        case $kind in
            sha512)
                curl -sSfL --retry 3 -o "$VCPKG_DOWNLOADS/$name.part" "$url"
                echo "$pin  $VCPKG_DOWNLOADS/$name.part" | sha512sum -c --status ||
                    { echo "build-deps.sh: $name does not have its pinned hash" >&2; exit 1; }
                mv "$VCPKG_DOWNLOADS/$name.part" "$VCPKG_DOWNLOADS/$name" ;;
            git)
                clone=$(mktemp -d "$shared/late-git.XXXXXX")
                git -C "$clone" init -q
                git -C "$clone" fetch -q --depth 1 "$url" "$pin"
                git -C "$clone" -c core.autocrlf=false archive "$pin" -o "$VCPKG_DOWNLOADS/$name.part"
                rm -rf "$clone"
                mv "$VCPKG_DOWNLOADS/$name.part" "$VCPKG_DOWNLOADS/$name" ;;
            *) echo "build-deps.sh: unknown kind $kind in deps/late-downloads" >&2; exit 1 ;;
        esac
    done < "$port/deps/late-downloads"
    # Ladybird's Rust crates (its Cargo.lock), and those of the Rust std
    # that build-browser.sh builds from source (-Zbuild-std), into the
    # CARGO_HOME its offline build reads.
    # (Ladybird's Cargo.toml asks for nightly features, as build-browser.sh does.)
    export CARGO_HOME=$work/cargo-home RUSTC_BOOTSTRAP=1
    cargo fetch --locked --manifest-path "$src/Cargo.toml" > "$logs/fetch-crates.log" 2>&1 ||
        { tail -30 "$logs/fetch-crates.log" >&2; exit 1; }
    std_library=$(rustc --print sysroot)/lib/rustlib/src/rust/library
    if [ -f "$std_library/Cargo.lock" ]; then
        cargo fetch --locked --manifest-path "$std_library/Cargo.toml" >> "$logs/fetch-crates.log" 2>&1 ||
            { tail -30 "$logs/fetch-crates.log" >&2; exit 1; }
    fi
    if [ "$mode" = --fetch ]; then
        echo "build-deps.sh: fetched into $VCPKG_DOWNLOADS ($(du -sh "$VCPKG_DOWNLOADS" | cut -f1))"
        exit 0
    fi
fi

# The build, offline.
export X_VCPKG_ASSET_SOURCES="clear;x-block-origin"
dead=http://127.0.0.1:9
export http_proxy=$dead https_proxy=$dead HTTP_PROXY=$dead HTTPS_PROXY=$dead ALL_PROXY=$dead all_proxy=$dead
export no_proxy= NO_PROXY= GIT_ALLOW_PROTOCOL=file CARGO_NET_OFFLINE=true
# A port's pip install (ANGLE's ply) finds its package in the fetched files.
export PIP_NO_INDEX=1 PIP_FIND_LINKS=$files
started=$(date +%s)
status=0
# ncurses first: libedit's configure looks for it in the installed tree,
# and vcpkg's graph does not order them (Ladybird's Linux build takes
# ncurses from the host). The tree is always fresh, so always first.
python3 "$port/vcpkg/manifest.py" "$src/vcpkg.json" "$deps/manifest-ncurses" --system ncurses
ncurses_args=("${vcpkg_args[@]}")
ncurses_args[0]=--x-manifest-root="$deps/manifest-ncurses"
"$vcpkg_root/vcpkg" install "${ncurses_args[@]}" --clean-buildtrees-after-build --clean-packages-after-build \
    > "$deps/logs/build-ncurses.log" 2>&1 || { tail -30 "$deps/logs/build-ncurses.log" >&2; exit 1; }
"$vcpkg_root/vcpkg" install "${vcpkg_args[@]}" --keep-going --clean-buildtrees-after-build --clean-packages-after-build \
    > "$deps/logs/build.log" 2>&1 || status=$?
python3 "$here/deps-report.py" "$deps/installed" "$triplet" "$deps/logs/build.log" > "$deps/report.tsv" || status=1
column -t -s $'\t' "$deps/report.tsv"
grep -E '^error: building' "$deps/logs/build.log" || true
# Checks of what was built, before anyone reads it: SQLite with WAL off.
if [ "$status" -eq 0 ]; then
    check=$deps/checks
    mkdir -p "$check"
    "$port/toolchain/musl-cc" -O1 -I"$deps/installed/$triplet/include" "$port/deps/checks/sqlite-journal.c" \
        -L"$deps/installed/$triplet/lib" -lsqlite3 -lm -o "$check/sqlite-journal" &&
        "$check/sqlite-journal" "$check" || { echo "build-deps.sh: the sqlite-journal check failed" >&2; status=1; }
fi
minutes=$(( ($(date +%s) - started) / 60 ))
if [ "$status" -ne 0 ]; then
    echo "build-deps.sh: $minutes min, vcpkg status $status; $work/deps is unchanged, the failed tree is $fresh" >&2
    exit $status
fi
# The switch, one rename. A tree from before the deps link (a directory,
# which no rename can replace with a link) trades places with the link
# instead, in one renameat2(RENAME_EXCHANGE), and keeps its contents.
previous=$(readlink "$work/deps" 2>/dev/null || true)
ln -sfn "deps-$stamp" "$work/deps.new"
if [ -d "$work/deps" ] && [ ! -L "$work/deps" ]; then
    previous=deps-before-$stamp
    python3 -I - "$work/deps.new" "$work/deps" <<'EXCHANGE'
import ctypes, os, sys
libc = ctypes.CDLL(None, use_errno=True)
AT_FDCWD, RENAME_EXCHANGE = -100, 2
if libc.renameat2(AT_FDCWD, os.fsencode(sys.argv[1]), AT_FDCWD, os.fsencode(sys.argv[2]), RENAME_EXCHANGE) != 0:
    raise SystemExit(f"build-deps.sh: renameat2: {os.strerror(ctypes.get_errno())}")
EXCHANGE
    mv -T "$work/deps.new" "$work/$previous"
else
    mv -T "$work/deps.new" "$work/deps"
fi
echo "build-deps.sh: $minutes min, vcpkg status 0; $work/deps is now deps-$stamp (was ${previous:-nothing}, kept)"
echo "build-deps.sh: $work/deps/installed/$triplet"
