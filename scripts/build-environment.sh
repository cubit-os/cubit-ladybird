# The build environment of a CuBit Ladybird build, sourced by build-js.sh and
# build-deps.sh with repo, port, work, variant (cubit|linux-musl) and
# vcpkg_root set: the build tools from the pinned nixpkgs, the variant's
# compilers (cc, cxx) under the names autotools ports look for, and vcpkg.
# The work tree, for the toolchain's reproducible-path prefix maps
# (toolchain/common.cmake) in every compiler run, vcpkg's ports' too.
export LADYBIRD_WORK=$work

# Build tools from the pinned nixpkgs that the CuBit shell does not carry
# (vcpkg's ports and Ladybird's configure need them).
tools=$(nix build --inputs-from "$(realpath "$repo")" --no-link --print-out-paths \
    nixpkgs#cmake nixpkgs#ninja nixpkgs#pkg-config nixpkgs#gnumake \
    nixpkgs#autoconf nixpkgs#automake nixpkgs#libtool nixpkgs#autoconf-archive \
    nixpkgs#zip nixpkgs#unzip nixpkgs#curl nixpkgs#gnutar)
for tool in $tools; do
    [ -d "$tool/bin" ] && PATH=$tool/bin:$PATH
    [ -d "$tool/share/aclocal" ] && ACLOCAL_PATH=$tool/share/aclocal${ACLOCAL_PATH:+:$ACLOCAL_PATH}
done
export PATH ACLOCAL_PATH

# The CuBit libc, brought up to date every time (make is incremental): a
# program links it statically, and it mirrors kernel limits from the user
# runtime's CuBit.Kernel_ABI (Maximum_Owned_Region_Bytes: its mmap refuses a
# larger reservation itself). A libc older than its sources linked js
# against the old 2 GiB limit, and its GC reservation failed with ENOMEM on
# a kernel that allows it (2026-11-26).
make -C "$(realpath "$repo")/kernel" libc >/dev/null

# Autotools ports (ICU, ncurses, libedit) configure with
# --host=x86_64-unknown-linux-musl (the triplets) and look for the compiler
# under that prefix, falling back to the build machine's gcc; vcpkg does
# not hand them the toolchain's. These names are the variant's compilers.
case $variant in
    cubit) cc=$port/toolchain/cubit-cc cxx=$port/toolchain/cubit-c++ ;;
    linux-musl) cc=$port/toolchain/musl-cc cxx=$port/toolchain/musl-c++ ;;
esac
tool_dir=$work/tools-$variant
mkdir -p "$tool_dir"
for name in gcc cc; do ln -sfn "$cc" "$tool_dir/x86_64-unknown-linux-musl-$name"; done
for name in g++ c++; do ln -sfn "$cxx" "$tool_dir/x86_64-unknown-linux-musl-$name"; done
for name in ar ranlib nm strip objcopy; do
    ln -sfn "$(command -v "$name")" "$tool_dir/x86_64-unknown-linux-musl-$name"
done
export PATH=$tool_dir:$PATH
# The Nix shell exports CC=gcc and CXX=g++, which autotools would take over
# the prefixed names (and the host ports' gcc is on PATH anyway).
unset CC CXX
[ -x "$vcpkg_root/vcpkg" ] || "$vcpkg_root/bootstrap-vcpkg.sh" -disableMetrics

