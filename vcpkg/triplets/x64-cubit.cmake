# vcpkg triplet: Ladybird's dependencies for CuBit, static, built through
# the CuBit toolchain (../../cmake/cubit.cmake).
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)
set(VCPKG_BUILD_TYPE release)
# The CuBit checkout the toolchain builds against (scripts/build-js.sh).
# LADYBIRD_WORK, LADYBIRD_DEPS: the compilers' reproducible-path prefix maps.
set(VCPKG_ENV_PASSTHROUGH CUBIT_REPO LADYBIRD_WORK LADYBIRD_DEPS)
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/../../toolchain/cubit.cmake")
# A CuBit program cannot run on the build machine: autotools ports must
# configure as cross builds.
set(VCPKG_MAKE_BUILD_TRIPLET "--host=x86_64-unknown-linux-musl")
# Their configure scripts find this triplet's compilers by that prefix
# (x86_64-unknown-linux-musl-gcc ...), which build-js.sh puts on PATH.
# ncurses (libedit's terminal library, which Ladybird's Linux build takes
# from the host) asks musl for wcwidth and strdup without a feature-test
# macro; GCC 15's C23 default makes the implicit declarations errors.
if (PORT STREQUAL "ncurses")
    set(VCPKG_C_FLAGS "-D_GNU_SOURCE")
    set(VCPKG_CXX_FLAGS "-D_GNU_SOURCE")
endif()
# libedit's configure links -lncurses and includes <ncurses.h>: the wide
# library under that name (ncurses-alias) and vcpkg's header directory.
if (PORT STREQUAL "libedit")
    set(VCPKG_C_FLAGS "-I${CURRENT_INSTALLED_DIR}/include/ncursesw")
    set(VCPKG_CXX_FLAGS "-I${CURRENT_INSTALLED_DIR}/include/ncursesw")
    set(VCPKG_LINKER_FLAGS "-L${CMAKE_CURRENT_LIST_DIR}/../ncurses-alias")
endif()
