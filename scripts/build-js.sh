#!/usr/bin/env bash
# Ladybird's JavaScript tools, js and test262-runner, with the JIT compiled
# out (CuBit is W^X), linked statically: for CuBit, or as the hosted Linux
# twin of the same build (same compiler, flags, sources and options):
#   CUBIT_REPO=<CuBit checkout> build-js.sh cubit|linux-musl
# Run it in CuBit's Nix shell (nix develop in CUBIT_REPO), whose toolchain
# (GCC 15.3 musl cross, the CuBit libc wrappers, Rust) it builds with.
# Ladybird is built unmodified from its pinned commit (UPSTREAM) with its
# own CMake options; everything CuBit-specific is in this repository:
# toolchains (toolchain/), vcpkg triplets and a cut-down manifest of
# Ladybird's own (vcpkg/), configure-only placeholders
# (scripts/configure-stubs.py), and the compatibility layer (compat/):
# mimalloc's interface over CuAlloc, and the few calls CuBit's libc leaves
# to it. LADYBIRD_WORK (default build/ here) holds the checkouts, vcpkg's
# trees, the build trees and the results in $LADYBIRD_WORK/out/<variant>.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout to build against}" && pwd)
export CUBIT_REPO=$repo
variant=${1:-}
case $variant in
    cubit|linux-musl) ;;
    *) echo "usage: build-js.sh cubit|linux-musl" >&2; exit 2 ;;
esac
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
src=$work/ladybird
vcpkg_root=$work/vcpkg
mkdir -p "$work"
bash "$here/checkout.sh" ladybird "$src"
bash "$here/checkout.sh" vcpkg "$vcpkg_root"

source "$here/build-environment.sh"

# What js and test262-runner link: AK's (fast-float, simdutf, zmij,
# llvm-libc's math), LibUnicode's ICU, LibJS's simdjson, LibCompress's zlib,
# and js's line editor, libedit, with the ncurses that Ladybird's Linux
# build takes from the host system. libedit's configure looks for ncurses
# in the installed tree, so ncurses is installed first (an install keeps
# what its manifest still names).
ports=(fast-float icu simdutf simdjson zmij llvm-libc libedit zlib wuffs)
# One installed tree per variant: a manifest-mode install removes whatever
# its manifest does not name, other triplets' packages too.
installed=$work/installed-$variant
triplet=x64-$variant
# No binary cache: vcpkg's package hashes do not cover everything these
# builds depend on (the compilers on PATH above), so a cached package can be
# one built another way.
vcpkg_install() {
    "$vcpkg_root/vcpkg" install --x-manifest-root="$1" --x-install-root="$installed" \
        --triplet="$triplet" --host-triplet=x64-linux-buildhost \
        --overlay-ports="$src/Meta/CMake/vcpkg/overlay-ports" --overlay-triplets="$port/vcpkg/triplets" \
        --clean-after-build --disable-metrics --binarysource=clear
}
# A failed port leaves its configured build tree behind, which the next
# attempt builds on as it stands (an old configure's compiler and all).
rm -rf "$vcpkg_root/buildtrees" "$vcpkg_root/packages"
python3 "$port/vcpkg/manifest.py" "$src/vcpkg.json" "$work/manifest-$variant-system" --system ncurses
vcpkg_install "$work/manifest-$variant-system"
python3 "$port/vcpkg/manifest.py" "$src/vcpkg.json" "$work/manifest-$variant" "${ports[@]}" --system ncurses
vcpkg_install "$work/manifest-$variant"

python3 "$here/configure-stubs.py" "$work/stubs"
export PKG_CONFIG_LIBDIR=$work/stubs/pkgconfig:$installed/$triplet/lib/pkgconfig
mapfile -t stub_arguments < "$work/stubs/cmake-args.txt"

# The compatibility layer's objects, linked into every program of the
# variant: compat/cubit for CuBit, compat/linux-musl for the twin. Each
# object replaces one libc call by -Wl,--wrap.
compat_objects=$work/compat-$variant
mkdir -p "$compat_objects"
compat_link=()
# The wraps for this variant (compat/wraps.txt, shared with the browser).
wrap_variant=$([ "$variant" = cubit ] && echo cubit || echo twin)
compat_sources=()
while IFS=: read -r wrap_for source symbol; do
    case "$wrap_for" in ''|'#'*) continue ;; esac
    if [ "$wrap_for" = "$wrap_variant" ]; then compat_sources+=("$port/$source:$symbol"); fi
done < "$port/compat/wraps.txt"
if [ "$variant" = cubit ]; then
    # The typed parameters' signature identity, for icu-data-parameter.cpp.
    CUBIT_REPO=$repo bash "$port/compat/identity.sh" "$compat_objects"
fi
declare -A compat_built=()
for entry in "${compat_sources[@]}"; do
    source=${entry%%:*} wrapped=${entry#*:}
    object=$compat_objects/$(basename "${source%.cpp}").o
    # A source that wraps several calls is compiled and linked once.
    if [ -n "${compat_built[$object]:-}" ]; then
        compat_link+=("-Wl,--wrap=$wrapped")
        continue
    fi
    compat_built[$object]=1
    # -fno-exceptions: a shim is a C function in C++ (it replaces a libc
    # call by -Wl,--wrap) and never throws; without it, a lock guard's
    # cleanup needs C++'s unwinder, which a C program (CMake's compiler
    # check links these into one) does not have. A throw from inside one
    # (a std::mutex error) terminates instead: it fails closed.
    "$cxx" -std=c++23 -O2 -Wall -Wextra -Werror -fno-exceptions -march=x86-64-v3 -I"$compat_objects" -c "$source" -o "$object"
    compat_link+=("$object" "-Wl,--wrap=$wrapped")
done

build=$work/build-$variant
export CARGO_HOME=$work/cargo-home
# Configured every time (incremental): the compat objects and flags below
# are cache values a stale build tree would keep.
cmake -S "$src" -B "$build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$vcpkg_root/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$port/toolchain/$variant.cmake" \
    -DVCPKG_TARGET_TRIPLET="$triplet" -DVCPKG_HOST_TRIPLET=x64-linux-buildhost \
    -DVCPKG_INSTALLED_DIR="$installed" -DVCPKG_MANIFEST_INSTALL=OFF \
    -DVCPKG_OVERLAY_TRIPLETS="$port/vcpkg/triplets" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_SHARED_LIBS=OFF \
    -DENABLE_GUI_TARGETS=OFF -DENABLE_JS_JIT=OFF -DBUILD_TESTING=OFF \
    -DLADYBIRD_ENABLE_CPPTRACE=OFF -DLADYBIRD_ENABLE_CCACHE=OFF \
    -DLADYBIRD_ENABLE_UPDATE_CHECK=OFF \
    -DCMAKE_EXE_LINKER_FLAGS="-L$port/vcpkg/ncurses-alias -L$installed/$triplet/lib ${compat_link[*]}" \
    -Dmimalloc_DIR="$port/compat/mimalloc-cualloc" "${stub_arguments[@]}"
# Rust's std for x86_64-unknown-linux-musl, built from the toolchain's own
# sources (the CuBit Rust has no prebuilt one), with the crates' flags.
export RUSTC_BOOTSTRAP=1 CARGO_UNSTABLE_BUILD_STD=std,panic_abort
# The main thread's stack, as Linux gives it (8 MiB): LibJS recurses deeply
# (test262's stack-overflow tests). cubit-c++ makes it the program's stack
# contract; the twin's comes from the host's limit.
export CUBIT_STACK_SIZE=8388608
# The compatibility layer's objects are link options, which ninja does not
# track: relink every time (cheap).
rm -f "$build/bin/js" "$build/bin/test262-runner"
ninja -C "$build" js test262-runner

out=$work/out/$variant
mkdir -p "$out"
for tool in js test262-runner; do
    cp "$build/bin/$tool" "$out/$tool"
done
icu_data=$(find "$build/share" -name 'icudt*l.dat' | head -1)
cp "$icu_data" "$out/"
if [ "$variant" = cubit ]; then
    # CuBit programs: each ELF with its CCL manifest's sections added after
    # the link (procmgr reads them from the file; they are not loaded).
    make -C "$repo/kernel" ccl-manifest >/dev/null
    package() {
        local elf=$1 manifest=$2 app=$3 section
        local objects=$work/manifest-objects
        mkdir -p "$objects"
        "$repo/userspace/ccl/build/manifest/ccl-manifest" \
            "$repo/userspace/ccl/catalogs/native-runtime-services.ccl" "$manifest" \
            --schema "$repo/userspace/ccl/interfaces/executable-manifest.ccl" > "$objects/$app.S"
        as --64 "$objects/$app.S" -o "$objects/$app.o"
        cp "$elf" "$out/$app.tmp"
        for section in $(readelf -SW "$objects/$app.o" | grep -o '\.cubit\.[a-z_.]*' | sort -u); do
            objcopy --dump-section "$section=$objects/$app$section.bin" "$objects/$app.o"
            objcopy --add-section "$section=$objects/$app$section.bin" "$out/$app.tmp"
        done
        mv "$out/$app.tmp" "$out/$app"
    }
    package "$out/js" "$port/manifests/js.ccl" ladybird-js.app
    package "$out/test262-runner" "$port/manifests/test262-runner.ccl" ladybird-test262.app
fi
echo "build-js.sh: $out ($(du -sh "$out" | cut -f1))"
