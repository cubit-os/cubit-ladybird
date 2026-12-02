# CMake toolchain: Ladybird for CuBit, through the CuBit libc wrappers
# (userspace/libc/cubit-cc and cubit-c++: GCC 15.3, the musl cross
# toolchain's C++ library, the CuBit libc and start code, cubit.ld).
# CUBIT_REPO (environment) is the CuBit checkout whose libc is linked; vcpkg
# passes it to port builds (VCPKG_ENV_PASSTHROUGH in the triplets).
set(CUBIT_REPOSITORY "$ENV{CUBIT_REPO}")
if (NOT IS_DIRECTORY "${CUBIT_REPOSITORY}/userspace/libc")
    message(FATAL_ERROR "CUBIT_REPO must name a CuBit checkout (got '${CUBIT_REPOSITORY}')")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/common.cmake")
set(CMAKE_C_COMPILER "${CMAKE_CURRENT_LIST_DIR}/cubit-cc")
set(CMAKE_CXX_COMPILER "${CMAKE_CURRENT_LIST_DIR}/cubit-c++")
# Libraries found by name (dl, pthread, m, rt: what ports' pkg-config files
# and CMake wrappers ask for) come from the CuBit libc, never the build
# machine's glibc, which is otherwise on CMake's search path in the Nix shell.
set(CMAKE_LIBRARY_PATH "${CUBIT_REPOSITORY}/userspace/libc/build/sysroot/lib")
