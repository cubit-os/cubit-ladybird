#!/usr/bin/env bash
# Ladybird's browser processes, statically linked, for CuBit or for its
# hosted Linux/musl twin (same compiler, flags, sources and dependencies):
#   CUBIT_REPO=<CuBit checkout> build-browser.sh cubit|linux-musl [TARGET...]
# Run it in CuBit's Nix shell after build-deps.sh. Builds from the pinned,
# unmodified Ladybird through cmake/CMakeLists.txt (Ladybird's top level
# without its Qt UI, plus this repository's compat/, net/ and frontend/),
# offline: the Rust crates come from the fetch (build-deps.sh --fetch runs
# fetch-crates.sh). TARGETs default to the headless browser's helpers and
# the networking check. Results: $LADYBIRD_WORK/out/browser-<variant>/,
# with sizes.txt (each program's size, and its size stripped).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
port=$(cd "$here/.." && pwd)
repo=$(cd "${CUBIT_REPO:?CUBIT_REPO names the CuBit checkout to build against}" && pwd)
export CUBIT_REPO=$repo
variant=${1:-}
case $variant in
    cubit|linux-musl) shift ;;
    *) echo "usage: build-browser.sh cubit|linux-musl [TARGET...]" >&2; exit 2 ;;
esac
targets=("$@")
[ ${#targets[@]} -gt 0 ] || targets=(Hub WebContent RequestServer ImageDecoder Compositor MediaServer AudioServer VideoDecoderServer ladybird-request-check)
work=$(realpath -m "${LADYBIRD_WORK:-$port/build}")
# The trees by their canonical aliases from here on (reproducible bytes).
source "$here/canonical-paths.sh"
src=$work/ladybird
vcpkg_root=$work/vcpkg
deps=$work/deps
triplet=x64-linux-musl
installed=$deps/installed
[ -f "$installed/vcpkg/status" ] || { echo "build-browser.sh: no dependencies in $installed (build-deps.sh)" >&2; exit 1; }
GIT_ALLOW_PROTOCOL=file bash "$here/checkout.sh" ladybird "$src"

source "$here/build-environment.sh"
dead=http://127.0.0.1:9
export http_proxy=$dead https_proxy=$dead HTTP_PROXY=$dead HTTPS_PROXY=$dead ALL_PROXY=$dead
export GIT_ALLOW_PROTOCOL=file CARGO_NET_OFFLINE=true
export PKG_CONFIG_LIBDIR=$installed/$triplet/lib/pkgconfig:$installed/$triplet/share/pkgconfig

# The compatibility layer's objects (compat/, agent 1's), linked into every
# program of the variant as build-js.sh links them: each replaces one libc
# call by -Wl,--wrap. compat/wraps.txt lists them (VARIANT:SOURCE:SYMBOL,
# VARIANT cubit or twin); compat/identity.sh, when present, writes the
# headers they include (the launch parameters' identity) into a directory.
compat_objects=$work/compat-browser-$variant
mkdir -p "$compat_objects"
compat_link=()
compat_includes=()
if [ -f "$port/compat/identity.sh" ]; then
    bash "$port/compat/identity.sh" "$compat_objects/include"
    compat_includes=(-I "$compat_objects/include")
fi
case $variant in cubit) wrap_variant=cubit ;; linux-musl) wrap_variant=twin ;; esac
if [ -f "$port/compat/wraps.txt" ]; then
    mapfile -t compat_sources < <(awk -F: -v v="$wrap_variant" '$1 == v { print $2 ":" $3 }' "$port/compat/wraps.txt")
else
    case $variant in
        cubit) compat_sources=("compat/cubit/shared-file-mappings.cpp:mmap") ;;
        linux-musl) compat_sources=("compat/linux-musl/main-thread-stack.cpp:pthread_getattr_np") ;;
    esac
fi
declare -A compat_built=()
for entry in "${compat_sources[@]}"; do
    source=$port/${entry%%:*} wrapped=${entry#*:}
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
    "$cxx" -std=c++23 -O2 -Wall -Wextra -Werror -fno-exceptions -march=x86-64-v3 "${compat_includes[@]}" -c "$source" -o "$object"
    compat_link+=("$object" "-Wl,--wrap=$wrapped")
done

build=$work/build-browser-$variant
# A tree configured at another path (before the canonical aliases) cannot be
# reconfigured where it is named now: configure it afresh.
if [ -f "$build/CMakeCache.txt" ] && ! grep -qx "CMAKE_CACHEFILE_DIR:INTERNAL=$build" "$build/CMakeCache.txt"; then
    rm -rf "$build/CMakeCache.txt" "$build/CMakeFiles"
fi
export CARGO_HOME=$work/cargo-home
# Ladybird's configure would download Chromium's HSTS preload list from its
# main branch; it gets the pinned one (deps/pinned-files) where it looks,
# with its downloads off.
caches=$work/ladybird-caches
mkdir -p "$caches/HSTSPreload" "$caches/NotoEmoji/8998f5dd683424a73e2314a8c1f1e359c19e8742"
cp "$deps/files/transport_security_state_static.json" "$caches/HSTSPreload/"
cp "$deps/files/Noto-COLRv1.ttf" "$caches/NotoEmoji/8998f5dd683424a73e2314a8c1f1e359c19e8742/Noto-COLRv1.ttf"
cp "$deps/files/Noto-COLRv1-LICENSE" "$caches/NotoEmoji/8998f5dd683424a73e2314a8c1f1e359c19e8742/LICENSE"
cmake -S "$port/cmake" -B "$build" -G Ninja \
    -DLADYBIRD_SOURCE_DIR="$src" -DCUBIT_LADYBIRD_VARIANT="$variant" \
    -DCMAKE_TOOLCHAIN_FILE="$vcpkg_root/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$port/toolchain/$variant.cmake" \
    -DVCPKG_TARGET_TRIPLET="$triplet" -DVCPKG_HOST_TRIPLET=x64-linux-buildhost \
    -DVCPKG_INSTALLED_DIR="$installed" -DVCPKG_MANIFEST_MODE=OFF -DVCPKG_MANIFEST_INSTALL=OFF \
    -DVCPKG_OVERLAY_TRIPLETS="$port/vcpkg/triplets" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_SHARED_LIBS=OFF \
    -DENABLE_JS_JIT=ON -DBUILD_TESTING=OFF \
    -DENABLE_LADYBIRD_ALLOCATOR=OFF -DLADYBIRD_CARGO_REPLAY=OFF \
    -DLADYBIRD_ENABLE_CPPTRACE=OFF -DLADYBIRD_ENABLE_CCACHE=OFF \
    -DLADYBIRD_ENABLE_UPDATE_CHECK=OFF \
    -DENABLE_NETWORK_DOWNLOADS=OFF -DLADYBIRD_CACHE_DIR="$caches" \
    -DCMAKE_EXE_LINKER_FLAGS="-L$port/vcpkg/ncurses-alias -L$installed/$triplet/lib ${compat_link[*]}"
# Rust's std built from the toolchain's sources (build-js.sh).
export RUSTC_BOOTSTRAP=1 CARGO_UNSTABLE_BUILD_STD=std,panic_abort
# The main thread's stack, as Linux gives it (8 MiB; build-js.sh).
export CUBIT_STACK_SIZE=8388608
started=$(date +%s)
# NINJA_ARGS: e.g. "-k 0" to see every failure of a run.
# And the resource files the helpers read (fonts, themes, icons, about
# pages: $build/share/Lagom), which upstream's UI build copies.
ninja -C "$build" ${NINJA_ARGS:-} "${targets[@]}" ladybird_build_resource_files
echo "build-browser.sh: built in $(( ($(date +%s) - started) / 60 )) min"

out=$work/out/browser-$variant
mkdir -p "$out"
: > "$out/sizes.txt"
for target in "${targets[@]}"; do
    # Upstream 2026.49+ renames helper executables via OUTPUT_NAME (ladybird-*).
    case "$target" in
        Hub)                output_name=ladybird-hub ;;
        WebContent)         output_name=ladybird-render ;;
        RequestServer)      output_name=ladybird-net ;;
        ImageDecoder)       output_name=ladybird-image ;;
        Compositor)         output_name=ladybird-gpu ;;
        MediaServer)        output_name=ladybird-media ;;
        AudioServer)        output_name=ladybird-audio ;;
        VideoDecoderServer) output_name=ladybird-video ;;
        *)                  output_name=$target ;;
    esac
    binary=$(find "$build/bin" "$build/libexec" -maxdepth 1 \( -name "$target" -o -name "$output_name" \) -type f 2>/dev/null | head -1)
    [ -n "$binary" ] || { echo "build-browser.sh: no binary for $target ($output_name)" >&2; exit 1; }
    cp "$binary" "$out/$target"
    strip -o "$out/$target.stripped" "$binary"
    printf '%s\t%s\t%s\n' "$target" "$(stat -c %s "$binary")" "$(stat -c %s "$out/$target.stripped")" >> "$out/sizes.txt"
    rm "$out/$target.stripped"
done
# ICU's data, which the programs look for beside themselves (or by
# LADYBIRD_ICU_DATA).
icu_data=$(find "$build/share" -name 'icudt*l.dat' | head -1)
[ -n "$icu_data" ] && cp "$icu_data" "$out/"
echo "program	bytes	stripped"
column -t "$out/sizes.txt"
