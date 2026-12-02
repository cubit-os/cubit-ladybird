# CMake toolchain: the hosted twin of the CuBit build. The same compiler
# (the musl cross GCC 15.3), flags, sources and options, linked statically
# against the cross toolchain's own musl instead of the CuBit libc, so it
# runs on Linux. Comparisons with CuBit (test262) use this build.
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
set(CMAKE_C_COMPILER "${CMAKE_CURRENT_LIST_DIR}/musl-cc")
set(CMAKE_CXX_COMPILER "${CMAKE_CURRENT_LIST_DIR}/musl-c++")
# Libraries found by name (dl, pthread, m, rt: what ports' pkg-config files
# and CMake wrappers ask for) come from the cross toolchain's musl, never the
# build machine's glibc, which is otherwise on CMake's search path in the
# Nix shell.
execute_process(COMMAND "${CMAKE_CURRENT_LIST_DIR}/musl-cc" -print-file-name=libdl.a
    OUTPUT_VARIABLE musl_libdl OUTPUT_STRIP_TRAILING_WHITESPACE)
get_filename_component(musl_library_directory "${musl_libdl}" DIRECTORY)
set(CMAKE_LIBRARY_PATH "${musl_library_directory}")
