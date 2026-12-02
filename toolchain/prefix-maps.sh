# Sourced by the compiler wrappers (musl-cc, musl-c++, cubit-cc, cubit-c++):
# prefix_maps, the -ffile-prefix-map options that name the work tree
# (LADYBIRD_WORK), this repository and the CuBit checkout (CUBIT_REPO) by
# fixed prefixes, each by the name it is given (scripts/canonical-paths.sh's
# aliases) and by its real path (what a compiler's working directory
# reports, DW_AT_comp_dir). In the wrappers rather than in the build's
# flags, because configure scripts record the flags as data (OpenSSL's
# "compiler:" line): there the flags would carry the very paths they hide.
prefix_maps=()
toolchain_directory=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
for tree in "${LADYBIRD_WORK:-}=/ladybird/work" "$toolchain_directory/..=/ladybird/port" \
            "${CUBIT_REPO:-}=/ladybird/cubit"; do
    from=${tree%%=*} to=${tree#*=}
    [ -n "$from" ] && [ -d "$from" ] || continue
    given=$(cd "$from" && pwd)
    prefix_maps+=("-ffile-prefix-map=$given=$to")
    real=$(cd "$from" && pwd -P)
    [ "$real" = "$given" ] || prefix_maps+=("-ffile-prefix-map=$real=$to")
done
# The dependency tree, a stamped directory behind the work tree's deps link
# (build-deps.sh), by one name whatever its stamp: LADYBIRD_DEPS while it is
# built, the link after. Last, because GCC applies the last map that matches.
deps_tree=${LADYBIRD_DEPS:-${LADYBIRD_WORK:+$LADYBIRD_WORK/deps}}
if [ -n "$deps_tree" ] && [ -d "$deps_tree" ]; then
    prefix_maps+=("-ffile-prefix-map=$(cd "$deps_tree" && pwd)=/ladybird/work/deps")
    prefix_maps+=("-ffile-prefix-map=$(cd "$deps_tree" && pwd -P)=/ladybird/work/deps")
fi
