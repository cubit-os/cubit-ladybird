# vcpkg triplet: the hosted twin of x64-cubit (../../cmake/linux-musl.cmake),
# static Linux/musl.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)
set(VCPKG_BUILD_TYPE release)
# The CuBit checkout the toolchain builds against (scripts/build-js.sh).
# LADYBIRD_WORK, LADYBIRD_DEPS: the compilers' reproducible-path prefix maps.
set(VCPKG_ENV_PASSTHROUGH CUBIT_REPO LADYBIRD_WORK LADYBIRD_DEPS)
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/../../toolchain/linux-musl.cmake")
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
# curl's wake-up pair: a pipe, not eventfd. curl_multi_init fails outright
# when it cannot make its wake-up pair, and the CuBit libc has no eventfd;
# its pipes are in-process rings, which is what a wake-up pair is. (Linux,
# the twin, has both.)
if (PORT STREQUAL "curl")
    list(APPEND VCPKG_CMAKE_CONFIGURE_OPTIONS -DHAVE_EVENTFD=OFF)
endif()
# SQLite without WAL, for now, in both variants (they share this build):
# LibDatabase asks for WAL, whose -shm index needs writable MAP_SHARED file
# mappings, which the CuBit libc does not have yet. Every profile database
# then failed with "disk I/O error" (SQLITE_IOERR_SHMMAP). Without WAL,
# SQLite keeps its DELETE journal and LibDatabase takes the mode it is given.
# Remove this when writable shared file mappings land. build-deps.sh checks
# the built library (deps/checks/sqlite-journal.c).
# (vcpkg_cmake_configure wants both flag sets or neither.)
if (PORT STREQUAL "sqlite3")
    string(APPEND VCPKG_C_FLAGS " -DSQLITE_OMIT_WAL")
    string(APPEND VCPKG_CXX_FLAGS " -DSQLITE_OMIT_WAL")
endif()
