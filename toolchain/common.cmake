# Shared by both CuBit Ladybird toolchains (cubit.cmake, linux-musl.cmake):
# Ladybird is built as a static x86-64 Linux/musl program (the musl cross
# defines __linux__), with upstream's own CMake options, and nothing in its
# tree changed.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

# CuBit's CPU baseline (the kernel refuses a CPU without x86-64-v3). Ladybird
# picks -march=native only when it is not cross-compiling.
set(CMAKE_C_FLAGS_INIT "-march=x86-64-v3")
set(CMAKE_CXX_FLAGS_INIT "-march=x86-64-v3")
# vcpkg passes a triplet's per-port flags (VCPKG_C_FLAGS ...) to port builds
# but applies them only in its own toolchains, not a chainloaded one.
if (VCPKG_C_FLAGS)
    string(APPEND CMAKE_C_FLAGS_INIT " ${VCPKG_C_FLAGS}")
endif()
if (VCPKG_CXX_FLAGS)
    string(APPEND CMAKE_CXX_FLAGS_INIT " ${VCPKG_CXX_FLAGS}")
endif()
if (VCPKG_LINKER_FLAGS)
    string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " ${VCPKG_LINKER_FLAGS}")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS_INIT " ${VCPKG_LINKER_FLAGS}")
endif()

set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/no-pie.cmake")

set(CMAKE_AR ar)
set(CMAKE_RANLIB ranlib)

# Reproducible bytes: no build machine's directories in what is built. The
# compiler wrappers name the work tree, this repository and the CuBit
# checkout by fixed prefixes (prefix-maps.sh: in the wrappers, since
# configure scripts record a build's flags as data); Rust remaps them here
# (its flags are not recorded), each by its given name and its real path.
get_filename_component(cubit_port_directory "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(cubit_rust_remaps)
# The dependency tree last (rustc, like GCC, applies the last match): a
# stamped directory behind the work tree's deps link (build-deps.sh).
if (DEFINED ENV{LADYBIRD_DEPS})
    set(cubit_deps_tree "$ENV{LADYBIRD_DEPS}")
elseif (DEFINED ENV{LADYBIRD_WORK})
    set(cubit_deps_tree "$ENV{LADYBIRD_WORK}/deps")
else()
    set(cubit_deps_tree "")
endif()
foreach(tree IN ITEMS "$ENV{LADYBIRD_WORK}=/ladybird/work" "${cubit_port_directory}=/ladybird/port"
                      "$ENV{CUBIT_REPO}=/ladybird/cubit" "${cubit_deps_tree}=/ladybird/work/deps")
    string(FIND "${tree}" "=" equals)
    if (equals LESS 1)
        continue()
    endif()
    string(SUBSTRING "${tree}" 0 ${equals} tree_path)
    math(EXPR target_start "${equals} + 1")
    string(SUBSTRING "${tree}" ${target_start} -1 tree_target)
    get_filename_component(tree_real "${tree_path}" REALPATH)
    list(APPEND cubit_rust_remaps "--remap-path-prefix=${tree_path}=${tree_target}")
    if (NOT tree_real STREQUAL tree_path)
        list(APPEND cubit_rust_remaps "--remap-path-prefix=${tree_real}=${tree_target}")
    endif()
endforeach()

# Rust: the same target as the C++ (std built from source with
# -Zbuild-std; see build-js.sh), the same CPU, and the code model CuBit's
# C and C++ use (static, non-PIE, no red zone).
set(RUST_TARGET_TRIPLE x86_64-unknown-linux-musl CACHE STRING "Rust target triple" FORCE)
set(RUSTC_TARGET_CPU_FLAGS -Ctarget-cpu=x86-64-v3 -Crelocation-model=static -Cno-redzone=yes ${cubit_rust_remaps})
